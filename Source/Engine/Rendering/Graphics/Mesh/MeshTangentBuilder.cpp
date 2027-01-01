#include "pch.h"

#include "Engine/Rendering/Graphics/Mesh/MeshTangentBuilder.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"

namespace sw
{
    namespace
    {
        /**
         * @struct MeshTangentBuilderInternal
         * @brief 탄젠트의 도우미입니다 — 정점 묶기(키 정렬) · 모서리 각도 · 직교화 · 이음매 변 가르기.
         */
        struct MeshTangentBuilderInternal
        {
            static constexpr float32 kTangentAxisSwitchDot = 0.99f; ///< 노멀이 X 축과 거의 나란하면 Z 축으로 탄젠트를 잡는다

            /** @brief 탄젠트 합이 이보다 짧으면 UV 기울기가 없는 정점으로 본다(합은 각도로 가중한 단위 벡터라 크기가 1 근처다). */
            static constexpr float32 kMinTangentLengthSquared = 1e-12f;

            using WeldItem                        = MeshTangentBuilder::WeldItem;
            using Scratch                         = MeshTangentBuilder::Scratch;
            static constexpr size_t kWeldKeyBytes = MeshTangentBuilder::kWeldKeyBytes;
            static_assert( SW_OFFSET_OF( MeshVertex, _arrPosition ) == 0 && SW_OFFSET_OF( MeshVertex, _arrNormal ) == sizeof( float32 ) * 3 &&
                               SW_OFFSET_OF( MeshVertex, _arrUV ) == sizeof( float32 ) * 6 && SW_OFFSET_OF( MeshVertex, _arrColor ) == kWeldKeyBytes,
                           "탄젠트 묶기 키는 MeshVertex 앞쪽의 위치 · 노멀 · UV 다 — 멤버 순서를 바꾸면 키를 다시 정한다" );

            /** @brief 묶는 키의 앞쪽 — 위치만의 바이트 수입니다. */
            static constexpr size_t kPositionKeyBytes = SW_OFFSET_OF( MeshVertex, _arrNormal );

            /**
             * @brief 묶는 키의 -0 을 +0 으로 바꿉니다 — 키는 바이트로 비교하므로 값이 같은 두 0 이 다른 묶음이 되지 않게 한다.
             * @details 외적으로 구한 노멀은 같은 면의 두 삼각형에서도 0 의 부호가 갈린다(큐브 면의 대각선이 이음매로 읽혔다).
             */
            static void normalizeSignedZeros( vector<MeshVertex>& inoutListVertex )
            {
                const auto normalizeAll = []( auto& arrValue )
                {
                    for ( float32& value : arrValue )
                    {
                        if ( value == 0.0f )
                            value = 0.0f;
                    }
                };
                for ( MeshVertex& vertex : inoutListVertex )
                {
                    normalizeAll( vertex._arrPosition );
                    normalizeAll( vertex._arrNormal );
                    normalizeAll( vertex._arrUV );
                }
            }

            /** @brief 키(바이트) 순서, 같은 키 안에서는 번호 순입니다 — 정렬 결과가 결정적이다. */
            static bool isWeldItemLess( const WeldItem& lhs, const WeldItem& rhs )
            {
                const int32 order = Memory::compare( lhs._arrKey, rhs._arrKey, kWeldKeyBytes );
                if ( order != 0 )
                    return order < 0;
                return lhs._vertexIndex < rhs._vertexIndex;
            }

            static bool isSamePosition( const WeldItem& lhs, const WeldItem& rhs ) { return Memory::compare( lhs._arrKey, rhs._arrKey, kPositionKeyBytes ) == 0; }
            static bool isSameWeldKey( const WeldItem& lhs, const WeldItem& rhs ) { return Memory::compare( lhs._arrKey, rhs._arrKey, kWeldKeyBytes ) == 0; }

