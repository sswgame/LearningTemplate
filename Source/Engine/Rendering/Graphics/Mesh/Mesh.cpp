#include "pch.h"

#include "Engine/Rendering/Graphics/Mesh/Mesh.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/ScopedLock.h"
#include "Core/File/FileUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Math/AABB.h"
#include "Core/Math/Color.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/Spatial/GridTopology.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/BakeStepList.h"
#include "Engine/Data/Asset/Cache/AssetCache.h"
#include "Engine/Data/Asset/Cache/BuiltInAssetCacheRegistration.h"
#include "Engine/Data/Asset/Cook/AssetCompanionRule.h"
#include "Engine/Data/Asset/Image/DDSFormat.h"
#include "Engine/Data/Asset/Image/ImageFileWriter.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Graphics/Material/MaterialStandardProperty.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/Mesh/MeshRenderData.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertexAnimation.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIMeshVertexStreams.h"

#include "shared/surface/impostor_math.hlsli"

namespace sw
{
    namespace
    {
        /** @brief 강체 스킨 원본 표의 정책입니다(키: 원본의 내용 토큰. 표가 들고 있어 지운 원본의 주소가 새 원본의 키로 다시 쓰이지 않는다). 표는 에셋 매니저가 내장 캐시로 만들어 소유한다(`Mesh::acquireRigidSkinSource`). */
        struct RigidSkinMeshCachePolicy
        {
            using KeyType                                    = IdentityToken;
            using ValueType                                  = Mesh;
            static constexpr const utf8*      kAssetTypeName = "RigidSkinMesh";
            static constexpr AssetCacheSource kSource        = AssetCacheSource::Built;
            static constexpr MemoryTag        kMemoryTag     = MemoryTag::Mesh;
        };
    } // namespace

    SW_BUILT_IN_ASSET_CACHE( RigidSkinMeshCache, AssetCache<RigidSkinMeshCachePolicy> );

    namespace
    {
        /**
         * @struct MeshInternal
         * @brief `Mesh` 와 `MeshImpostor` 의 도우미입니다 — 탄젠트(정점 묶기 · 모서리 각도 · 직교화)와 임포스터 굽기(CPU 래스터 · 밉)입니다.
         */
        struct MeshInternal
        {
            static constexpr float32 kTangentAxisSwitchDot = 0.99f; ///< 노멀이 X 축과 거의 나란하면 Z 축으로 탄젠트를 잡는다
            static constexpr uint32  kMatrixElementCount   = 16;