            /**
             * @brief 키의 0 부호를 맞춘 뒤(`normalizeSignedZeros`) 정점을 묶는 키 순서로 세워 @p outListItem 에 채웁니다(칸마다 키 사본과 정점 번호). 탄젠트 · 이음매 계산이 같이 쓴다.
             * @details 묶음 경계도 이 목록의 이웃한 키 사본으로 판정한다(정렬 순서로 정점 배열을 다시 읽으면 비교마다 캐시 미스다). 뒤 계산은 탄젠트만 쓰고 키(위치 · 노멀 · UV)는 바꾸지 않는다.
             */
            static void buildWeldOrder( vector<MeshVertex>& inoutListVertex, vector<WeldItem>& outListItem )
            {
                normalizeSignedZeros( inoutListVertex );
                outListItem.resize( inoutListVertex.size() );
                for ( uint32 vertexIndex = 0; vertexIndex < static_cast<uint32>( outListItem.size() ); ++vertexIndex )
                {
                    Memory::copy( outListItem[vertexIndex]._arrKey, &inoutListVertex[vertexIndex], kWeldKeyBytes );
                    outListItem[vertexIndex]._vertexIndex = vertexIndex;
                }
                VectorUtil::sort( outListItem, isWeldItemLess );
            }

            /** @brief 키 앞쪽 @p wordCount 낱말(32 비트)의 해시입니다. 같은 키가 같은 값을 내면 되는 프로세스 안 해시다(`tryReuseWeldOrder`). */
            static uint64 computeKeyHash( const WeldItem& item, const size_t wordCount )
            {
                uint64 hash = 0;
                for ( size_t word = 0; word < wordCount; ++word )
                {
                    uint32 bits = 0;
                    Memory::copy( &bits, item._arrKey + word * sizeof( uint32 ), sizeof( uint32 ) );
                    hash = Hash::compute<HashAlgorithm::Local>( hash, bits );
                }
                return hash;
            }

            /**
             * @brief 앞선 정렬의 정점 순서(`Scratch::_listVertexOrder`)를 새 정점 값에 그대로 써도 되면 그 순서의 목록을 `_listWeldItem` 에 채우고 true 입니다(동적 메시의 갱신 — 정렬을 뺀다).
             * @details `computeTangentsOrdered` 가 순서에서 읽는 것은 셋이다: 같은 키가 이웃한다, 묶음 안은 번호 순이다(합의 차례), 같은 위치가 이웃한다. 셋이 맞으면 결과가
             *          새로 정렬한 것과 비트까지 같다(묶음 사이의 차례는 결과에 들지 않는다). 떨어진 두 무리가 같은 키 · 위치인지는 무리마다의 해시가 겹치는지로 본다 —
             *          같은 키는 늘 같은 해시라 놓치지 않고, 다른 키의 해시가 겹치면 정렬로 돌아갈 뿐이다. @p listVertex 는 0 부호를 맞춘 뒤다(`normalizeSignedZeros`).
             */
            static bool tryReuseWeldOrder( const vector<MeshVertex>& listVertex, Scratch& inoutScratch )
            {
                const vector<uint32>& listVertexOrder = inoutScratch._listVertexOrder;
                vector<WeldItem>&     outListItem     = inoutScratch._listWeldItem;
                if ( listVertexOrder.size() != listVertex.size() )
                    return false; // 아직 정렬한 적이 없다
                outListItem.resize( listVertex.size() );
                // 묶음마다 키 해시, 위치 무리마다 위치 해시를 한 목록에 모아 겹침을 함께 본다(둘은 넣은 낱말 수가 달라 서로는 해시 충돌로만 겹친다).
                vector<uint64>& listRunHash = inoutScratch._listRunHash;
                listRunHash.clear();
                listRunHash.reserve( listVertex.size() * 2 ); // 한 번에 잡는다 — 묶음 수가 늘어도 다시 할당하지 않는다
                for ( size_t orderIndex = 0; orderIndex < outListItem.size(); ++orderIndex )
                {
                    WeldItem& item    = outListItem[orderIndex];
                    item._vertexIndex = listVertexOrder[orderIndex];
                    Memory::copy( item._arrKey, &listVertex[item._vertexIndex], kWeldKeyBytes );
                    // 키가 같으면 위치도 같다 — 대부분인 묶음 안 정점은 비교 한 번으로 끝난다.
                    const bool bSameWeld = orderIndex > 0 && isSameWeldKey( outListItem[orderIndex - 1], item );
                    if ( bSameWeld )
                    {
                        if ( item._vertexIndex < outListItem[orderIndex - 1]._vertexIndex )
                            return false; // 따로이던 두 묶음이 하나가 됐다 — 묶음 안이 번호 순이 아니다
                        continue;
                    }
                    listRunHash.push_back( computeKeyHash( item, kWeldKeyBytes / sizeof( uint32 ) ) );
                    const bool bSamePosition = orderIndex > 0 && isSamePosition( outListItem[orderIndex - 1], item );
                    if ( bSamePosition == false )
                        listRunHash.push_back( computeKeyHash( item, kPositionKeyBytes / sizeof( uint32 ) ) );
                }
                const size_t runCount = listRunHash.size();
                VectorUtil::sortUnique( listRunHash );
                return listRunHash.size() == runCount;
            }

            /** @brief 삼각형의 변 하나입니다 — 위치 번호 쌍(작은 쪽이 앞)과 그 끝의 묶음 번호입니다. */
            struct WeldEdge
            {
                uint32 _positionLow{ 0 };
                uint32 _positionHigh{ 0 };
                uint32 _weldLow{ 0 };
                uint32 _weldHigh{ 0 };
            };
            static bool isWeldEdgeLess( const WeldEdge& lhs, const WeldEdge& rhs )
            {
                if ( lhs._positionLow != rhs._positionLow )
                    return lhs._positionLow < rhs._positionLow;
                if ( lhs._positionHigh != rhs._positionHigh )
                    return lhs._positionHigh < rhs._positionHigh;
                if ( lhs._weldLow != rhs._weldLow )
                    return lhs._weldLow < rhs._weldLow;
                return lhs._weldHigh < rhs._weldHigh;
            }
            /** @brief 이음매가 아닌 변이 잇는 묶음 둘입니다. */
            struct WeldLink
            {
                uint32 _from{ 0 };
                uint32 _to{ 0 };
            };
            static bool isWeldLinkLess( const WeldLink& lhs, const WeldLink& rhs ) { return lhs._from != rhs._from ? lhs._from < rhs._from : lhs._to < rhs._to; }

            /** @brief 두 모서리 사이 각도(라디안)입니다. 길이가 0 인 모서리는 0 입니다. */
            static float32 computeCornerAngle( const float3& toNext, const float3& toPrevious )
            {
                const float32 lengthProduct = MathUtil::sqrt( toNext.getLengthSquared() * toPrevious.getLengthSquared() );
                if ( lengthProduct <= 0.0f || MathUtil::isFinite( lengthProduct ) == false )
                    return 0.0f;
                return MathUtil::acos( MathUtil::clamp( toNext.dot( toPrevious ) / lengthProduct, -1.0f, 1.0f ) );
            }

            /** @brief 정점 하나가 받은 면들의 손잡이입니다. 0 은 오른손(cross( N, T ) 와 바이탄젠트가 같은 쪽), 1 은 왼손입니다. */
            static uint32 computeHandednessSide( const MeshVertex& vertex, const float3& tangent, const float3& bitangent )
            {
                const float3 normal = vertex.getNormal();
                return ( normal.cross( tangent ).dot( bitangent ) < 0.0f ) ? 1u : 0u;
            }

            /** @brief 합친 탄젠트를 노멀에 직교화해 정점에 적습니다. 기울기가 없으면 노멀에 수직이고 +X(노멀이 X 축이면 +Z)에 가장 가까운 방향입니다. */
            static void storeTangent( MeshVertex& inoutVertex, const float3& tangentSum, const float3& bitangentSum )
            {
                float3        normal              = inoutVertex.getNormal();
                const float32 normalLengthSquared = normal.getLengthSquared();
                if ( normalLengthSquared > 0.0f )
                    normal = normal / MathUtil::sqrt( normalLengthSquared );
                float3     tangent      = tangentSum - normal * normal.dot( tangentSum );
                const bool bHasGradient = MathUtil::isFinite( tangent.getLengthSquared() ) && tangent.getLengthSquared() > kMinTangentLengthSquared;
                if ( bHasGradient == false )
                {
                    const float3 axis = ( MathUtil::abs( normal._x ) < kTangentAxisSwitchDot ) ? float3{ 1.0f, 0.0f, 0.0f } : float3{ 0.0f, 0.0f, 1.0f };
                    tangent           = axis - normal * normal.dot( axis );
                }
                tangent                  = tangent / MathUtil::sqrt( tangent.getLengthSquared() );
                const float32 handedness = ( normal.cross( tangent ).dot( bitangentSum ) < 0.0f ) ? -1.0f : 1.0f;
                inoutVertex.setTangent( tangent );
                inoutVertex._arrTangent[3] = handedness;
            }