            /** @brief 탄젠트 합이 이보다 짧으면 UV 기울기가 없는 정점으로 본다(합은 각도로 가중한 단위 벡터라 크기가 1 근처다). */
            static constexpr float32 kMinTangentLengthSquared = 1e-12f;
            /**
             * @brief 묶는 키(위치 · 노멀 · UV)의 바이트 수입니다. 세 멤버가 정점 앞쪽에 붙어 있어 키는 정점의 앞 32 바이트 그대로다(복사 없이 비교한다).
             */
            static constexpr size_t kWeldKeyBytes = SW_OFFSET_OF( MeshVertex, _arrColor );
            static_assert( SW_OFFSET_OF( MeshVertex, _arrPosition ) == 0 && SW_OFFSET_OF( MeshVertex, _arrNormal ) == sizeof( float32 ) * 3 &&
                               SW_OFFSET_OF( MeshVertex, _arrUV ) == sizeof( float32 ) * 6 && kWeldKeyBytes == sizeof( float32 ) * 8,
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

            /** @brief 정렬 한 칸 — 묶는 키 사본과 정점 번호입니다. 키를 옆에 두어 비교가 정점 배열을 다시 읽지 않는다(캐시 미스가 정렬 비용의 대부분이다). */
            struct WeldItem
            {
                uint8  _arrKey[kWeldKeyBytes];
                uint32 _vertexIndex;
            };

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
             * @brief 키의 0 부호를 맞춘 뒤(`normalizeSignedZeros`) 정점을 묶는 키 순서로 세운 목록입니다(칸마다 키 사본과 정점 번호). 탄젠트 · 이음매 계산이 같이 쓴다.
             * @details 묶음 경계도 이 목록의 이웃한 키 사본으로 판정한다(정렬 순서로 정점 배열을 다시 읽으면 비교마다 캐시 미스다). 뒤 계산은 탄젠트만 쓰고 키(위치 · 노멀 · UV)는 바꾸지 않는다.
             */
            static vector<WeldItem> makeWeldOrder( vector<MeshVertex>& inoutListVertex )
            {
                normalizeSignedZeros( inoutListVertex );
                vector<WeldItem> listItem( inoutListVertex.size() );
                for ( uint32 vertexIndex = 0; vertexIndex < static_cast<uint32>( listItem.size() ); ++vertexIndex )
                {
                    Memory::copy( listItem[vertexIndex]._arrKey, &inoutListVertex[vertexIndex], kWeldKeyBytes );
                    listItem[vertexIndex]._vertexIndex = vertexIndex;
                }
                VectorUtil::sort( listItem, isWeldItemLess );
                return listItem;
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
             * @brief 앞선 정렬의 정점 순서 @p listVertexOrder 를 새 정점 값에 그대로 써도 되면 그 순서의 목록을 @p outListItem 에 채우고 true 입니다(동적 메시의 갱신 — 정렬을 뺀다).
             * @details `computeTangentsOrdered` 가 순서에서 읽는 것은 셋이다: 같은 키가 이웃한다, 묶음 안은 번호 순이다(합의 차례), 같은 위치가 이웃한다. 셋이 맞으면 결과가
             *          새로 정렬한 것과 비트까지 같다(묶음 사이의 차례는 결과에 들지 않는다). 떨어진 두 무리가 같은 키 · 위치인지는 무리마다의 해시가 겹치는지로 본다 —
             *          같은 키는 늘 같은 해시라 놓치지 않고, 다른 키의 해시가 겹치면 정렬로 돌아갈 뿐이다. @p listVertex 는 0 부호를 맞춘 뒤다(`normalizeSignedZeros`).
             */
            static bool tryReuseWeldOrder( const vector<MeshVertex>& listVertex, const vector<uint32>& listVertexOrder, vector<WeldItem>& outListItem )
            {
                if ( listVertexOrder.size() != listVertex.size() )
                    return false; // 아직 정렬한 적이 없다
                outListItem.resize( listVertex.size() );
                // 묶음마다 키 해시, 위치 무리마다 위치 해시를 한 목록에 모아 겹침을 함께 본다(둘은 넣은 낱말 수가 달라 서로는 해시 충돌로만 겹친다).
                vector<uint64> listRunHash;
                listRunHash.reserve( listVertex.size() * 2 ); // 한 번에 잡는다 — 늘어날 때마다의 할당이 갱신마다 든다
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

            /** @brief 인덱스가 온전한 삼각형이고 번호가 모두 @p vertexCount 안인가입니다(LOD 0 · 낮은 단계 기하). */
            static bool isTriangleList( const vector<uint32>& listIndex, const uint32 vertexCount )
            {
                if ( listIndex.size() % 3 != 0 )
                    return false;
                for ( const uint32 index : listIndex )
                {
                    if ( index >= vertexCount )
                        return false;
                }
                return true;
            }

            /** @brief 뼈 번호가 모두 @p boneCount 안인가입니다(스킨 · 낮은 단계 스킨). */
            static bool areBoneIndicesInRange( const vector<MeshSkinVertex>& listSkin, const uint32 boneCount )
            {
                for ( const MeshSkinVertex& skin : listSkin )
                {
                    for ( const uint16 joint : skin._arrJoint )
                    {
                        if ( joint >= boneCount )
                            return false;
                    }
                }
                return true;
            }

            /** @brief 가중치를 준 관절 번호를 오름차순으로 모읍니다. 번호는 `areBoneIndicesInRange` 를 통과한 값이다. */
            static vector<uint16> collectWeightedBones( const vector<MeshSkinVertex>& listSkin, const uint32 boneCount )
            {
                vector<uint8> listUsed( boneCount, SW_FALSE );
                for ( const MeshSkinVertex& skin : listSkin )
                {
                    for ( uint32 slot = 0; slot < 4u; ++slot )
                    {
                        if ( skin._arrWeight[slot] > 0.0f )
                            listUsed[skin._arrJoint[slot]] = SW_TRUE;
                    }
                }
                vector<uint16> listJoint;
                for ( uint32 joint = 0; joint < boneCount; ++joint )
                {
                    if ( listUsed[joint] == SW_TRUE )
                        listJoint.push_back( static_cast<uint16>( joint ) );
                }
                return listJoint;
            }

            /** @brief [@p first, +@p count) 가 @p indexCount 안의 온전한 삼각형인가입니다(구간 · 낮은 단계 구간 범위). */
            static bool isTriangleRange( const uint32 first, const uint32 count, const uint32 indexCount )
            {
                return first % 3 == 0 && count % 3 == 0 && ByteReader::isRangeInside( first, count, indexCount );
            }

            /** @brief 삼각형 넓이 합입니다(UV 밀도 · 평균 변 길이가 한 번의 순회로 함께 읽는다). */
            struct TriangleAreaSum
            {
                float64 _doubleArea{ 0.0 };   ///< 메시 공간 넓이 × 2 의 합
                float64 _doubleUVArea{ 0.0 }; ///< UV 넓이 × 2 의 합
                size_t  _triangleCount{ 0 };

                static TriangleAreaSum compute( const vector<MeshVertex>& listVertex, const vector<uint32>& listIndex )
                {
                    TriangleAreaSum sum;
                    for ( size_t index = 0; index + 2 < listIndex.size(); index += 3 )
                    {
                        const MeshVertex& v0 = listVertex[listIndex[index]];
                        const MeshVertex& v1 = listVertex[listIndex[index + 1]];
                        const MeshVertex& v2 = listVertex[listIndex[index + 2]];
                        const float3      p0 = v0.getPosition();
                        sum._doubleArea += static_cast<float64>( ( v1.getPosition() - p0 ).cross( v2.getPosition() - p0 ).getLength() );
                        const float2 uvEdge1 = v1.getUV() - v0.getUV();
                        const float2 uvEdge2 = v2.getUV() - v0.getUV();
                        sum._doubleUVArea += MathUtil::abs( static_cast<float64>( uvEdge1._x ) * uvEdge2._y - static_cast<float64>( uvEdge1._y ) * uvEdge2._x );
                        ++sum._triangleCount;
                    }
                    return sum;
                }

                /** @brief UV 밀도(`Mesh::getUVDensity`)입니다. 면적 가중이라 작은 삼각형 하나가 평균을 흔들지 않는다. UV 를 펼치지 않은 메시(모든 UV 가 한 점)는 텍스처를 읽지 않으므로 0 이다. */
                float32 toUVDensity() const { return _doubleUVArea <= 0.0 ? 0.0f : static_cast<float32>( MathUtil::sqrt( _doubleArea / _doubleUVArea ) ); }

                /** @brief 평균 넓이 정삼각형의 변(`Mesh::getMeanEdgeLength`)입니다. 정삼각형의 넓이 = √3 / 4 × 변² 를 넓이의 두 배로 풀면 변² = 두 배 넓이 × 2 / √3 이다. */
                float32 toMeanEdgeLength() const
                {
                    constexpr float64 kEdgeSquaredPerDoubleArea = 1.1547005383792515;
                    return _triangleCount == 0 ? 0.0f : static_cast<float32>( MathUtil::sqrt( _doubleArea / static_cast<float64>( _triangleCount ) * kEdgeSquaredPerDoubleArea ) );
                }
            };

            /** @brief 텍셀 하나의 바이트 수(RGBA8)입니다. */
            static constexpr uint32 kTexelBytes = 4;
            /** @brief 빈 텍셀을 이웃 표면 색으로 채우는 횟수입니다(밉 · 쌍선형이 끌어오는 거리만큼). */
            static constexpr uint32 kPaddingPassCount = 4;
            /** @brief 덮인 텍셀의 알파 바이트입니다. */
            static constexpr uint8 kCoveredAlpha = 255u;
            /** @brief 이보다 작은 화면 넓이의 삼각형은 프레임에 그리지 않는다(옆에서 본 면). */
            static constexpr float32 kMinTriangleArea = 1.0e-12f;
            /** @brief 밉을 줄일 때 빈 텍셀에도 주는 무게입니다 — 다 빈 칸의 색이 끊기지 않게. */
            static constexpr float32 kEmptyTexelWeight = 1.0e-3f;
            /** @brief 2 × 2 평균의 무게입니다. */
            static constexpr float32 kBoxAverage = 0.25f;

            /** @brief 래스터 한 텍셀의 값(굽는 동안만)입니다. */
            struct Texel
            {
                float4  _albedo{}; ///< 선형 rgb · 덮임 a(채운 빈 텍셀은 아주 작은 양수 — `padEmptyTexels`)
                float3  _normal{};
                float32 _depth{ 0.0f }; ///< 카메라 쪽 높이(+ 가 가깝다). 깊이 시험이 큰 값을 남긴다
                uint8   _bCovered{ SW_FALSE };
            };

            /** @brief sRGB 텍셀을 반복(wrap) 최근접으로 읽어 선형 색으로 냅니다. 텍스처가 없으면 흰색이다. */
            static float4 sampleSurface( const MeshImpostorSurface& surface, float32 u, float32 v )
            {
                const bool bNoTexture = surface._listTexel.empty() || surface._width == 0 || surface._height == 0;
                if ( bNoTexture )
                    return float4{ 1.0f, 1.0f, 1.0f, 1.0f };
                const float32 wrappedU = u - MathUtil::floor( u );
                const float32 wrappedV = v - MathUtil::floor( v );
                const uint32  x        = MathUtil::min( static_cast<uint32>( wrappedU * static_cast<float32>( surface._width ) ), surface._width - 1u );
                const uint32  y        = MathUtil::min( static_cast<uint32>( wrappedV * static_cast<float32>( surface._height ) ), surface._height - 1u );
                const uint8*  pTexel   = surface._listTexel.data() + ( static_cast<size_t>( y ) * surface._width + x ) * kTexelBytes;
                const Color   linear   = Color::fromBytes( pTexel[0], pTexel[1], pTexel[2], pTexel[3] ).toLinear();
                return float4{ linear._r, linear._g, linear._b, linear._a };
            }

            /**
             * @brief 삼각형마다(첫 인덱스 / 3) 그 삼각형이 든 구간 번호를 한 번에 짓습니다. 구간이 겹치면 앞 구간이 이기고, 어느 구간에도 안 들면 0 입니다.
             * @details 프레임 · 삼각형마다 구간 목록을 훑지 않는다(프레임 수 x 삼각형 수 x 구간 수 가 삼각형 수 + 구간 크기 합이 된다).
             */
            static vector<uint32> makeTriangleSurfaceIndices( const vector<MeshSection>& listSection, size_t indexCount )
            {
                vector<uint32> listTriangleSurface( indexCount / 3, 0u );
                for ( size_t sectionIndex = listSection.size(); sectionIndex-- > 0; )
                {
                    const MeshSection& section = listSection[sectionIndex];
                    const uint64       end     = MathUtil::min<uint64>( static_cast<uint64>( section._firstIndex ) + section._indexCount, indexCount );
                    // 삼각형의 첫 인덱스는 3 의 배수다 — 구간 시작이 3 의 배수가 아니면 다음 배수부터 센다.
                    for ( uint64 first = ( static_cast<uint64>( section._firstIndex ) + 2 ) / 3 * 3; first < end && first / 3 < listTriangleSurface.size(); first += 3 )
                    {
                        listTriangleSurface[static_cast<size_t>( first / 3 )] = static_cast<uint32>( sectionIndex );
                    }
                }
                return listTriangleSurface;
            }

            /**
             * @brief 프레임 하나를 굽습니다. 삼각형마다 프레임 그림 면에 직교로 투영하고 텍셀 중심의 무게 중심 좌표로 깊이 · 알베도 · 노멀을 고른다(양면 — 뒷면의 노멀은 뒤집는다).
             */
            static void rasterizeFrame( const MeshAssetData& data, const vector<MeshImpostorSurface>& listSurface, const vector<uint32>& listTriangleSurface, const MeshImpostor& impostor, const float3& direction,
                                        vector<Texel>& inoutListTexel )
            {
                float3 right{};
                float3 up{};
                MeshImpostor::makeFrameBasis( direction, right, up );
                const uint32  resolution = impostor._frameResolution;
                const float32 scale      = static_cast<float32>( resolution ) * 0.5f;
                const float32 inverseR   = 1.0f / impostor._radius;
                for ( size_t triangle = 0; triangle + 2 < data._listIndex.size(); triangle += 3 )
                {
                    const MeshImpostorSurface& surface = listSurface[listTriangleSurface[triangle / 3]];
                    const MeshVertex*          arrVertex[3];
                    float32                    arrX[3];
                    float32                    arrY[3];
                    float32                    arrZ[3];
                    for ( uint32 corner = 0; corner < 3; ++corner )
                    {
                        arrVertex[corner]   = &data._listVertex[data._listIndex[triangle + corner]];
                        const float3 offset = arrVertex[corner]->getPosition() - impostor._center;
                        // 픽셀 (x, y) 의 중심은 sx = (x + 0.5) / 해상도 × 2 - 1, sy = 1 - (y + 0.5) / 해상도 × 2 다(`makeFrameBasis`).
                        arrX[corner] = ( offset.dot( right ) * inverseR + 1.0f ) * scale;
                        arrY[corner] = ( 1.0f - offset.dot( up ) * inverseR ) * scale;
                        arrZ[corner] = offset.dot( direction ) * inverseR;
                    }
                    const float32 area = ( arrX[1] - arrX[0] ) * ( arrY[2] - arrY[0] ) - ( arrX[2] - arrX[0] ) * ( arrY[1] - arrY[0] );
                    if ( MathUtil::abs( area ) < kMinTriangleArea )
                        continue;
                    // 앞면은 시계 방향 감김이다(`RenderState` 기본, 왼손 좌표라 (p1 - p0) × (p2 - p0) 이 앞쪽). 프레임에서 뒷면이면 노멀을 뒤집는다 — 양면 머티리얼이
                    // SV_IsFrontFace 로 뒤집는 규칙과 같다. 정점 노멀 쪽으로 뒤집으면 바깥을 보게 다듬은 잎 노멀이 늘 빛을 받아 메시 LOD 보다 밝아진다.
                    const float3  corner0     = arrVertex[0]->getPosition();
                    const bool    bBackFace   = ( arrVertex[1]->getPosition() - corner0 ).cross( arrVertex[2]->getPosition() - corner0 ).dot( direction ) < 0.0f;
                    const float32 inverseArea = 1.0f / area;
                    const int32   lastPixel   = static_cast<int32>( resolution ) - 1;
                    const int32   minX        = MathUtil::max( 0, GridTopology::floorToCoordinate( MathUtil::min( arrX[0], MathUtil::min( arrX[1], arrX[2] ) ) ) );
                    const int32   maxX        = MathUtil::min( lastPixel, GridTopology::floorToCoordinate( MathUtil::max( arrX[0], MathUtil::max( arrX[1], arrX[2] ) ) ) );
                    const int32   minY        = MathUtil::max( 0, GridTopology::floorToCoordinate( MathUtil::min( arrY[0], MathUtil::min( arrY[1], arrY[2] ) ) ) );
                    const int32   maxY        = MathUtil::min( lastPixel, GridTopology::floorToCoordinate( MathUtil::max( arrY[0], MathUtil::max( arrY[1], arrY[2] ) ) ) );
                    for ( int32 y = minY; y <= maxY; ++y )
                    {
                        for ( int32 x = minX; x <= maxX; ++x )
                        {
                            const float32 pixelX = static_cast<float32>( x ) + 0.5f;
                            const float32 pixelY = static_cast<float32>( y ) + 0.5f;
                            // 감김 방향과 상관없이 넓이로 나눈 무게라 셋 다 0 이상이면 안이다.
                            const float32 w0               = ( ( arrX[1] - pixelX ) * ( arrY[2] - pixelY ) - ( arrX[2] - pixelX ) * ( arrY[1] - pixelY ) ) * inverseArea;
                            const float32 w1               = ( ( arrX[2] - pixelX ) * ( arrY[0] - pixelY ) - ( arrX[0] - pixelX ) * ( arrY[2] - pixelY ) ) * inverseArea;
                            const float32 w2               = 1.0f - w0 - w1;
                            const bool    bOutsideTriangle = w0 < 0.0f || w1 < 0.0f || w2 < 0.0f;
                            if ( bOutsideTriangle )
                                continue;
                            Texel&        texel = inoutListTexel[static_cast<size_t>( y ) * resolution + static_cast<size_t>( x )];
                            const float32 depth = arrZ[0] * w0 + arrZ[1] * w1 + arrZ[2] * w2;
                            if ( texel._bCovered == SW_TRUE && depth <= texel._depth )
                                continue;
                            const MeshVertex& v0      = *arrVertex[0];
                            const MeshVertex& v1      = *arrVertex[1];
                            const MeshVertex& v2      = *arrVertex[2];
                            const float2      uv      = v0.getUV() * w0 + v1.getUV() * w1 + v2.getUV() * w2;
                            const float4      texture = sampleSurface( surface, uv._x, uv._y );
                            float4            color   = float4{ v0._arrColor[0] * w0 + v1._arrColor[0] * w1 + v2._arrColor[0] * w2, v0._arrColor[1] * w0 + v1._arrColor[1] * w1 + v2._arrColor[1] * w2,
                                                                v0._arrColor[2] * w0 + v1._arrColor[2] * w1 + v2._arrColor[2] * w2, v0._arrColor[3] * w0 + v1._arrColor[3] * w1 + v2._arrColor[3] * w2 };
                            color                     = float4{ color._x * texture._x * surface._baseColor._x, color._y * texture._y * surface._baseColor._y, color._z * texture._z * surface._baseColor._z,
                                                                color._w * texture._w * surface._baseColor._w };
                            if ( surface._alphaCutoff > 0.0f && color._w < surface._alphaCutoff )
                                continue;
                            float3 normal = ( v0.getNormal() * w0 + v1.getNormal() * w1 + v2.getNormal() * w2 ).normalizedOr( direction, MathUtil::kEpsilon );
                            if ( bBackFace )
                                normal = normal * -1.0f;
                            texel._albedo   = float4{ color._x, color._y, color._z, 1.0f };
                            texel._normal   = normal;
                            texel._depth    = depth;
                            texel._bCovered = SW_TRUE;
                        }
                    }
                }
            }

            /** @brief 프레임 하나의 텍셀을 아틀라스 칸에 씁니다. 빈 텍셀은 덮임 0 이고 rgb 는 이웃 표면 값(`padEmptyTexels`)이다. */
            static void storeFrame( const vector<Texel>& listTexel, uint32 resolution, uint32 frameX, uint32 frameY, MeshImpostorAtlas& inoutAtlas )
            {
                for ( uint32 y = 0; y < resolution; ++y )
                {
                    for ( uint32 x = 0; x < resolution; ++x )
                    {
                        const Texel& texel   = listTexel[static_cast<size_t>( y ) * resolution + x];
                        const size_t offset  = ( ( static_cast<size_t>( frameY ) * resolution + y ) * inoutAtlas._size + static_cast<size_t>( frameX ) * resolution + x ) * kTexelBytes;
                        const Color  srgb    = Color{ texel._albedo._x, texel._albedo._y, texel._albedo._z, 1.0f }.toSRGB();
                        uint8*       pAlbedo = inoutAtlas._listAlbedo.data() + offset;
                        uint8*       pNormal = inoutAtlas._listNormalDepth.data() + offset;
                        pAlbedo[0]           = unorm8::fromFloat( srgb._r ).getRaw();
                        pAlbedo[1]           = unorm8::fromFloat( srgb._g ).getRaw();
                        pAlbedo[2]           = unorm8::fromFloat( srgb._b ).getRaw();
                        pAlbedo[3]           = texel._bCovered == SW_TRUE ? kCoveredAlpha : 0u;
                        pNormal[0]           = unorm8::fromFloat( texel._normal._x * 0.5f + 0.5f ).getRaw();
                        pNormal[1]           = unorm8::fromFloat( texel._normal._y * 0.5f + 0.5f ).getRaw();
                        pNormal[2]           = unorm8::fromFloat( texel._normal._z * 0.5f + 0.5f ).getRaw();
                        pNormal[3]           = unorm8::fromFloat( shadermath::ImpostorMath::encodeDepth( texel._depth ) ).getRaw(); // 카메라 쪽 구 끝 0 · 먼 끝 1
                    }
                }
            }

            /** @brief 빈 텍셀에 둘레 표면 텍셀의 평균 알베도 · 노멀을 넣습니다(덮임은 그대로 0). 한 번에 한 텍셀씩 번진다. */
            static void padEmptyTexels( vector<Texel>& inoutListTexel, uint32 resolution )
            {
                for ( uint32 pass = 0; pass < kPaddingPassCount; ++pass )
                {
                    const vector<Texel> listSource = inoutListTexel;
                    vector<uint8>       listFilled( listSource.size(), SW_FALSE );
                    for ( size_t index = 0; index < listSource.size(); ++index )
                    {
                        listFilled[index] = ( listSource[index]._bCovered == SW_TRUE || listSource[index]._albedo._w > 0.0f ) ? SW_TRUE : SW_FALSE;
                    }
                    for ( uint32 y = 0; y < resolution; ++y )
                    {
                        for ( uint32 x = 0; x < resolution; ++x )
                        {
                            const size_t index = static_cast<size_t>( y ) * resolution + x;
                            if ( listFilled[index] == SW_TRUE )
                                continue;
                            float4  albedoSum{};
                            float3  normalSum{};
                            float32 count = 0.0f;
                            for ( int32 offsetY = -1; offsetY <= 1; ++offsetY )
                            {
                                for ( int32 offsetX = -1; offsetX <= 1; ++offsetX )
                                {
                                    const int32 nx            = static_cast<int32>( x ) + offsetX;
                                    const int32 ny            = static_cast<int32>( y ) + offsetY;
                                    const bool  bOutsideFrame = nx < 0 || ny < 0 || nx >= static_cast<int32>( resolution ) || ny >= static_cast<int32>( resolution );
                                    if ( bOutsideFrame )
                                        continue;
                                    const size_t neighbor = static_cast<size_t>( ny ) * resolution + static_cast<size_t>( nx );
                                    if ( listFilled[neighbor] == SW_FALSE )
                                        continue;
                                    albedoSum = albedoSum + float4{ listSource[neighbor]._albedo._x, listSource[neighbor]._albedo._y, listSource[neighbor]._albedo._z, 0.0f };
                                    normalSum = normalSum + listSource[neighbor]._normal;
                                    count += 1.0f;
                                }
                            }
                            if ( count <= 0.0f )
                                continue;
                            // 채운 텍셀은 알베도 w 를 작은 양수로 둬 다음 회차의 원본이 된다(덮임 `_bCovered` 는 거짓 그대로).
                            inoutListTexel[index]._albedo = float4{ albedoSum._x / count, albedoSum._y / count, albedoSum._z / count, kEmptyTexelWeight };
                            inoutListTexel[index]._normal = normalSum.normalizedOr( float3{ 0.0f, 1.0f, 0.0f }, MathUtil::kEpsilon );
                        }
                    }
                }
            }

            /**
             * @brief 아틀라스 밉 하나를 아래 밉에서 2 × 2 평균으로 만듭니다. 알베도는 선형에서 덮임 무게로, 노멀(× 0.5 + 0.5 라 평균이 곧 벡터 평균) · 덮임 · 깊이는 그대로 평균한다.
             * @details 2 × 2 는 늘 같은 프레임 안이다(프레임 한 변이 2 의 거듭제곱이고 `kMinMipFrameResolution` 에서 멈춘다).
             */
            static void downsample( const vector<uint8>& listSource, uint32 sourceSize, bool bAlbedo, vector<uint8>& outListMip )
            {
                const uint32 size = sourceSize / 2u;
                outListMip.assign( static_cast<size_t>( size ) * size * kTexelBytes, 0u );
                for ( uint32 y = 0; y < size; ++y )
                {
                    for ( uint32 x = 0; x < size; ++x )
                    {
                        float32 arrSum[kTexelBytes]{};
                        float32 weightSum = 0.0f;
                        for ( uint32 corner = 0; corner < 4; ++corner )
                        {
                            const size_t source = ( ( static_cast<size_t>( y ) * 2u + ( corner >> 1u ) ) * sourceSize + static_cast<size_t>( x ) * 2u + ( corner & 1u ) ) * kTexelBytes;
                            const uint8* pTexel = listSource.data() + source;
                            if ( bAlbedo )
                            {
                                const Color   linear = Color::fromBytes( pTexel[0], pTexel[1], pTexel[2], pTexel[3] ).toLinear();
                                const float32 weight = unorm8::fromRaw( pTexel[3] ).toFloat() + kEmptyTexelWeight;
                                arrSum[0] += linear._r * weight;
                                arrSum[1] += linear._g * weight;
                                arrSum[2] += linear._b * weight;
                                arrSum[3] += unorm8::fromRaw( pTexel[3] ).toFloat();
                                weightSum += weight;
                            }
                            else
                            {
                                for ( uint32 channel = 0; channel < kTexelBytes; ++channel )
                                {
                                    arrSum[channel] += unorm8::fromRaw( pTexel[channel] ).toFloat();
                                }
                            }
                        }
                        uint8* pOut = outListMip.data() + ( static_cast<size_t>( y ) * size + x ) * kTexelBytes;
                        if ( bAlbedo )
                        {
                            const Color srgb = Color{ arrSum[0] / weightSum, arrSum[1] / weightSum, arrSum[2] / weightSum, 1.0f }.toSRGB();
                            pOut[0]          = unorm8::fromFloat( srgb._r ).getRaw();
                            pOut[1]          = unorm8::fromFloat( srgb._g ).getRaw();
                            pOut[2]          = unorm8::fromFloat( srgb._b ).getRaw();
                            pOut[3]          = unorm8::fromFloat( arrSum[3] * kBoxAverage ).getRaw();
                            continue;
                        }
                        // 노멀은 정규화하지 않는다. 짧아진 길이가 잎 노멀의 갈림이고 impostor.hlsl 이 그 길이로 확산을 줄인다(Toksvig 2004 의 평균 노멀 길이).
                        for ( uint32 channel = 0; channel < kTexelBytes; ++channel )
                        {
                            pOut[channel] = unorm8::fromFloat( arrSum[channel] * kBoxAverage ).getRaw();
                        }
                    }
                }
            }

            /** @brief 밉 사슬(`MeshImpostor::makeAtlasMipChain`)을 이어 붙여 DDS 하나로 씁니다. */
            [[nodiscard]] static bool writeMipChain( const AbsolutePath& path, const vector<vector<uint8>>& listMip, uint32 size, bool bAlbedo )
            {
                vector<uint8> payload;
                for ( const vector<uint8>& level : listMip )
                {
                    payload.insert( payload.end(), level.begin(), level.end() );
                }
                return ImageFileWriter::writeDDS( path, payload, size, size, static_cast<uint32>( listMip.size() ), bAlbedo ? DDSFormat::kDXGIFormatR8G8B8A8UnormSRGB : DDSFormat::kDXGIFormatR8G8B8A8Unorm );
            }

            /** @brief 메시 경로의 옆 폴더 안 `<이름><접미사>` 경로입니다(`ModelImporter::makeImportedSideFolder` 와 같은 폴더). */
            static string makeSidePath( string_view meshPath, string_view suffix )
            {
                const string                             folder{ PathUtil::removeExtension( meshPath ) };
                const string                             stem{ PathUtil::removeExtension( PathUtil::getFileNamePart( meshPath ) ) };
                StringBuilder<constant::buffer::kMax512> path;
                path.appendFormat( "%#/%#%#", folder, stem, suffix );
                return path.toString();
            }

            /** @brief `.mesh` 의 아틀라스 한 장을 내는 곁 파일 규칙입니다. 규칙 하나가 파일 하나라 두 장은 두 규칙이다. 식생이 이 이름으로 텍스처를 걸어 참조 칸이 없다. */
            template <bool bAlbedo>
            static string makeAtlasCompanion( string_view assetID )
            {
                if ( StringUtil::endsWith( assetID, MeshAssetFormat::kExtension, TextCase::IgnoreCase ) == false )
                    return {};
                return bAlbedo ? MeshImpostor::makeAlbedoPath( assetID ) : MeshImpostor::makeNormalDepthPath( assetID );
            }
        };
    } // namespace

    Mesh::Mesh( const CreateKey&, MeshCPUAccess cpuAccess, AssetID sourceAsset ) noexcept
        : _sourceAsset{ std::move( sourceAsset ) }
        , _sourceAssetHash{ _sourceAsset.isEmpty() ? 0u : Hash::compute( _sourceAsset.view(), TextCase::IgnoreCase ) }
        , _cpuAccess{ cpuAccess }
        , _renderData{ make_unique<MeshRenderData>( *this ) }
    {
    }

    Mesh::~Mesh() = default;

    bool Mesh::isSameContentList( const vector<Mesh*>& listMesh, const vector<IdentityToken>& listContentID )
    {
        // 주소가 아니라 내용 토큰을 본다 — 지워진 자리의 새 메시 · 정점을 바꾼 메시는 토큰이 다르다(토큰은 살아 있는 메시 하나의 것이다).
        if ( listContentID.size() != listMesh.size() )
            return false;
        for ( size_t index = 0; index < listMesh.size(); ++index )
        {
            const Mesh* pMesh = listMesh[index];
            if ( pMesh == nullptr || listContentID[index] != pMesh->_contentID )
                return false;
        }
        return true;
    }

    void Mesh::collectContentIDs( const vector<Mesh*>& listMesh, vector<IdentityToken>& outListContentID )
    {
        outListContentID.clear();
        for ( const Mesh* pMesh : listMesh )
        {
            outListContentID.push_back( pMesh != nullptr ? pMesh->_contentID : IdentityToken{} );
        }
    }

    MeshCPUView Mesh::getCPUView() const
    {
        if ( getCPUAccess() == MeshCPUAccess::Keep )
            return MeshCPUView{ this };
        SW_LOG_ERROR_ID( "Mesh.CPUVerticesReleased", "Mesh '%#': CPU vertices were read from a mesh that releases them after upload - request it with MeshCPUAccess::Keep", _sourceAsset.str() );
        return MeshCPUView{ nullptr };
    }

    bool Mesh::tryRetainCPUVertices()
    {
        ScopedLock<mutex> lock{ _cpuVertexMutex };
        if ( _bHoldsCPUVertices.load( std::memory_order_acquire ) == SW_FALSE )
            return false;
        _cpuAccess.store( MeshCPUAccess::Keep, std::memory_order_release );
        return true;
    }

    bool Mesh::retainCPUVertices()
    {
        const ScopedDeferredLog deferredLog;
        ScopedLock<mutex>       lock{ _cpuVertexMutex };
        if ( _bHoldsCPUVertices.load( std::memory_order_acquire ) == SW_FALSE && reloadCPUVertices() == false )
            return false;
        _cpuAccess.store( MeshCPUAccess::Keep, std::memory_order_release ); // 정점을 채운 뒤다 — 토큰을 얻은 스레드는 채운 정점을 본다
        return true;
    }

    uint64 Mesh::getCPUVertexBytes() const
    {
        const bool bHolds = _bHoldsCPUVertices.load( std::memory_order_acquire ) != SW_FALSE;
        return bHolds ? static_cast<uint64>( getDrawVertexCount() ) * sizeof( MeshVertex ) : 0u;
    }

    bool Mesh::tryRetainCPUVerticesFor( const utf8* pWhy )
    {
        if ( tryRetainCPUVertices() )
            return true;
        SW_LOG_ERROR_ID( "Mesh.CPUVerticesNeeded", "Mesh '%#': %# needs CPU vertices but the mesh already released them - request it with MeshCPUAccess::Keep", _sourceAsset.str(), pWhy );
        return false;
    }

    bool Mesh::ensureCPUVertices()
    {
        const ScopedDeferredLog deferredLog;
        ScopedLock<mutex>       lock{ _cpuVertexMutex };
        return _bHoldsCPUVertices.load( std::memory_order_acquire ) != SW_FALSE || reloadCPUVertices();
    }

    void Mesh::releaseCPUVertices()
    {
        ScopedLock<mutex> lock{ _cpuVertexMutex };
        if ( getCPUAccess() == MeshCPUAccess::Keep )
            return;
        _bHoldsCPUVertices.store( SW_FALSE, std::memory_order_release );
        _listVertex    = vector<MeshVertex>{}; // 용량까지 놓는다
        _listLODVertex = vector<MeshVertex>{};
    }

    bool Mesh::reloadCPUVertices()
    {
        MeshAssetData data{};
        if ( MeshAssetFormat::loadFromAsset( _sourceAsset, data ) == false )
        {
            SW_LOG_ERROR_ID( "Mesh.CPUVerticesUnreadable", "Mesh '%#': the released CPU vertices could not be read again from the file", _sourceAsset.str() );
            return false;
        }
        vector<MeshVertex> listLODVertex;
        for ( MeshLODLevel& level : data._listLOD )
        {
            listLODVertex.insert( listLODVertex.end(), std::make_move_iterator( level._listVertex.begin() ), std::make_move_iterator( level._listVertex.end() ) );
        }
        if ( data._listVertex.size() != _vertexCount || listLODVertex.size() != _lodVertexCount )
        {
            SW_LOG_ERROR_ID( "Mesh.CPUVerticesChanged", "Mesh '%#': the file has %# + %# vertices but the loaded mesh has %# + %# - reload the mesh", _sourceAsset.str(), data._listVertex.size(),
                             listLODVertex.size(), _vertexCount, _lodVertexCount );
            return false;
        }
        _listVertex    = std::move( data._listVertex );
        _listLODVertex = std::move( listLODVertex );
        _bHoldsCPUVertices.store( SW_TRUE, std::memory_order_release );
        return true;
    }

    const vector<MeshVertex>& MeshCPUView::getVertices() const
    {
        static const vector<MeshVertex> s_listEmpty;
        return _pMesh != nullptr ? _pMesh->_listVertex : s_listEmpty;
    }

    const vector<MeshVertex>& MeshCPUView::getCurrentVertices() const
    {
        const bool bDynamic = _pMesh != nullptr && _pMesh->_pDynamicVertices != nullptr;
        return bDynamic ? _pMesh->_pDynamicVertices->_listVertex : getVertices();
    }

    const vector<MeshVertex>& MeshCPUView::getLODVertices() const
    {
        static const vector<MeshVertex> s_listEmpty;
        return _pMesh != nullptr ? _pMesh->_listLODVertex : s_listEmpty;
    }

    shared_ptr<Mesh> Mesh::create( MeshCPUAccess cpuAccess )
    {
        // 되읽을 파일이 없는 메시가 정점을 놓으면 장치가 바뀔 때 되살릴 수 없다.
        SW_LOG_ASSERT( cpuAccess == MeshCPUAccess::Keep, "A mesh without a source file cannot release its CPU vertices - use Mesh::createForAsset" );
        // Material 과 MaterialInstance 와 같은 규칙이다. 제어 블록(소멸 코드)이 Engine.dll 에 있어야
        // 게임 모듈이 만든 메시를 엔진이 마지막까지 보관할 수 있다. 도형을 채우는 것은 PrimitiveMeshBuilder 의 일이다.
        return sw::make_shared<Mesh>( CreateKey{}, cpuAccess, AssetID{} );
    }

    shared_ptr<Mesh> Mesh::createForAsset( const AssetID& sourceAsset, MeshCPUAccess cpuAccess )
    {
        SW_LOG_ASSERT( sourceAsset.isEmpty() == false, "A mesh asset needs its source id - it is read again after the CPU vertices are released" );
        return sw::make_shared<Mesh>( CreateKey{}, cpuAccess, sourceAsset );
    }

    shared_ptr<Mesh> Mesh::createFromAssetData( const AssetID& sourceAsset, MeshAssetData&& data, MeshCPUAccess cpuAccess )
    {
        shared_ptr<Mesh> loaded = createForAsset( sourceAsset, cpuAccess );
        // 구간 · LOD 가 정점과 맞지 않으면 파일이 깨진 것이다. 구간 · LOD 없는 메시로 두지 않고 읽기 실패로 알린다.
        return loaded->replaceContent( std::move( data ) ) ? loaded : nullptr;
    }

    bool Mesh::replaceContent( MeshAssetData&& data )
    {
        // 읽기가 인덱스 범위를 이미 봤다. 실패는 깨진 파일 하나뿐이고 아래 판정이 함께 진다. 스킨 · 모프가 있으면 메시가 저절로 `Keep` 이 된다.
        // 빈 스킨 · 모프도 넘긴다. 그래야 제자리 교체에서 옛 값이 지워진다.
        const bool bGeometry = setGeometryWithTangents( std::move( data._listVertex ), std::move( data._listIndex ) );
        const bool bSkin     = setSkin( std::move( data._listSkinVertex ), std::move( data._skinBinding ) );
        const bool bMorph    = setMorphTargets( std::move( data._listMorphTarget ) );
        setImpostor( data._impostor );
        return bGeometry && bSkin && bMorph && setSections( std::move( data._listSection ) ) && setLODs( std::move( data._listLOD ) );
    }

    shared_ptr<Mesh> Mesh::acquireRigidSkinSource( const Mesh& source )
    {
        // 표는 에셋 매니저가 소유하는 내장 캐시다(내장 도형과 같은 길) — 함수 안 static 표였을 때는 프로세스 끝까지 살아, 다 쓴 원본의 make_shared 블록을
        // 만료된 weak_ptr 가 붙들어 종료 누수 보고에 찍혔다. 엔진 수명이면 종료와 재초기화가 다른 캐시와 같이 비운다.
        return engine::getSubsystem<AssetManager>().getAssetCache<AssetCache<RigidSkinMeshCachePolicy>>().acquire( source._contentID, [&source]( const IdentityToken& )
        { return createRigidSkinSource( source ); } );
    }

    shared_ptr<Mesh> Mesh::createRigidSkinSource( const Mesh& source )
    {
        shared_ptr<Mesh> rigid = create( MeshCPUAccess::Keep );
        (void)rigid->setGeometryWithTangents( vector<MeshVertex>( source._listVertex ), vector<uint32>( source._listIndex ) );
        // 기본 영향이 본 0 에 가중치 1 이다(`MeshSkinVertex`).
        (void)rigid->setSkin( vector<MeshSkinVertex>( source._listVertex.size() ), MeshSkinBinding::makeIdentity( 1u ) ); // 정점마다 본 0 이라 맞는다
        (void)rigid->setMorphTargets( source._listMorphTarget );                                                          // 원본이 이미 검사를 지났다
        (void)rigid->setSections( source._listSection );                                                                  // 원본이 이미 검사를 지났다
        // 단계도 따라온다 — 원본이 `setLODs` 검사를 지난 단계이고 정점 · 인덱스 수가 같아 그릴 흐름 번호가 그대로다. 스킨만 본 0 가중치 1 로 채운다.
        if ( source._listLOD.empty() == false )
        {
            rigid->_contentID      = IdentityToken::make();
            rigid->_listLOD        = source._listLOD;
            rigid->_listLODVertex  = source._listLODVertex;
            rigid->_listLODIndex   = source._listLODIndex;
            rigid->_lodVertexCount = source._lodVertexCount;
            rigid->_listLODSkinVertex.resize( source._listLODVertex.size() );
            for ( MeshLOD& lod : rigid->_listLOD )
            {
                lod._listJoint.assign( 1u, uint16{ 0 } ); // 기본 영향은 본 0 하나다(원본 단계의 관절 목록은 원본 스킨의 것)
            }
        }
        return rigid;
    }

    void Mesh::setVertices( const vector<MeshVertex>& listVertex )
    {
        vector<MeshVertex> listCopy = listVertex;
        setVertices( std::move( listCopy ) );
    }

    void Mesh::setBuildVertices( const vector<MeshBuildVertex>& listVertex )
    {
        vector<MeshVertex> listConvertedVertex;
        listConvertedVertex.reserve( listVertex.size() );
        for ( const MeshBuildVertex& source : listVertex )
        {
            listConvertedVertex.push_back( MeshVertex::make( source._position, source._normal, source._uv, source._color ) );
        }
        setVertices( std::move( listConvertedVertex ) );
    }

    void Mesh::setVertices( vector<MeshVertex>&& listVertex )
    {
        computeTangents( listVertex );
        vector<uint32> listIndex = makeTriangleListIndices( static_cast<uint32>( listVertex.size() ) );
        // 번호가 모두 정점 안이라 검사가 지지 않는다(마지막 덜 찬 삼각형은 인덱스가 없다).
        (void)setGeometryWithTangents( std::move( listVertex ), std::move( listIndex ) );
    }

    bool Mesh::setGeometry( vector<MeshVertex>&& listVertex, vector<uint32>&& listIndex )
    {
        computeTangents( listVertex, listIndex );
        return setGeometryWithTangents( std::move( listVertex ), std::move( listIndex ) );
    }

    bool Mesh::setDynamicVertices( vector<MeshVertex>&& listVertex )
    {
        const bool bFirst         = _bDynamic == SW_FALSE;
        const bool bTriangleList  = listVertex.empty() == false && listVertex.size() % 3 == 0;
        const bool bCountMismatch = bFirst == false && listVertex.size() != _vertexCount;
        // 놓을 수 있는 CPU 정점 · 스킨 메시는 동적이 될 수 없다 — 렌더 스레드가 `_listVertex` 를 읽고, 모프 풀의 스킨 표는 처음 정점에 맞춘 것이다.
        const bool bStaticOnly        = getCPUAccess() != MeshCPUAccess::Keep || _listSkinVertex.empty() == false;
        const bool bCannotTurnDynamic = bFirst && bStaticOnly;
        const bool bRefused           = bTriangleList == false || bCountMismatch || bCannotTurnDynamic;
        if ( bRefused )
            return false;
        shared_ptr<MeshDynamicVertices> pVertices = sw::make_shared<MeshDynamicVertices>();
        if ( bFirst )
        {
            // `_listVertex` · 인덱스는 여기서 한 번 만들고 다시 바꾸지 않는다 — 렌더 스레드가 읽는 값이다.
            setVertices( std::move( listVertex ) );
            _bDynamic              = SW_TRUE;
            pVertices->_listVertex = _listVertex;
        }
        else
        {
            computeDynamicTangents( listVertex );
            pVertices->_listVertex = std::move( listVertex );
            const AABB bounds      = computeLocalBounds( pVertices->_listVertex );
            _localBoundsMin        = bounds._min;
            _localBoundsMax        = bounds._max;
            _localBoundsCenter     = bounds.getCenter();
            _boundingRadius        = computeBoundingRadius( pVertices->_listVertex, _localBoundsCenter );
        }
        pVertices->_boundsMin      = _localBoundsMin;
        pVertices->_boundsMax      = _localBoundsMax;
        pVertices->_boundsCenter   = _localBoundsCenter;
        pVertices->_boundingRadius = _boundingRadius;
        _pDynamicVertices          = std::move( pVertices );
        return true;
    }

    bool Mesh::setGeometryWithTangents( vector<MeshVertex>&& listVertex, vector<uint32>&& listIndex )
    {
        if ( rejectDynamicChange( "geometry" ) ) // 동적 메시의 기하는 `setDynamicVertices` 로만 바꾼다
            return false;
        _renderData->releaseBuffers();
        // 낮은 단계는 옛 LOD 0 에서 만든 것이다 — 정점이 바뀌면 맞지 않으므로 뗀다(읽기는 정점 뒤에 `setLODs` 로 다시 건다).
        clearLODs();
        _contentID               = IdentityToken::make();
        const uint32 vertexCount = static_cast<uint32>( listVertex.size() );
        const bool   bValid      = MeshInternal::isTriangleList( listIndex, vertexCount );
        if ( bValid == false )
        {
            SW_LOG_ERROR_ID( "Mesh.MeshIndicesOutOfRange", "Mesh indices (%#) are not whole triangles or name a vertex past %# - the mesh is empty", listIndex.size(), vertexCount );
            listVertex.clear();
            listIndex.clear();
        }
        // 스킨 · 모프는 정점 번호로, 구간은 인덱스 범위로 옛 기하를 가리킨다. 수가 바뀌면(실패로 비운 메시 포함) 범위 밖을 읽으므로 뗀다.
        // 수가 같으면 정점 값만 고친 갱신이라 둔다(번호 · 범위가 그대로 안이다).
        if ( listVertex.size() != _vertexCount )
        {
            _listSkinVertex.clear();
            _skinBinding = MeshSkinBinding{};
            _listMorphTarget.clear();
        }
        if ( listIndex.size() != _listIndex.size() )
            _listSection.clear();
        _listVertex  = std::move( listVertex );
        _listIndex   = std::move( listIndex );
        _vertexCount = static_cast<uint32>( _listVertex.size() );
        if ( bValid )
            _bHoldsCPUVertices.store( SW_TRUE, std::memory_order_release ); // 새 내용이다 — 올린 뒤 다시 놓는다
        refreshBoundingRadius();
        const MeshInternal::TriangleAreaSum areaSum = MeshInternal::TriangleAreaSum::compute( _listVertex, _listIndex );
        _uvDensity                                  = areaSum.toUVDensity();
        _meanEdgeLength                             = areaSum.toMeanEdgeLength();
        return bValid;
    }

    vector<uint32> Mesh::makeTriangleListIndices( uint32 vertexCount )
    {
        vector<uint32> listIndex( vertexCount - vertexCount % 3 );
        for ( uint32 index = 0; index < listIndex.size(); ++index )
        {
            listIndex[index] = index;
        }
        return listIndex;
    }

    void Mesh::weldTriangleList( const vector<MeshVertex>& listTriangleVertex, vector<MeshVertex>& outListVertex, vector<uint32>& outListIndex )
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
        vector<uint32> listOutput( cornerCount, constant::invalid_index::kUint32 );
        outListIndex.reserve( cornerCount );
        for ( uint32 corner = 0; corner < cornerCount; ++corner )
        {
            const uint32 representative = listRepresentative[corner];
            if ( listOutput[representative] == constant::invalid_index::kUint32 )
            {
                listOutput[representative] = static_cast<uint32>( outListVertex.size() );
                outListVertex.push_back( listTriangleVertex[representative] );
            }
            outListIndex.push_back( listOutput[representative] );
        }
    }