            /**
             * @brief `computeTangents` 의 몸통입니다. `Scratch::_listWeldItem` 은 `buildWeldOrder` 가 같은 정점들로 세운 순서이고 바꾸지 않습니다
             *        (탄젠트는 키 밖이라 이 계산 뒤에도 유효해 `refineSeamEdges` 와 나눠 쓴다).
             */
            static void computeTangentsOrdered( vector<MeshVertex>& inoutListVertex, const vector<uint32>& listIndex, Scratch& inoutScratch )
            {
                // 1) 의 면 계산은 키를 바꾸지 않으므로 2) · 3) 이 같은 정렬 순서를 쓴다.
                const vector<WeldItem>& listOrder     = inoutScratch._listWeldItem;
                const uint32            vertexCount   = static_cast<uint32>( inoutListVertex.size() );
                const uint32            indexCount    = static_cast<uint32>( listIndex.size() );
                vector<float3>&         listTangent   = inoutScratch._listTangent;
                vector<float3>&         listBitangent = inoutScratch._listBitangent;
                listTangent.assign( vertexCount, float3{} );
                listBitangent.assign( vertexCount, float3{} );

                // 1) 면마다 UV 기울기 → 탄젠트 · 바이탄젠트(정규화)를 모서리 각도로 가중해 그 정점에 더한다.
                for ( uint32 triangleStart = 0; triangleStart + 2 < indexCount; triangleStart += 3 )
                {
                    const uint32 arrCorner[3]      = { listIndex[triangleStart], listIndex[triangleStart + 1], listIndex[triangleStart + 2] };
                    const bool   bCornerOutOfRange = arrCorner[0] >= vertexCount || arrCorner[1] >= vertexCount || arrCorner[2] >= vertexCount;
                    if ( bCornerOutOfRange )
                        continue; // 범위 밖 번호는 `Mesh::setGeometry` 가 거절한다 — 여기서는 읽지 않기만 한다
                    float3 arrPosition[3];
                    float2 arrUV[3];
                    for ( uint32 corner = 0; corner < 3; ++corner )
                    {
                        const MeshVertex& vertex = inoutListVertex[arrCorner[corner]];
                        arrPosition[corner]      = vertex.getPosition();
                        arrUV[corner]            = vertex.getUV();
                    }
                    const float3  edge1       = arrPosition[1] - arrPosition[0];
                    const float3  edge2       = arrPosition[2] - arrPosition[0];
                    const float32 du1         = arrUV[1]._x - arrUV[0]._x;
                    const float32 dv1         = arrUV[1]._y - arrUV[0]._y;
                    const float32 du2         = arrUV[2]._x - arrUV[0]._x;
                    const float32 dv2         = arrUV[2]._y - arrUV[0]._y;
                    const float32 determinant = du1 * dv2 - du2 * dv1;
                    if ( determinant == 0.0f )
                        continue; // UV 가 퇴화한 면은 방향을 주지 않는다
                    // 탄젠트 = dP/du. 바이탄젠트는 -dP/dv 다 — UV 의 v 가 아래로 늘어(위가 0, glTF 와 같다) 노멀 맵의 초록(+Y, 그림의 위쪽)이 v 가 줄어드는 쪽이다.
                    const float3 faceTangent   = ( edge1 * dv2 - edge2 * dv1 ) / determinant;
                    const float3 faceBitangent = ( edge1 * du2 - edge2 * du1 ) / determinant;
                    const bool   bUsable       = MathUtil::isFinite( faceTangent.getLengthSquared() ) && faceTangent.getLengthSquared() > 0.0f &&
                                                 MathUtil::isFinite( faceBitangent.getLengthSquared() ) && faceBitangent.getLengthSquared() > 0.0f;
                    if ( bUsable == false )
                        continue;
                    const float3 unitTangent   = faceTangent / faceTangent.getLength();
                    const float3 unitBitangent = faceBitangent / faceBitangent.getLength();
                    for ( uint32 corner = 0; corner < 3; ++corner )
                    {
                        const float3  toNext     = arrPosition[( corner + 1 ) % 3] - arrPosition[corner];
                        const float3  toPrevious = arrPosition[( corner + 2 ) % 3] - arrPosition[corner];
                        const float32 angle      = computeCornerAngle( toNext, toPrevious );
                        listTangent[arrCorner[corner]] += unitTangent * angle;
                        listBitangent[arrCorner[corner]] += unitBitangent * angle;
                    }
                }

                // 2) 위치 · 노멀 · UV 가 비트까지 같은 정점끼리 묶어 합친다(삼각형 목록 정점이나 색 · 스킨만 다른 정점은 이웃 면의 같은 정점이 따로 있다).
                // 손잡이는 묶음 합 · 적기가 함께 읽으므로 정점마다 한 번 구해 둔다(정렬 순서 칸).
                vector<uint8>& listSide = inoutScratch._listSide;
                listSide.resize( vertexCount );
                uint32 groupStart = 0;
                while ( groupStart < vertexCount )
                {
                    uint32 groupEnd = groupStart + 1;
                    while ( groupEnd < vertexCount && isSameWeldKey( listOrder[groupStart], listOrder[groupEnd] ) )
                    {
                        ++groupEnd;
                    }
                    // 거울 UV 이음매에서는 같은 키에 손잡이(바이탄젠트 부호)가 다른 면이 만난다 — 부호마다 따로 더한다(MikkTSpace 도 손잡이가 다르면 묶지 않는다).
                    float3 arrGroupTangent[2]{};
                    float3 arrGroupBitangent[2]{};
                    for ( uint32 orderIndex = groupStart; orderIndex < groupEnd; ++orderIndex )
                    {
                        const uint32 vertexIndex = listOrder[orderIndex]._vertexIndex;
                        const uint32 side        = computeHandednessSide( inoutListVertex[vertexIndex], listTangent[vertexIndex], listBitangent[vertexIndex] );
                        listSide[orderIndex]     = static_cast<uint8>( side );
                        arrGroupTangent[side] += listTangent[vertexIndex];
                        arrGroupBitangent[side] += listBitangent[vertexIndex];
                    }
                    // 묶음 안의 정점은 노멀이 같아 손잡이마다 적을 값이 하나다 — 한 번 구해 나머지에 옮긴다(삼각형 목록은 한 묶음에 정점이 여섯쯤 든다).
                    const MeshVertex* arrStored[2] = { nullptr, nullptr };
                    for ( uint32 orderIndex = groupStart; orderIndex < groupEnd; ++orderIndex )
                    {
                        MeshVertex&  vertex = inoutListVertex[listOrder[orderIndex]._vertexIndex];
                        const uint32 side   = listSide[orderIndex];
                        if ( arrStored[side] == nullptr )
                        {
                            storeTangent( vertex, arrGroupTangent[side], arrGroupBitangent[side] );
                            arrStored[side] = &vertex;
                        }
                        else
                        {
                            Memory::copy( vertex._arrTangent, arrStored[side]->_arrTangent, sizeof( vertex._arrTangent ) );
                        }
                    }
                    groupStart = groupEnd;
                }

                // 3) 이음매 — 같은 위치에 키(노멀 · UV)가 다른 정점이 있으면 그 위치의 정점 모두에 표시한다. 키가 위치로 시작하므로 위치가 같은 정점은 정렬 순서에서 이웃한다.
                groupStart = 0;
                while ( groupStart < vertexCount )
                {
                    uint32 groupEnd = groupStart + 1;
                    while ( groupEnd < vertexCount && isSamePosition( listOrder[groupStart], listOrder[groupEnd] ) )
                    {
                        ++groupEnd;
                    }
                    const bool bSeam = isSameWeldKey( listOrder[groupStart], listOrder[groupEnd - 1] ) == false;
                    for ( uint32 orderIndex = groupStart; bSeam && orderIndex < groupEnd; ++orderIndex )
                    {
                        float32& tangentW = inoutListVertex[listOrder[orderIndex]._vertexIndex]._arrTangent[3];
                        tangentW          = MeshVertex::makeSeamTangentW( tangentW, MeshVertex::kSeamEdgeMaskAll ); // 변은 가르지 않았다 — 임포트 · 내장 도형은 `refineSeamEdges` 가 가른다
                    }
                    groupStart = groupEnd;
                }
            }