    void Mesh::setTriangleListWelded( vector<MeshVertex> listTriangleVertex )
    {
        computeTangents( listTriangleVertex );
        vector<MeshVertex> listVertex;
        vector<uint32>     listIndex;
        weldTriangleList( listTriangleVertex, listVertex, listIndex );
        (void)setGeometryWithTangents( std::move( listVertex ), std::move( listIndex ) ); // 번호는 방금 만든 고유 정점 안이다
    }

    void Mesh::clearLODs()
    {
        _listLOD.clear();
        _lodVertexCount = 0;
        _listLODVertex.clear();
        _listLODIndex.clear();
        _listLODSkinVertex.clear();
    }

    bool Mesh::rejectDynamicChange( const utf8* pWhat ) const
    {
        if ( _bDynamic == SW_FALSE )
            return false;
        SW_LOG_ERROR_ID( "Mesh.DynamicMeshRefusesChange", "Mesh '%#': %# cannot be set on a dynamic mesh (setDynamicVertices) - the mesh is unchanged", _sourceAsset.str(), pWhat );
        return true;
    }

    bool Mesh::setLODs( vector<MeshLODLevel> listLevel )
    {
        if ( rejectDynamicChange( "LODs" ) )
            return false;
        _renderData->releaseBuffers();
        clearLODs();
        _contentID = IdentityToken::make();
        if ( listLevel.empty() )
            return true;
        if ( _bHoldsCPUVertices.load( std::memory_order_acquire ) == SW_FALSE )
        {
            SW_LOG_ERROR_ID( "Mesh.MeshLODsNeedCPUVertices", "Mesh '%#': LODs were set after the CPU vertices were released - set the geometry again first - the mesh keeps LOD 0 only", _sourceAsset.str() );
            return false;
        }
        if ( _vertexAnimation != nullptr )
        {
            SW_LOG_ERROR_ID( "Mesh.MeshLODsNeedMesh", "Mesh LODs need a mesh without vertex animation - the mesh keeps LOD 0 only" );
            return false;
        }
        const bool bSkinned      = hasSkin();
        float32    previousError = 0.0f;
        uint32     firstVertex   = getVertexCount();
        uint32     firstIndex    = getIndexCount();
        for ( size_t levelIndex = 0; levelIndex < listLevel.size(); ++levelIndex )
        {
            MeshLODLevel& level       = listLevel[levelIndex];
            const uint32  vertexCount = static_cast<uint32>( level._listVertex.size() );
            const uint32  indexCount  = static_cast<uint32>( level._listIndex.size() );
            const bool    bTriangles  = vertexCount > 0 && indexCount > 0 && MeshInternal::isTriangleList( level._listIndex, vertexCount );
            // 거친 단계일수록 오차가 작아지지 않아야 `selectLOD` 가 첫 초과에서 멈출 수 있다(임포트가 앞 단계 오차와의 최대를 적는다).
            const bool bThreshold = MathUtil::isFinite( level._error ) && previousError <= level._error;
            // 스킨드 메시의 단계는 정점마다 스킨이 있고 뼈 번호가 스켈레톤 안이어야 하며, 스킨 없는 메시의 단계는 스킨이 없어야 한다.
            const bool bSkinMatches = ( bSkinned ? level._listSkinVertex.size() == level._listVertex.size() : level._listSkinVertex.empty() ) &&
                                      MeshInternal::areBoneIndicesInRange( level._listSkinVertex, getSkinBoneCount() );
            // 구간 있는 메시의 단계는 구간마다 범위가 하나씩(LOD 0 구간 순서) 이 단계 인덱스 안의 온전한 삼각형이다.
            bool bSectionsMatch = level._listSectionRange.size() == _listSection.size();
            for ( size_t sectionIndex = 0; bSectionsMatch && sectionIndex < level._listSectionRange.size(); ++sectionIndex )
            {
                const MeshLODSectionRange& range = level._listSectionRange[sectionIndex];
                bSectionsMatch                   = MeshInternal::isTriangleRange( range._firstIndex, range._indexCount, indexCount );
            }
            if ( bSectionsMatch == false )
            {
                SW_LOG_ERROR_ID( "Mesh.MeshLODSectionRanges", "Mesh LOD %# has %# section ranges for %# sections, or a range that is not whole in-range triangles - the mesh keeps LOD 0 only",
                                 levelIndex + 1, static_cast<uint32>( level._listSectionRange.size() ), static_cast<uint32>( _listSection.size() ) );
                clearLODs();
                return false;
            }
            const bool bShapeOk = bTriangles && bThreshold;
            if ( bShapeOk == false || bSkinMatches == false )
            {
                SW_LOG_ERROR_ID( "Mesh.MeshLODVerticesError",
                                 "Mesh LOD %# has %# vertices, %# indices and error %# - it needs whole in-range triangles, a finite error of at least %# and (skinned meshes) one in-range skin per vertex - the mesh keeps LOD 0 only",
                                 levelIndex + 1, vertexCount, indexCount, level._error, previousError );
                clearLODs();
                return false;
            }
            MeshLOD lod{ firstIndex, indexCount, firstVertex, vertexCount, level._error, {}, MeshInternal::collectWeightedBones( level._listSkinVertex, getSkinBoneCount() ) };
            for ( const MeshLODSectionRange& range : level._listSectionRange )
            {
                lod._listSectionRange.push_back( MeshLODSectionRange{ firstIndex + range._firstIndex, range._indexCount } );
            }
            _listLOD.push_back( std::move( lod ) );
            _listLODVertex.insert( _listLODVertex.end(), std::make_move_iterator( level._listVertex.begin() ), std::make_move_iterator( level._listVertex.end() ) ); // 매개변수는 값 인자라 옮겨도 된다
            // 단계의 번호는 그 단계 정점 안이다 — 정점 흐름 번호로 옮겨 싣는다(드로우의 baseVertex 가 0 이다).
            for ( const uint32 index : level._listIndex )
            {
                _listLODIndex.push_back( firstVertex + index );
            }
            _listLODSkinVertex.insert( _listLODSkinVertex.end(), std::make_move_iterator( level._listSkinVertex.begin() ), std::make_move_iterator( level._listSkinVertex.end() ) );
            firstVertex += vertexCount;
            firstIndex += indexCount;
            previousError = level._error;
        }
        _lodVertexCount = static_cast<uint32>( _listLODVertex.size() );
        return true;
    }