            /** @brief `refineSeamEdges` 의 몸통입니다. @p listOrder 는 `computeTangentsOrdered` 와 같은 순서입니다. */
            static void refineSeamEdgesOrdered( vector<MeshVertex>& inoutListVertex, const vector<uint32>& listIndex, const vector<WeldItem>& listOrder )
            {
                // 1) 묶음(위치 · 노멀 · UV 가 같은 정점들)과 위치에 정렬 순서로 번호를 매긴다.
                const uint32   vertexCount = static_cast<uint32>( inoutListVertex.size() );
                vector<uint32> listWeld( vertexCount );
                vector<uint32> listWeldPosition;
                vector<uint8>  listSeamPosition;
                for ( uint32 orderIndex = 0; orderIndex < vertexCount; ++orderIndex )
                {
                    const uint32 vertexIndex  = listOrder[orderIndex]._vertexIndex;
                    const bool   bNewPosition = orderIndex == 0 || isSamePosition( listOrder[orderIndex - 1], listOrder[orderIndex] ) == false;
                    const bool   bNewWeld     = bNewPosition || isSameWeldKey( listOrder[orderIndex - 1], listOrder[orderIndex] ) == false;
                    if ( bNewPosition )
                        listSeamPosition.push_back( uint8{ 0 } );
                    else if ( bNewWeld )
                        listSeamPosition.back() = 1; // 한 위치에 묶음이 둘 이상
                    if ( bNewWeld )
                        listWeldPosition.push_back( static_cast<uint32>( listSeamPosition.size() - 1 ) );
                    listWeld[vertexIndex] = static_cast<uint32>( listWeldPosition.size() - 1 );
                }

                // 2) 변을 위치 쌍으로 모은다 — 한 위치 쌍에 묶음 쌍이 둘 이상이면 양쪽 UV · 노멀이 다른 이음매 변이다(끝점 하나만 갈린 다트의 끝 포함).
                vector<WeldEdge> listEdge;
                listEdge.reserve( listIndex.size() );
                for ( size_t triangleStart = 0; triangleStart + 2 < listIndex.size(); triangleStart += 3 )
                {
                    for ( size_t corner = 0; corner < 3; ++corner )
                    {
                        const uint32 from = listIndex[triangleStart + corner];
                        const uint32 to   = listIndex[triangleStart + ( corner + 1 ) % 3];
                        if ( from >= vertexCount || to >= vertexCount )
                            continue; // 범위 밖 번호는 `Mesh::setGeometry` 가 거절한다 — 여기서는 읽지 않기만 한다
                        const uint32 fromPosition = listWeldPosition[listWeld[from]];
                        const uint32 toPosition   = listWeldPosition[listWeld[to]];
                        if ( fromPosition < toPosition )
                            listEdge.push_back( WeldEdge{ fromPosition, toPosition, listWeld[from], listWeld[to] } );
                        else if ( toPosition < fromPosition )
                            listEdge.push_back( WeldEdge{ toPosition, fromPosition, listWeld[to], listWeld[from] } );
                    }
                }
                VectorUtil::sort( listEdge, &isWeldEdgeLess );
                vector<WeldEdge> listSeamEdge;
                vector<WeldLink> listLink; // 이음매가 아닌 변이 잇는 묶음 쌍(양쪽 방향)
                size_t           groupStart = 0;
                while ( groupStart < listEdge.size() )
                {
                    const size_t firstSeam = listSeamEdge.size();
                    size_t       groupEnd  = groupStart;
                    for ( ; groupEnd < listEdge.size() && listEdge[groupEnd]._positionLow == listEdge[groupStart]._positionLow && listEdge[groupEnd]._positionHigh == listEdge[groupStart]._positionHigh; ++groupEnd )
                    {
                        const bool bRepeated = groupEnd > groupStart && isWeldEdgeLess( listEdge[groupEnd - 1], listEdge[groupEnd] ) == false;
                        if ( bRepeated == false )
                            listSeamEdge.push_back( listEdge[groupEnd] );
                    }
                    if ( listSeamEdge.size() - firstSeam == 1 )
                    {
                        const WeldEdge edge = listSeamEdge.back(); // 묶음 쌍이 하나 — 이음매가 아니다
                        listSeamEdge.pop_back();
                        listLink.push_back( WeldLink{ edge._weldLow, edge._weldHigh } );
                        listLink.push_back( WeldLink{ edge._weldHigh, edge._weldLow } );
                    }
                    else
                    {
                        listSeamPosition[listEdge[groupStart]._positionLow]  = 1;
                        listSeamPosition[listEdge[groupStart]._positionHigh] = 1;
                    }
                    groupStart = groupEnd;
                }
                VectorUtil::sort( listLink, &isWeldLinkLess );
                vector<uint32> listLinkStart( listWeldPosition.size() + 1, 0u );
                for ( const WeldLink& link : listLink )
                {
                    ++listLinkStart[link._from + 1];
                }
                for ( size_t weld = 1; weld < listLinkStart.size(); ++weld )
                {
                    listLinkStart[weld] += listLinkStart[weld - 1];
                }

                // 3) 이음매 변마다 두 끝이 나눠 갖는 비트를 고른다 — 이음매가 아닌 변으로 이어진 묶음이 가진 비트는 피한다(그 변이 이음매로 읽히지 않게). 비트가 모자라면 겹친다: 그 안쪽 변도
                //    한 칸 눌릴 뿐 틈은 없다.
                vector<uint32> listMask( listWeldPosition.size(), 0u );
                const auto     collectLinkedMask = [&]( uint32 weld )
                {
                    uint32 linkedMask = 0;
                    for ( uint32 linkIndex = listLinkStart[weld]; linkIndex < listLinkStart[weld + 1]; ++linkIndex )
                    {
                        linkedMask |= listMask[listLink[linkIndex]._to];
                    }
                    return linkedMask;
                };
                for ( const WeldEdge& edge : listSeamEdge )
                {
                    uint32& lowMask  = listMask[edge._weldLow];
                    uint32& highMask = listMask[edge._weldHigh];
                    if ( ( lowMask & highMask ) != 0u )
                        continue;
                    const uint32 allowedMask = MeshVertex::kSeamEdgeMaskAll & ~( collectLinkedMask( edge._weldLow ) | collectLinkedMask( edge._weldHigh ) );
                    const uint32 reusedMask  = allowedMask & ( lowMask | highMask );
                    const uint32 chosenMask  = reusedMask != 0u ? reusedMask : allowedMask != 0u ? allowedMask
                                                                                                 : MeshVertex::kSeamEdgeMaskAll;
                    const uint32 bit         = chosenMask & ( 0u - chosenMask ); // 가장 낮은 비트
                    lowMask |= bit;
                    highMask |= bit;
                }

                // 4) 이음매 위치의 정점 모두에 자기 묶음의 비트를 적는다.
                for ( uint32 vertexIndex = 0; vertexIndex < vertexCount; ++vertexIndex )
                {
                    float32&     tangentW = inoutListVertex[vertexIndex]._arrTangent[3];
                    const uint32 weld     = listWeld[vertexIndex];
                    if ( listSeamPosition[listWeldPosition[weld]] != 0 )
                        tangentW = MeshVertex::makeSeamTangentW( tangentW, listMask[weld] );
                    else
                        tangentW = tangentW < 0.0f ? -1.0f : 1.0f;
                }
            }
        };
    } // namespace