    void Mesh::setImpostor( const MeshImpostor& impostor )
    {
        const bool bEmpty = impostor._framesPerAxis == 0u; // 빈 서술은 떼기다(임포스터 없는 `.mesh` 를 다시 읽었다)
        if ( bEmpty == false && impostor.isValid() == false )
        {
            SW_LOG_ERROR_ID( "Mesh.ImpostorInvalid", "Mesh '%#': impostor with %# frames per axis, %# px frames and radius %# is out of range - the mesh has no impostor", _sourceAsset.str(),
                             impostor._framesPerAxis, impostor._frameResolution, impostor._radius );
            _impostor = MeshImpostor{};
            return;
        }
        _impostor = bEmpty ? MeshImpostor{} : impostor;
    }

    void Mesh::computeTangents( vector<MeshVertex>& inoutListVertex )
    {
        computeTangents( inoutListVertex, makeTriangleListIndices( static_cast<uint32>( inoutListVertex.size() ) ) );
    }

    namespace
    {
        /** @brief `Mesh::computeTangents` 의 몸통입니다. @p listOrder 는 `MeshInternal::makeWeldOrder` 가 같은 정점들로 세운 순서입니다(탄젠트는 키 밖이라 이 계산 뒤에도 유효해 `refineSeamEdges` 와 나눠 쓴다). */
        void computeTangentsOrdered( vector<MeshVertex>& inoutListVertex, const vector<uint32>& listIndex, const vector<MeshInternal::WeldItem>& listOrder )
        {
            // 1) 의 면 계산은 키를 바꾸지 않으므로 2) · 3) 이 같은 정렬 순서를 쓴다.
            const uint32   vertexCount = static_cast<uint32>( inoutListVertex.size() );
            const uint32   indexCount  = static_cast<uint32>( listIndex.size() );
            vector<float3> listTangent( vertexCount, float3{} );
            vector<float3> listBitangent( vertexCount, float3{} );

            // 1) 면마다 UV 기울기 → 탄젠트 · 바이탄젠트(정규화)를 모서리 각도로 가중해 그 정점에 더한다.
            for ( uint32 triangleStart = 0; triangleStart + 2 < indexCount; triangleStart += 3 )
            {
                const uint32 arrCorner[3]      = { listIndex[triangleStart], listIndex[triangleStart + 1], listIndex[triangleStart + 2] };
                const bool   bCornerOutOfRange = arrCorner[0] >= vertexCount || arrCorner[1] >= vertexCount || arrCorner[2] >= vertexCount;
                if ( bCornerOutOfRange )
                    continue; // 범위 밖 번호는 `setGeometry` 가 거절한다 — 여기서는 읽지 않기만 한다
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
                    const float32 angle      = MeshInternal::computeCornerAngle( toNext, toPrevious );
                    listTangent[arrCorner[corner]] += unitTangent * angle;
                    listBitangent[arrCorner[corner]] += unitBitangent * angle;
                }
            }