    void MeshTangentBuilder::computeTangents( vector<MeshVertex>& inoutListVertex, const vector<uint32>& listIndex )
    {
        Scratch scratch;
        MeshTangentBuilderInternal::buildWeldOrder( inoutListVertex, scratch._listWeldItem );
        MeshTangentBuilderInternal::computeTangentsOrdered( inoutListVertex, listIndex, scratch );
    }

    void MeshTangentBuilder::computeTangents( vector<MeshVertex>& inoutListVertex )
    {
        computeTangents( inoutListVertex, makeTriangleListIndices( static_cast<uint32>( inoutListVertex.size() ) ) );
    }

    void MeshTangentBuilder::computeTangentsAndReuseOrder( vector<MeshVertex>& inoutListVertex, const vector<uint32>& listIndex, Scratch& inoutScratch )
    {
        SW_PROFILE_SCOPE( "Job.Mesh.dynamicTangents" ); // 여러 동적 메시는 작업자에서 함께 짓는다
        using Internal = MeshTangentBuilderInternal;
        Internal::normalizeSignedZeros( inoutListVertex );
        if ( Internal::tryReuseWeldOrder( inoutListVertex, inoutScratch ) == false )
        {
            SW_PROFILE_COUNT( "GT.Mesh.dynamicWeldSorts", 1 ); // 묶음이 바뀐 갱신의 수 — 위상이 그대로인 메시(천)는 처음 한 번뿐이어야 한다
            const vector<WeldItem>& listOrder = inoutScratch._listWeldItem;
            Internal::buildWeldOrder( inoutListVertex, inoutScratch._listWeldItem );
            inoutScratch._listVertexOrder.resize( listOrder.size() );
            for ( size_t orderIndex = 0; orderIndex < listOrder.size(); ++orderIndex )
            {
                inoutScratch._listVertexOrder[orderIndex] = listOrder[orderIndex]._vertexIndex;
            }
        }
        Internal::computeTangentsOrdered( inoutListVertex, listIndex, inoutScratch );
    }

    void MeshTangentBuilder::refineSeamEdges( vector<MeshVertex>& inoutListVertex, const vector<uint32>& listIndex )
    {
        vector<WeldItem> listOrder;
        MeshTangentBuilderInternal::buildWeldOrder( inoutListVertex, listOrder );
        MeshTangentBuilderInternal::refineSeamEdgesOrdered( inoutListVertex, listIndex, listOrder );
    }

    void MeshTangentBuilder::computeTangentsAndRefineSeamEdges( vector<MeshVertex>& inoutListVertex, const vector<uint32>& listIndex )
    {
        Scratch scratch;
        MeshTangentBuilderInternal::buildWeldOrder( inoutListVertex, scratch._listWeldItem ); // 정렬 한 번을 둘이 나눠 쓴다
        MeshTangentBuilderInternal::computeTangentsOrdered( inoutListVertex, listIndex, scratch );
        MeshTangentBuilderInternal::refineSeamEdgesOrdered( inoutListVertex, listIndex, scratch._listWeldItem );
    }

    vector<uint32> MeshTangentBuilder::makeTriangleListIndices( uint32 vertexCount )
    {
        vector<uint32> listIndex( vertexCount - vertexCount % 3 );
        for ( uint32 index = 0; index < listIndex.size(); ++index )
        {
            listIndex[index] = index;
        }
        return listIndex;
    }