            // 2) 위치 · 노멀 · UV 가 비트까지 같은 정점끼리 묶어 합친다(삼각형 목록 정점이나 색 · 스킨만 다른 정점은 이웃 면의 같은 정점이 따로 있다).
            // 손잡이는 묶음 합 · 적기가 함께 읽으므로 정점마다 한 번 구해 둔다(정렬 순서 칸).
            vector<uint8> listSide( vertexCount );
            uint32        groupStart = 0;
            while ( groupStart < vertexCount )
            {
                uint32 groupEnd = groupStart + 1;
                while ( groupEnd < vertexCount && MeshInternal::isSameWeldKey( listOrder[groupStart], listOrder[groupEnd] ) )
                {
                    ++groupEnd;
                }
                // 거울 UV 이음매에서는 같은 키에 손잡이(바이탄젠트 부호)가 다른 면이 만난다 — 부호마다 따로 더한다(MikkTSpace 도 손잡이가 다르면 묶지 않는다).
                float3 arrGroupTangent[2]{};
                float3 arrGroupBitangent[2]{};
                for ( uint32 orderIndex = groupStart; orderIndex < groupEnd; ++orderIndex )
                {
                    const uint32 vertexIndex = listOrder[orderIndex]._vertexIndex;
                    const uint32 side        = MeshInternal::computeHandednessSide( inoutListVertex[vertexIndex], listTangent[vertexIndex], listBitangent[vertexIndex] );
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
                        MeshInternal::storeTangent( vertex, arrGroupTangent[side], arrGroupBitangent[side] );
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
                while ( groupEnd < vertexCount && MeshInternal::isSamePosition( listOrder[groupStart], listOrder[groupEnd] ) )
                {
                    ++groupEnd;
                }
                const bool bSeam = MeshInternal::isSameWeldKey( listOrder[groupStart], listOrder[groupEnd - 1] ) == false;
                for ( uint32 orderIndex = groupStart; bSeam && orderIndex < groupEnd; ++orderIndex )
                {
                    float32& tangentW = inoutListVertex[listOrder[orderIndex]._vertexIndex]._arrTangent[3];
                    tangentW          = MeshVertex::makeSeamTangentW( tangentW, MeshVertex::kSeamEdgeMaskAll ); // 변은 가르지 않았다 — 임포트 · 내장 도형은 `refineSeamEdges` 가 가른다
                }
                groupStart = groupEnd;
            }
        }

        /** @brief `Mesh::refineSeamEdges` 의 몸통입니다. @p listOrder 는 `computeTangentsOrdered` 와 같은 순서입니다. */
        void refineSeamEdgesOrdered( vector<MeshVertex>& inoutListVertex, const vector<uint32>& listIndex, const vector<MeshInternal::WeldItem>& listOrder )
        {
            // 1) 묶음(위치 · 노멀 · UV 가 같은 정점들)과 위치에 정렬 순서로 번호를 매긴다.
            const uint32   vertexCount = static_cast<uint32>( inoutListVertex.size() );
            vector<uint32> listWeld( vertexCount );
            vector<uint32> listWeldPosition;
            vector<uint8>  listSeamPosition;
            for ( uint32 orderIndex = 0; orderIndex < vertexCount; ++orderIndex )
            {
                const uint32 vertexIndex  = listOrder[orderIndex]._vertexIndex;
                const bool   bNewPosition = orderIndex == 0 || MeshInternal::isSamePosition( listOrder[orderIndex - 1], listOrder[orderIndex] ) == false;
                const bool   bNewWeld     = bNewPosition || MeshInternal::isSameWeldKey( listOrder[orderIndex - 1], listOrder[orderIndex] ) == false;
                if ( bNewPosition )
                    listSeamPosition.push_back( uint8{ 0 } );
                else if ( bNewWeld )
                    listSeamPosition.back() = 1; // 한 위치에 묶음이 둘 이상
                if ( bNewWeld )
                    listWeldPosition.push_back( static_cast<uint32>( listSeamPosition.size() - 1 ) );
                listWeld[vertexIndex] = static_cast<uint32>( listWeldPosition.size() - 1 );
            }

            // 2) 변을 위치 쌍으로 모은다 — 한 위치 쌍에 묶음 쌍이 둘 이상이면 양쪽 UV · 노멀이 다른 이음매 변이다(끝점 하나만 갈린 다트의 끝 포함).
            vector<MeshInternal::WeldEdge> listEdge;
            listEdge.reserve( listIndex.size() );
            for ( size_t triangleStart = 0; triangleStart + 2 < listIndex.size(); triangleStart += 3 )
            {
                for ( size_t corner = 0; corner < 3; ++corner )
                {
                    const uint32 from = listIndex[triangleStart + corner];
                    const uint32 to   = listIndex[triangleStart + ( corner + 1 ) % 3];
                    if ( from >= vertexCount || to >= vertexCount )
                        continue; // 범위 밖 번호는 `setGeometry` 가 거절한다 — 여기서는 읽지 않기만 한다
                    const uint32 fromPosition = listWeldPosition[listWeld[from]];
                    const uint32 toPosition   = listWeldPosition[listWeld[to]];
                    if ( fromPosition < toPosition )
                        listEdge.push_back( MeshInternal::WeldEdge{ fromPosition, toPosition, listWeld[from], listWeld[to] } );
                    else if ( toPosition < fromPosition )
                        listEdge.push_back( MeshInternal::WeldEdge{ toPosition, fromPosition, listWeld[to], listWeld[from] } );
                }
            }
            VectorUtil::sort( listEdge, &MeshInternal::isWeldEdgeLess );
            vector<MeshInternal::WeldEdge> listSeamEdge;
            vector<MeshInternal::WeldLink> listLink; // 이음매가 아닌 변이 잇는 묶음 쌍(양쪽 방향)
            size_t                         groupStart = 0;
            while ( groupStart < listEdge.size() )
            {
                const size_t firstSeam = listSeamEdge.size();
                size_t       groupEnd  = groupStart;
                for ( ; groupEnd < listEdge.size() && listEdge[groupEnd]._positionLow == listEdge[groupStart]._positionLow && listEdge[groupEnd]._positionHigh == listEdge[groupStart]._positionHigh; ++groupEnd )
                {
                    const bool bRepeated = groupEnd > groupStart && MeshInternal::isWeldEdgeLess( listEdge[groupEnd - 1], listEdge[groupEnd] ) == false;
                    if ( bRepeated == false )
                        listSeamEdge.push_back( listEdge[groupEnd] );
                }
                if ( listSeamEdge.size() - firstSeam == 1 )
                {
                    const MeshInternal::WeldEdge edge = listSeamEdge.back(); // 묶음 쌍이 하나 — 이음매가 아니다
                    listSeamEdge.pop_back();
                    listLink.push_back( MeshInternal::WeldLink{ edge._weldLow, edge._weldHigh } );
                    listLink.push_back( MeshInternal::WeldLink{ edge._weldHigh, edge._weldLow } );
                }
                else
                {
                    listSeamPosition[listEdge[groupStart]._positionLow]  = 1;
                    listSeamPosition[listEdge[groupStart]._positionHigh] = 1;
                }
                groupStart = groupEnd;
            }
            VectorUtil::sort( listLink, &MeshInternal::isWeldLinkLess );
            vector<uint32> listLinkStart( listWeldPosition.size() + 1, 0u );
            for ( const MeshInternal::WeldLink& link : listLink )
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
            for ( const MeshInternal::WeldEdge& edge : listSeamEdge )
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
    } // namespace

    void Mesh::computeTangents( vector<MeshVertex>& inoutListVertex, const vector<uint32>& listIndex )
    {
        computeTangentsOrdered( inoutListVertex, listIndex, MeshInternal::makeWeldOrder( inoutListVertex ) );
    }

    void Mesh::refineSeamEdges( vector<MeshVertex>& inoutListVertex, const vector<uint32>& listIndex )
    {
        refineSeamEdgesOrdered( inoutListVertex, listIndex, MeshInternal::makeWeldOrder( inoutListVertex ) );
    }

    void Mesh::computeTangentsAndRefineSeamEdges( vector<MeshVertex>& inoutListVertex, const vector<uint32>& listIndex )
    {
        const vector<MeshInternal::WeldItem> listOrder = MeshInternal::makeWeldOrder( inoutListVertex ); // 정렬 한 번을 둘이 나눠 쓴다
        computeTangentsOrdered( inoutListVertex, listIndex, listOrder );
        refineSeamEdgesOrdered( inoutListVertex, listIndex, listOrder );
    }