    void MeshTangentBuilder::weldTriangleList( const vector<MeshVertex>& listTriangleVertex, vector<MeshVertex>& outListVertex, vector<uint32>& outListIndex )
    {
        const uint32 cornerCount = static_cast<uint32>( listTriangleVertex.size() - listTriangleVertex.size() % 3 );
        outListVertex.clear();
        outListIndex.clear();
        // 정점 전체 바이트로 세워 같은 정점을 이웃하게 하고, 무리마다 가장 앞 모서리를 대표로 삼는다(정렬은 같은 키 안에서 번호 순 — 결정적이다).
        vector<uint32> listOrder( cornerCount );
        for ( uint32 corner = 0; corner < cornerCount; ++corner )
        {
            listOrder[corner] = corner;
        }
        VectorUtil::sort( listOrder, [&listTriangleVertex]( uint32 lhs, uint32 rhs )
        {
            const int32 order = Memory::compare( &listTriangleVertex[lhs], &listTriangleVertex[rhs], sizeof( MeshVertex ) );
            return order != 0 ? order < 0 : lhs < rhs;
        } );
        vector<uint32> listRepresentative( cornerCount );
        for ( uint32 orderIndex = 0; orderIndex < cornerCount; ++orderIndex )
        {
            const bool bSameAsPrevious                = orderIndex > 0 && Memory::compare( &listTriangleVertex[listOrder[orderIndex]], &listTriangleVertex[listOrder[orderIndex - 1]], sizeof( MeshVertex ) ) == 0;
            listRepresentative[listOrder[orderIndex]] = bSameAsPrevious ? listRepresentative[listOrder[orderIndex - 1]] : listOrder[orderIndex];
        }
        // 대표 모서리를 처음 쓰인 순서로 번호 매긴다.
        vector<uint32> listOutput( cornerCount, constant::InvalidIndex::kUint32 );
        outListIndex.reserve( cornerCount );
        for ( uint32 corner = 0; corner < cornerCount; ++corner )
        {
            const uint32 representative = listRepresentative[corner];
            if ( listOutput[representative] == constant::InvalidIndex::kUint32 )
            {
                listOutput[representative] = static_cast<uint32>( outListVertex.size() );
                outListVertex.push_back( listTriangleVertex[representative] );
            }
            outListIndex.push_back( listOutput[representative] );
        }
    }
} // namespace sw