    void Mesh::computeDynamicTangents( vector<MeshVertex>& inoutListVertex )
    {
        SW_PROFILE_SCOPE( "GT.Mesh.dynamicTangents" );
        MeshInternal::normalizeSignedZeros( inoutListVertex );
        vector<MeshInternal::WeldItem> listOrder;
        if ( MeshInternal::tryReuseWeldOrder( inoutListVertex, _listDynamicWeldOrder, listOrder ) == false )
        {
            SW_PROFILE_COUNT( "GT.Mesh.dynamicWeldSorts", 1 ); // 묶음이 바뀐 갱신의 수 — 위상이 그대로인 메시(천)는 처음 한 번뿐이어야 한다
            listOrder = MeshInternal::makeWeldOrder( inoutListVertex );
            _listDynamicWeldOrder.resize( listOrder.size() );
            for ( size_t orderIndex = 0; orderIndex < listOrder.size(); ++orderIndex )
            {
                _listDynamicWeldOrder[orderIndex] = listOrder[orderIndex]._vertexIndex;
            }
        }
        // 인덱스는 첫 호출이 만든 0..n-1 그대로다(`setVertices`) — 갱신마다 다시 만들지 않는다.
        computeTangentsOrdered( inoutListVertex, _listIndex, listOrder );
    }

    bool MeshSkinBinding::hasSameBone( const MeshSkinBinding& other, size_t boneIndex ) const
    {
        for ( uint32 element = 0; element < MeshInternal::kMatrixElementCount; ++element )
        {
            if ( MathUtil::abs( _listInverseBind[boneIndex].data()[element] - other._listInverseBind[boneIndex].data()[element] ) > MathUtil::kCoarseEpsilon )
                return false;
        }
        return true;
    }

    bool MeshSkinBinding::hasSameLayout( const MeshSkinBinding& other ) const
    {
        const bool bSameLayout = _layoutHash == other._layoutHash || _layoutHash == kAnyLayout || other._layoutHash == kAnyLayout;
        return bSameLayout && _listInverseBind.size() == other._listInverseBind.size();
    }

    expected<vector<float4x4>> MeshSkinBinding::makeRebindMatrices( const MeshSkinBinding& target ) const
    {
        if ( target.getBoneCount() != getBoneCount() )
            return unexpected( Error{ ErrorType::InvalidArgument, "the bind poses have different bone counts - rebinding needs one matrix per bone of both" } );
        vector<float4x4> listRebind( _listInverseBind.size() );
        for ( size_t boneIndex = 0; boneIndex < _listInverseBind.size(); ++boneIndex )
        {
            listRebind[boneIndex] = _listInverseBind[boneIndex] * target._listInverseBind[boneIndex].inverse();
        }
        return listRebind;
    }

    void MeshSkinBinding::skinVertex( const vector<float4x4>& listMatrix, const MeshSkinVertex& skin, MeshVertex& inoutVertex )
    {
        const float3 position = inoutVertex.getPosition();
        const float3 normal   = inoutVertex.getNormal();
        float3       movedPosition{};
        float3       movedNormal{};
        float32      weightSum = 0.0f;
        for ( uint32 influence = 0; influence < 4; ++influence )
        {
            const float32 weight = skin._arrWeight[influence];
            if ( weight <= 0.0f || skin._arrJoint[influence] >= listMatrix.size() )
                continue;
            const float4x4& matrix = listMatrix[skin._arrJoint[influence]];
            movedPosition += float3::transform( position, matrix ) * weight;
            movedNormal += float3::transformVector( normal, matrix ) * weight;
            weightSum += weight;
        }
        if ( weightSum <= 0.0f )
            return;
        movedPosition = movedPosition * ( 1.0f / weightSum );
        movedNormal   = movedNormal.normalizedOr( normal, MathUtil::kEpsilon );
        inoutVertex.setPosition( movedPosition );
        inoutVertex.setNormal( movedNormal );
    }

    bool MeshSkinBinding::matches( const MeshSkinBinding& other ) const
    {
        if ( hasSameLayout( other ) == false )
            return false;
        for ( size_t boneIndex = 0; boneIndex < _listInverseBind.size(); ++boneIndex )
        {
            if ( hasSameBone( other, boneIndex ) == false )
                return false;
        }
        return true;
    }

    bool MeshSkinBinding::matchesForVertices( const MeshSkinBinding& other, const vector<MeshSkinVertex>& listSkin ) const
    {
        if ( hasSameLayout( other ) == false )
            return false;
        vector<uint8> listChecked( _listInverseBind.size(), SW_FALSE );
        for ( const MeshSkinVertex& skin : listSkin )
        {
            for ( uint32 influence = 0; influence < 4; ++influence )
            {
                const size_t boneIndex    = skin._arrJoint[influence];
                const bool   bBoneSkipped = boneIndex >= listChecked.size() || listChecked[boneIndex] != SW_FALSE;
                if ( skin._arrWeight[influence] <= 0.0f || bBoneSkipped )
                    continue;
                if ( hasSameBone( other, boneIndex ) == false )
                    return false;
                listChecked[boneIndex] = SW_TRUE;
            }
        }
        return true;
    }

    bool Mesh::setSkin( vector<MeshSkinVertex> listSkinVertex, MeshSkinBinding skinBinding )
    {
        if ( rejectDynamicChange( "a skin" ) )
            return false;
        // 낮은 단계는 옛 스킨(뼈 번호 · 있고 없음)에 맞춘 것이다 — 스킨을 바꾸면 뗀다(읽기는 스킨 뒤에 `setLODs` 로 다시 건다).
        clearLODs();
        _contentID = IdentityToken::make();
        _listSkinVertex.clear();
        _skinBinding = MeshSkinBinding{};
        if ( listSkinVertex.empty() )
            return true;
        const uint32 boneCount = skinBinding.getBoneCount();
        const bool   bMatches  = boneCount > 0 && listSkinVertex.size() == _vertexCount && MeshInternal::areBoneIndicesInRange( listSkinVertex, boneCount );
        if ( bMatches == false )
        {
            SW_LOG_ERROR_ID( "Mesh.MeshSkinMismatch", "Mesh '%#': skin has %# vertices for %# mesh vertices and %# bones, or a joint past the bones - the mesh has no skin", _sourceAsset.str(),
                             static_cast<uint32>( listSkinVertex.size() ), _vertexCount, boneCount );
            return false;
        }
        if ( tryRetainCPUVerticesFor( "skinning" ) == false ) // 휴지 자세를 CPU 정점에서 올린다(모프 풀)
            return false;
        _listSkinVertex = std::move( listSkinVertex );
        _skinBinding    = std::move( skinBinding );
        return true;
    }

    bool Mesh::setSections( vector<MeshSection> listSection )
    {
        const uint32 indexCount = getIndexCount();
        if ( _listLOD.empty() == false )
        {
            // 단계의 구간 범위는 지금 구간 순서를 따른다(`setLODs`). 구간이 비면 범위도 함께 비워 `MeshLOD::findSectionRange` 가 "범위 없음" 을 낸다.
            _listSection.clear();
            for ( MeshLOD& lod : _listLOD )
            {
                lod._listSectionRange.clear();
            }
            if ( listSection.empty() )
                return true;
            SW_LOG_ERROR_ID( "Mesh.MeshLODsSectionsNot", "Mesh has LODs - set the sections first, then the LODs with their section ranges (setLODs) - the mesh has no sections" );
            return false;
        }
        for ( size_t index = 0; index < listSection.size(); ++index )
        {
            const MeshSection& section = listSection[index];
            bool               bUnique = section._name.empty() == false && section._personVisibility < MeshViewVisibility::Count;
            for ( size_t other = 0; bUnique && other < index; ++other )
            {
                bUnique = listSection[other]._name != section._name;
            }
            const bool bValidSection = MeshInternal::isTriangleRange( section._firstIndex, section._indexCount, indexCount ) && bUnique;
            if ( bValidSection == false )
            {
                SW_LOG_ERROR_ID( "Mesh.MeshSectionDoesNot", "Mesh section '%#' [%#, +%#) does not fit %# indices, is not whole triangles, or repeats a name - the mesh has no sections", section._name.c_str(),
                                 section._firstIndex, section._indexCount, indexCount );
                _listSection.clear();
                return false;
            }
        }
        _listSection = std::move( listSection );
        return true;
    }

    optional<uint32> Mesh::findSectionIndex( const hashed_string& name ) const
    {
        return VectorUtil::findIndexBy<&MeshSection::_name, uint32>( _listSection, name );
    }

    bool Mesh::setMorphTargets( vector<MeshMorphTarget> listTarget )
    {
        _contentID = IdentityToken::make();
        _listMorphTarget.clear();
        if ( listTarget.empty() )
            return true;
        for ( const MeshMorphTarget& target : listTarget )
        {
            for ( const MeshMorphDelta& delta : target._listDelta )
            {
                if ( delta._vertexIndex < _vertexCount )
                    continue;
                SW_LOG_ERROR_ID( "Mesh.MeshMorphDeltaOutOfRange", "Mesh '%#': morph target '%#' moves vertex %# of %# - the mesh has no morph targets", _sourceAsset.str(), target._name.c_str(),
                                 delta._vertexIndex, _vertexCount );
                return false;
            }
        }
        if ( tryRetainCPUVerticesFor( "a morph target" ) == false )
            return false;
        _listMorphTarget = std::move( listTarget );
        return true;
    }

    optional<uint32> Mesh::findMorphTargetIndex( const hashed_string& name ) const
    {
        return VectorUtil::findIndexBy<&MeshMorphTarget::_name, uint32>( _listMorphTarget, name );
    }

    void Mesh::setVertexAnimation( shared_ptr<const MeshVertexAnimation> animation )
    {
        _vertexAnimation = std::move( animation );
        _contentID       = IdentityToken::make();
    }

    void Mesh::setGPUMorphEnabled( bool bEnabled )
    {
        // CPU 정점을 놓은 메시는 모프 풀에 휴지 자세를 올릴 수 없다 — 오류를 남기고 꺼 둔다.
        _bGPUMorph = bEnabled && tryRetainCPUVerticesFor( "GPU morphing" ) ? SW_TRUE : SW_FALSE;
    }

    void Mesh::setGPUDeformProgram( const vector<float4>& listProgram )
    {
        // 사본은 잠금 밖에서 만든다 - 렌더 스레드가 잠금을 오래 기다리지 않게 한다
        shared_ptr<const vector<float4>> program = listProgram.empty() ? nullptr : sw::make_shared<const vector<float4>>( listProgram );
        {
            ScopedLock<mutex> lock{ _deformProgramMutex };
            _deformProgram = std::move( program );
        }
        _deformProgramGeneration.fetch_add( 1u, std::memory_order_acq_rel );
    }

    shared_ptr<const vector<float4>> Mesh::getGPUDeformProgram() const
    {
        ScopedLock<mutex> lock{ _deformProgramMutex };
        return _deformProgram;
    }

    float32 Mesh::computeUVDensity( const vector<MeshVertex>& listVertex, const vector<uint32>& listIndex )
    {
        return MeshInternal::TriangleAreaSum::compute( listVertex, listIndex ).toUVDensity();
    }

    float32 Mesh::computeMeanEdgeLength( const vector<MeshVertex>& listVertex, const vector<uint32>& listIndex )
    {
        return MeshInternal::TriangleAreaSum::compute( listVertex, listIndex ).toMeanEdgeLength();
    }

    AABB Mesh::computeLocalBounds( const vector<MeshVertex>& listVertex )
    {
        if ( listVertex.empty() )
            return AABB{};
        AABB bounds = AABB::empty();
        for ( const MeshVertex& vertex : listVertex )
        {
            bounds = bounds.unionWith( vertex.getPosition() );
        }
        return bounds;
    }

    float32 Mesh::computeBoundingRadius( const vector<MeshVertex>& listVertex, const float3& center )
    {
        float32 maxLengthSquared = 0.0f;
        for ( const MeshVertex& vertex : listVertex )
        {
            maxLengthSquared = MathUtil::max( maxLengthSquared, ( vertex.getPosition() - center ).getLengthSquared() );
        }
        return MathUtil::sqrt( maxLengthSquared );
    }

    void Mesh::refreshBoundingRadius()
    {
        const AABB bounds  = computeLocalBounds( _listVertex );
        _localBoundsMin    = bounds._min;
        _localBoundsMax    = bounds._max;
        _localBoundsCenter = bounds.getCenter();
        _boundingRadius    = computeBoundingRadius( _listVertex, _localBoundsCenter );
    }

    void Mesh::setVertexFormat( MeshVertexFormat format )
    {
        if ( _vertexFormat == format )
            return;
        _vertexFormat = format;
        _contentID    = IdentityToken::make(); // 정점 풀이 다른 형식의 풀로 옮겨 다시 올린다
    }

    uint32 Mesh::getAttributeStreamOffset() const
    {
        return RHIMeshVertexStreams::computeAttributeOffset( getDrawVertexCount() );
    }

    bool MeshImpostor::isValid() const
    {
        const bool bFrames     = kMinFramesPerAxis <= _framesPerAxis && _framesPerAxis <= kMaxFramesPerAxis && _framesPerAxis % 2u == 0u;
        const bool bResolution = kMinFrameResolution <= _frameResolution && _frameResolution <= kMaxFrameResolution && MathUtil::isPowerOfTwo( _frameResolution );
        return bFrames && bResolution && getAtlasSize() <= kMaxAtlasSize && MathUtil::isFinite( _radius ) && _radius > 0.0f;
    }

    uint32 MeshImpostor::getMipCount() const
    {
        uint32 mipCount   = 1;
        uint32 resolution = _frameResolution;
        while ( resolution > kMinMipFrameResolution )
        {
            resolution /= 2u;
            ++mipCount;
        }
        return mipCount;
    }

    float2 MeshImpostor::encodeHemisphereOctahedral( const float3& direction )
    {
        const shadermath::ImpostorUV uv = shadermath::ImpostorMath::encodeHemisphereOctahedral( direction._x, direction._y, direction._z );
        return float2{ uv._u, uv._v };
    }

    float3 MeshImpostor::decodeHemisphereOctahedral( const float2& uv )
    {
        const shadermath::ImpostorDirection direction = shadermath::ImpostorMath::decodeHemisphereOctahedral( uv._x, uv._y );
        return float3{ direction._x, direction._y, direction._z };
    }

    void MeshImpostor::makeFrameBasis( const float3& direction, float3& outRight, float3& outUp )
    {
        const shadermath::ImpostorBasis basis = shadermath::ImpostorMath::makeFrameBasis( direction._x, direction._y, direction._z );
        outRight                              = float3{ basis._rightX, 0.0f, basis._rightZ };
        outUp                                 = float3{ basis._upX, basis._upY, basis._upZ };
    }

    float3 MeshImpostor::computeFrameDirection( uint32 frameX, uint32 frameY ) const
    {
        const float32 last = static_cast<float32>( _framesPerAxis - 1u );
        return decodeHemisphereOctahedral( float2{ static_cast<float32>( frameX ) / last, static_cast<float32>( frameY ) / last } );
    }

    MeshImpostor::FrameBlend MeshImpostor::selectFrames( const float3& localViewDirection ) const
    {
        const shadermath::ImpostorBlend blend = shadermath::ImpostorMath::selectFrames( localViewDirection._x, localViewDirection._y, localViewDirection._z, static_cast<float32>( _framesPerAxis ) );
        return FrameBlend{
            {blend._x0, blend._x1, blend._x2},
            {blend._y0, blend._y1, blend._y2},
            {blend._w0, blend._w1, blend._w2}
        };
    }

    bool MeshImpostor::bake( const BakeStepKey<MeshImpostor>& /*key*/, const MeshAssetData& data, const vector<MeshImpostorSurface>& listSurface, uint32 framesPerAxis, uint32 frameResolution, MeshImpostor& outImpostor,
                             MeshImpostorAtlas& outAtlas )
    {
        using Internal                    = MeshInternal;
        outImpostor                       = MeshImpostor{};
        outAtlas                          = MeshImpostorAtlas{};
        const size_t expectedSurfaceCount = data._listSection.empty() ? 1u : data._listSection.size();
        const bool   bNoGeometry          = data._listVertex.empty() || data._listIndex.empty();
        if ( bNoGeometry || listSurface.size() != expectedSurfaceCount )
        {
            SW_LOG_ERROR_ID( "MeshImpostor.BakeInput", "Impostor bake needs vertices, indices and one surface per section (%# surfaces for %# sections)", static_cast<uint32>( listSurface.size() ),
                             static_cast<uint32>( data._listSection.size() ) );
            return false;
        }
        // 경계 구는 메시와 같은 상자 중심 · 그 중심에서 가장 먼 정점이다(`Mesh::getLocalBoundsCenter` · `getBoundingRadius`).
        MeshImpostor impostor{};
        impostor._framesPerAxis   = framesPerAxis;
        impostor._frameResolution = frameResolution;
        impostor._center          = Mesh::computeLocalBounds( data._listVertex ).getCenter();
        impostor._radius          = Mesh::computeBoundingRadius( data._listVertex, impostor._center );
        if ( impostor.isValid() == false )
        {
            SW_LOG_ERROR_ID( "MeshImpostor.BakeSettings", "Impostor bake settings are out of range: %# frames per axis (even, %#..%#), %# px frames (power of two, %#..%#), atlas at most %# px, radius %#",
                             framesPerAxis, kMinFramesPerAxis, kMaxFramesPerAxis, frameResolution, kMinFrameResolution, kMaxFrameResolution, kMaxAtlasSize, impostor._radius );
            return false;
        }
        outAtlas._size = impostor.getAtlasSize();
        outAtlas._listAlbedo.assign( static_cast<size_t>( outAtlas._size ) * outAtlas._size * Internal::kTexelBytes, 0u );
        outAtlas._listNormalDepth.assign( outAtlas._listAlbedo.size(), 0u );
        const vector<uint32>    listTriangleSurface = Internal::makeTriangleSurfaceIndices( data._listSection, data._listIndex.size() );
        vector<Internal::Texel> listTexel;
        for ( uint32 frameY = 0; frameY < framesPerAxis; ++frameY )
        {
            for ( uint32 frameX = 0; frameX < framesPerAxis; ++frameX )
            {
                listTexel.assign( static_cast<size_t>( frameResolution ) * frameResolution, Internal::Texel{} );
                Internal::rasterizeFrame( data, listSurface, listTriangleSurface, impostor, impostor.computeFrameDirection( frameX, frameY ), listTexel );
                Internal::padEmptyTexels( listTexel, frameResolution );
                Internal::storeFrame( listTexel, frameResolution, frameX, frameY, outAtlas );
            }
        }
        outImpostor = impostor;
        return true;
    }

    bool MeshImpostor::writeAtlasTextures( const MeshImpostorAtlas& atlas, const AbsolutePath& albedoPath, const AbsolutePath& normalDepthPath ) const
    {
        using Internal                         = MeshInternal;
        const vector<vector<uint8>> listAlbedo = makeAtlasMipChain( atlas, true );
        const vector<vector<uint8>> listNormal = makeAtlasMipChain( atlas, false );
        if ( listAlbedo.empty() || listNormal.empty() )
            return false;
        return Internal::writeMipChain( albedoPath, listAlbedo, atlas._size, true ) && Internal::writeMipChain( normalDepthPath, listNormal, atlas._size, false );
    }

    vector<vector<uint8>> MeshImpostor::makeAtlasMipChain( const MeshImpostorAtlas& atlas, const bool bAlbedo ) const
    {
        vector<vector<uint8>> listMip;
        if ( isValid() == false || atlas._size != getAtlasSize() )
            return listMip;
        const uint32 mipCount = getMipCount();
        listMip.reserve( mipCount );
        listMip.push_back( bAlbedo ? atlas._listAlbedo : atlas._listNormalDepth );
        uint32 levelSize = atlas._size;
        for ( uint32 mip = 1; mip < mipCount; ++mip )
        {
            vector<uint8> listNext;
            MeshInternal::downsample( listMip.back(), levelSize, bAlbedo, listNext );
            levelSize /= 2u;
            listMip.push_back( std::move( listNext ) );
        }
        return listMip;
    }

    string MeshImpostor::makeAlbedoPath( string_view meshPath )
    {
        return MeshInternal::makeSidePath( meshPath, ".impostor_albedo.dds" );
    }

    string MeshImpostor::makeNormalDepthPath( string_view meshPath )
    {
        return MeshInternal::makeSidePath( meshPath, ".impostor_normal.dds" );
    }

    shared_ptr<Mesh> MeshImpostor::createCard() const
    {
        constexpr float32 arrCorner[4][3] = {
            {-1.0f, -1.0f, -1.0f},
            { 1.0f, -1.0f,  1.0f},
            { 1.0f,  1.0f, -1.0f},
            {-1.0f,  1.0f,  1.0f}
        };
        vector<MeshVertex> listVertex( 4 );
        for ( uint32 corner = 0; corner < 4; ++corner )
        {
            const float3 offset{ arrCorner[corner][0], arrCorner[corner][1], arrCorner[corner][2] };
            listVertex[corner] = MeshVertex::make( _center + offset * _radius, float3{ 0.0f, 0.0f, 1.0f }, float2{ offset._x * 0.5f + 0.5f, 0.5f - offset._y * 0.5f } );
        }
        shared_ptr<Mesh> card = Mesh::create( MeshCPUAccess::Keep );
        return card->setGeometry( std::move( listVertex ), vector<uint32>{ 0, 1, 2, 0, 2, 3 } ) ? card : nullptr;
    }

    void MeshImpostor::applyMaterialParameters( MaterialInstance& material, string_view meshPath, const float4& linearTint ) const
    {
        material.setVectorParameter( MaterialStandardPropertyInfo::makeName( MaterialStandardProperty::Tint ), linearTint );
        material.setVectorParameter( hashed_string( "_impostorSphere" ), float4{ _center._x, _center._y, _center._z, _radius } );
        material.setVectorParameter( hashed_string( "_impostorGrid" ),
                                     float4{ static_cast<float32>( _framesPerAxis ), MathUtil::log2( static_cast<float32>( _frameResolution ) ), 0.0f, 0.0f } );
        material.setTextureParameter( MaterialStandardPropertyInfo::makeName( MaterialStandardProperty::AlbedoMap ), makeAlbedoPath( meshPath ) );
        material.setTextureParameter( MaterialStandardPropertyInfo::makeName( MaterialStandardProperty::NormalMap ), makeNormalDepthPath( meshPath ) );
    }

    bool MeshImpostor::selectByScreenSize( bool bShowingImpostor, float32 screenSize, float32 threshold, float32 hysteresis )
    {
        if ( threshold <= 0.0f )
            return false;
        if ( screenSize <= 0.0f )
            return bShowingImpostor;
        return screenSize < ( bShowingImpostor ? threshold * ( 1.0f + hysteresis ) : threshold );
    }
} // namespace sw

SW_ASSET_COMPANION( MeshImpostorAlbedo, &::sw::MeshInternal::makeAtlasCompanion<true> );
SW_ASSET_COMPANION( MeshImpostorNormalDepth, &::sw::MeshInternal::makeAtlasCompanion<false> );
