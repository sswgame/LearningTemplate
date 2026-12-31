#include "pch.h"

#include "Dev/Tools/World/WaterSurfaceBuilder.h"

#include "Core/Container/span.h"
#include "Core/Container/unordered_map.h"
#include "Core/Log/Logger.h"
#include "Core/Math/BitUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/Mesh/MeshTangentBuilder.h"
#include "Engine/World/Environment/Terrain/TerrainComponent.h"
#include "Engine/World/Environment/Terrain/TerrainHeightfield.h"
#include "Engine/World/Environment/Water/WaterBodyComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"

#include "Foundation/Reflection/TypeInfo.h"

// 개발 구성에만 있다(배포 구성은 DevTools 를 짓지 않는다). 배포의 물은 쿠킹이 구운 수면만 읽는다.
namespace sw
{
    namespace
    {
        struct WaterSurfaceBuilderInternal
        {
            /** @brief 지형이 없을 때의 깊이(m)입니다. 깊은 물의 색을 냅니다. */
            static constexpr float32 kOpenWaterDepth = 100.0f;
            /** @brief 한 변의 격자 셀 수 상한입니다. 정점 수가 폭주하지 않게 합니다. */
            static constexpr uint32 kMaxCellsPerSide = 512;

            /** @brief 지형 높이 아래로 측정한 물 깊이입니다. 지형이 없거나 덮지 않으면 열린 물 깊이입니다. */
            static float32 computeDepth( const TerrainHeightfield* pTerrain, float32 worldX, float32 worldZ, float32 surfaceY )
            {
                float32 groundY{ 0.0f };
                if ( pTerrain == nullptr || pTerrain->tryGetHeightAt( worldX, worldZ, groundY ) == false )
                    return kOpenWaterDepth;
                return MathUtil::max( surfaceY - groundY, 0.0f );
            }

            static MeshVertex makeVertex( const float3& localPosition, const float2& flow, float32 turbulence, float32 depth )
            {
                MeshVertex vertex{};
                vertex.setPosition( localPosition );
                vertex._arrNormal[1] = 1.0f;
                vertex.setUV( float2{ localPosition._x, localPosition._z } );
                // UV 가 xz 그대로라 평평한 수면(호수)의 탄젠트는 +x, 손잡이 +1 이다(`MeshTangentBuilder::computeTangents` 가 구하는 값). 강은 높이가 변해 다시 구한다.
                vertex.setTangent( float3{ 1.0f, 0.0f, 0.0f } );
                vertex._arrTangent[3] = 1.0f;
                // 색: rg 는 흐름 방향 × 급류 배율(강), b 는 거친 정도(0..1, 띠의 옆 가장자리는 두 배 — 1 을 넘는 몫이 흩어지는 정도), a 는 물 깊이(m)다. water.hlsl 이 읽는다.
                vertex._arrColor[0] = flow._x;
                vertex._arrColor[1] = flow._y;
                vertex._arrColor[2] = turbulence;
                vertex._arrColor[3] = depth;
                return vertex;
            }

            /** @brief 격자 사각형 하나를 위에서 앞면으로 넣습니다(PrimitiveMeshBuilder::createBuiltinPlane 과 같은 감김). */
            static void appendQuad( vector<uint32>& outListIndex, size_t index00, size_t index10, size_t index01, size_t index11 )
            {
                for ( const size_t index : { index00, index01, index11, index00, index11, index10 } )
                {
                    outListIndex.push_back( static_cast<uint32>( index ) );
                }
            }

            /**
             * @brief 격자 번호로 적은 삼각형 @p listGridIndex 를, 모서리가 처음 쓰는 차례로 번호를 다시 매겨 @p outData 에 옮깁니다.
             * @details 삼각형 목록으로 펼쳐 용접(`MeshTangentBuilder::weldTriangleList`)한 결과와 바이트까지 같고 펼치기 · 정렬이 없다(그 정렬이 다시 짓기마다 게임 스레드에서 돌았다).
             */
            static void storeGrid( const vector<MeshVertex>& listGrid, vector<uint32>&& listGridIndex, MeshAssetData& outData )
            {
                vector<uint32> listRemap( listGrid.size(), constant::InvalidIndex::kUint32 );
                outData._listVertex.reserve( listGrid.size() );
                for ( uint32& index : listGridIndex )
                {
                    uint32& remapped = listRemap[index];
                    if ( remapped == constant::InvalidIndex::kUint32 )
                    {
                        remapped = static_cast<uint32>( outData._listVertex.size() );
                        outData._listVertex.push_back( listGrid[index] );
                    }
                    index = remapped;
                }
                outData._listIndex = std::move( listGridIndex );
            }

            /** @brief 경로 위 샘플 하나입니다. 중심(로컬)과 진행 방향(xz)을 담습니다. */
            struct RiverSample
            {
                float3  _center{};
                float2  _tangent{ 1.0f, 0.0f };
                float32 _steepness{ 0.0f }; ///< 앞뒤 샘플 사이의 가파름(0..1)
            };

            /** @brief 경로를 @p spacing 간격으로 다시 뽑습니다. 점이 둘 미만이면 비어 있습니다. */
            static void resampleRiver( const vector<float3>& listPoint, float32 spacing, vector<RiverSample>& outListSample )
            {
                outListSample.clear();
                if ( listPoint.size() < 2 )
                    return;
                for ( size_t segment = 0; segment + 1 < listPoint.size(); ++segment )
                {
                    const float3  start  = listPoint[segment];
                    const float3  end    = listPoint[segment + 1];
                    const float32 length = float2{ end._x - start._x, end._z - start._z }.getLength();
                    if ( ( end - start ).getLength() <= MathUtil::kEpsilon )
                        continue; // 겹친 점은 샘플을 내지 않는다 — 같은 자리 둘은 방향이 한쪽만 남아 띠가 꼬인다. 높이만 다른 점(폭포)은 남긴다
                    const uint32 steps = MathUtil::max( 1u, MathUtil::roundToIntClamped<uint32>( MathUtil::ceil( length / spacing ) ) );
                    for ( uint32 step = 0; step < steps; ++step )
                    {
                        const float32 ratio = static_cast<float32>( step ) / static_cast<float32>( steps );
                        RiverSample   sample;
                        sample._center = start + ( end - start ) * ratio;
                        outListSample.push_back( sample );
                    }
                }
                if ( outListSample.empty() == false )
                {
                    RiverSample sample;
                    sample._center = listPoint.back();
                    outListSample.push_back( sample );
                }
                // 진행 방향은 앞뒤 샘플의 차로 구한다. 꺾이는 곳에서 띠가 갈라지지 않는다.
                for ( size_t index = 0; index < outListSample.size(); ++index )
                {
                    const float3& previous = outListSample[index > 0 ? index - 1 : index]._center;
                    const float3& next     = outListSample[index + 1 < outListSample.size() ? index + 1 : index]._center;
                    const float2  delta{ next._x - previous._x, next._z - previous._z };
                    const float32 length            = delta.getLength();
                    outListSample[index]._steepness = WaterBodyComponent::computeSteepness( next - previous );
                    if ( length > MathUtil::kEpsilon )
                        outListSample[index]._tangent = delta * ( 1.0f / length );
                    else if ( index > 0 )
                        outListSample[index]._tangent = outListSample[index - 1]._tangent; // 끝이 수직 낙차면 앞 방향을 잇는다
                }
            }

            /** @brief 호수 격자입니다(깊이는 @p pTerrain 에서). */
            static void makeLakeGeometry( const WaterBodyComponent& water, const float3& origin, const TerrainHeightfield* pTerrain, MeshAssetData& outData )
            {
                const float2& size     = water.getSize();
                const float32 cellSize = water.getCellSize(); // 하한은 PROPERTY Min 이다 — 로드가 범위 밖 값을 거절한다(`PropertyConstraints::isWithinDeclaredRanges`)
                const uint32  cellsX   = MathUtil::roundToIntClamped<uint32>( MathUtil::ceil( size._x / cellSize ), 1u, kMaxCellsPerSide );
                const uint32  cellsZ   = MathUtil::roundToIntClamped<uint32>( MathUtil::ceil( size._y / cellSize ), 1u, kMaxCellsPerSide );
                const float32 stepX    = size._x / static_cast<float32>( cellsX );
                const float32 stepZ    = size._y / static_cast<float32>( cellsZ );
                // 모서리 정점은 사각형 넷이 쓴다 — 격자를 한 번만 만들어 지형 높이 조회가 정점마다 한 번이게 한다.
                const uint32       rowStride = cellsX + 1;
                vector<MeshVertex> listGrid( static_cast<size_t>( rowStride ) * ( static_cast<size_t>( cellsZ ) + 1 ) );
                // 작업자는 지형과 크기를 읽고 제 정점 칸 하나만 쓴다.
                EngineThreadAccess::parallelFor( span<MeshVertex>( listGrid ), ParallelSchedule::byCost(), [&]( uint32 index, MeshVertex& outVertex )
                {
                    const uint32  gridX = index % rowStride;
                    const uint32  gridZ = index / rowStride;
                    const float3  local{ -0.5f * size._x + static_cast<float32>( gridX ) * stepX, 0.0f, -0.5f * size._y + static_cast<float32>( gridZ ) * stepZ };
                    const float32 depth = computeDepth( pTerrain, origin._x + local._x, origin._z + local._z, origin._y );
                    outVertex           = makeVertex( local, float2{}, 0.0f, depth );
                } );
                vector<uint32> listGridIndex;
                listGridIndex.reserve( static_cast<size_t>( cellsX ) * cellsZ * 6 );
                for ( size_t gridZ = 0; gridZ < cellsZ; ++gridZ )
                {
                    for ( size_t gridX = 0; gridX < cellsX; ++gridX )
                    {
                        const size_t base = gridZ * rowStride + gridX;
                        appendQuad( listGridIndex, base, base + 1, base + rowStride, base + rowStride + 1 );
                    }
                }
                storeGrid( listGrid, std::move( listGridIndex ), outData );
            }

            /**
             * @brief 바다 격자의 삼각형 모서리 하나를 인덱스로 넣습니다. 바다 정점은 위치만 서로 다르므로 (x, z) 비트가 같으면 같은 정점이고, 번호는 처음 쓰는 차례다.
             */
            static void appendOceanCorner( unordered_map<uint64, uint32>& inoutMapVertex, const float2& position, MeshAssetData& outData )
            {
                const uint64 key    = ( static_cast<uint64>( BitUtil::floatToBits( position._x ) ) << 32u ) | BitUtil::floatToBits( position._y );
                const auto   result = inoutMapVertex.try_emplace( key, static_cast<uint32>( outData._listVertex.size() ) );
                if ( result.second )
                    outData._listVertex.push_back( makeVertex( float3::fromHorizontal( position ), float2{}, 0.0f, kOpenWaterDepth ) );
                outData._listIndex.push_back( result.first->second );
            }

            /** @brief 셀 (@p x0, @p z0)-(@p x1, @p z1) 를 가운데 부채꼴로 넣습니다. 더 촘촘한 단과 맞닿는 변(@p arrHasMidPoint, -x · +z · +x · -z 순)은 변의 중점을 넣어 틈(T 접합)을 없앱니다. */
            static void appendStitchedCell( unordered_map<uint64, uint32>& inoutMapVertex, float32 x0, float32 z0, float32 x1, float32 z1, const bool ( &arrHasMidPoint )[4], MeshAssetData& outData )
            {
                const float32 midX = 0.5f * ( x0 + x1 );
                const float32 midZ = 0.5f * ( z0 + z1 );
                // `appendQuad` 와 같은 도는 방향: (x0,z0) → (x0,z1) → (x1,z1) → (x1,z0). 변마다 시작 모서리 뒤에 중점을 끼운다.
                const float2 arrCorner[4] = {
                    float2{x0, z0},
                    float2{x0, z1},
                    float2{x1, z1},
                    float2{x1, z0}
                };
                const float2 arrMidPoint[4] = {
                    float2{  x0, midZ},
                    float2{midX,   z1},
                    float2{  x1, midZ},
                    float2{midX,   z0}
                };
                float2 arrLoop[8]{};
                size_t loopCount = 0;
                for ( size_t edge = 0; edge < 4; ++edge )
                {
                    arrLoop[loopCount++] = arrCorner[edge];
                    if ( arrHasMidPoint[edge] )
                        arrLoop[loopCount++] = arrMidPoint[edge];
                }
                const float2 center{ midX, midZ };
                for ( size_t index = 0; index < loopCount; ++index )
                {
                    appendOceanCorner( inoutMapVertex, center, outData );
                    appendOceanCorner( inoutMapVertex, arrLoop[index], outData );
                    appendOceanCorner( inoutMapVertex, arrLoop[( index + 1 ) % loopCount], outData );
                }
            }

            /**
             * @brief 바다의 LOD 격자입니다(원점 중심, 단마다 셀과 반 변이 두 배). 안쪽 단이 덮는 셀은 비우고, 그 경계의 바깥 셀만 중점을 넣어 잇습니다.
             * @details 지형 깊이를 굽지 않는다 — 시점을 따라 옮겨 다니는 메시라 한 자리의 깊이가 아니다. shortcut: 바다 해안선에는 거품이 없다. 해안 거품이 필요하면 지형 높이 텍스처를 셰이더가 읽는다.
             */
            static void makeOceanGeometry( const WaterBodyComponent& water, MeshAssetData& outData )
            {
                const float32 cellSize   = water.getCellSize();
                const float32 halfExtent = 0.5f * MathUtil::max( water.getSize()._x, water.getSize()._y );
                const uint32  levelCount = WaterBodyComponent::computeOceanLevelCount( halfExtent, cellSize );
                const int32   innerCells = static_cast<int32>( WaterBodyComponent::kOceanInnerHalfCells );
                const int32   holeCells  = innerCells / 2; // 안쪽 단의 반 변을 이 단의 셀 수로
                // 단마다 모서리 (2n + 1)² 과 중심 (2n)² 이 정점 수의 상한이다.
                const size_t                  cornerCount = static_cast<size_t>( 2 * innerCells + 1 );
                const size_t                  vertexLimit = levelCount * ( cornerCount * cornerCount + ( cornerCount - 1 ) * ( cornerCount - 1 ) );
                unordered_map<uint64, uint32> mapVertex;
                mapVertex.reserve( vertexLimit );
                outData._listVertex.reserve( vertexLimit );
                for ( uint32 level = 0; level < levelCount; ++level )
                {
                    const float32 cell   = cellSize * static_cast<float32>( 1u << level );
                    const bool    bHole  = level > 0;
                    const auto    isHole = [bHole]( int32 x, int32 z )
                    { return bHole && -holeCells <= x && x < holeCells && -holeCells <= z && z < holeCells; };
                    for ( int32 z = -innerCells; z < innerCells; ++z )
                    {
                        for ( int32 x = -innerCells; x < innerCells; ++x )
                        {
                            if ( isHole( x, z ) )
                                continue;
                            const bool arrMidPointHole[4] = { isHole( x - 1, z ), isHole( x, z + 1 ), isHole( x + 1, z ), isHole( x, z - 1 ) };
                            appendStitchedCell( mapVertex, static_cast<float32>( x ) * cell, static_cast<float32>( z ) * cell, static_cast<float32>( x + 1 ) * cell,
                                                static_cast<float32>( z + 1 ) * cell, arrMidPointHole, outData );
                        }
                    }
                }
            }

            /** @brief 강 띠입니다. 점이 둘 미만이면 아무것도 넣지 않습니다. */
            static void makeRiverGeometry( const WaterBodyComponent& water, const float3& origin, const TerrainHeightfield* pTerrain, MeshAssetData& outData )
            {
                const float32         cellSize    = water.getCellSize();
                const float32         width       = water.getRiverWidth();
                const vector<float3>& listPoint   = water.getRiverPoints();
                float32               totalLength = 0.0f;
                for ( size_t segment = 0; segment + 1 < listPoint.size(); ++segment )
                {
                    totalLength += float2{ listPoint[segment + 1]._x - listPoint[segment]._x, listPoint[segment + 1]._z - listPoint[segment]._z }.getLength();
                }
                // 길이 방향 샘플 수도 호수 격자처럼 상한을 둔다 — 길이 · 셀 크기는 데이터라 긴 강이 정점 수를 끝없이 키운다. 넘으면 간격을 넓힌다.
                const float32       spacing = MathUtil::max( cellSize, totalLength / static_cast<float32>( WaterSurfaceBuilder::kMaxRiverSampleCount ) );
                vector<RiverSample> listSample;
                resampleRiver( listPoint, spacing, listSample );
                if ( listSample.size() < 2 )
                    return;
                const uint32  acrossCells = MathUtil::roundToIntClamped<uint32>( MathUtil::ceil( width / cellSize ), 1u, kMaxCellsPerSide );
                const float32 halfWidth   = 0.5f * width;
                // 모서리 정점은 사각형 넷이 쓴다 — 격자(샘플 × 폭 방향 칸)를 한 번만 만들어 지형 높이 조회가 정점마다 한 번이게 한다.
                const uint32       rowStride = acrossCells + 1;
                vector<MeshVertex> listGrid( listSample.size() * rowStride );
                // 작업자는 샘플 · 지형 · 물의 저장된 모양(모두 읽기)을 보고 제 정점 칸 하나만 쓴다.
                EngineThreadAccess::parallelFor( span<MeshVertex>( listGrid ), ParallelSchedule::byCost(), [&]( uint32 index, MeshVertex& outVertex )
                {
                    const RiverSample& sample = listSample[index / rowStride];
                    const uint32       across = index % rowStride;
                    const float2       side{ -sample._tangent._y, sample._tangent._x };
                    // 가파른 자리는 무늬가 빨리 흐르고 거품이 선다(질의 `tryGetRiverFlow` 와 같은 식). 낙수 발치의 거품은 질의에서 읽는다.
                    const float32                  rapidSpeed = water.computeRapidSpeed( sample._steepness );
                    const float32                  speedScale = water.getFlowSpeed() > 0.0f ? rapidSpeed / water.getFlowSpeed() : 1.0f;
                    const float32                  rapid      = WaterBodyComponent::computeRapidTurbulence( sample._steepness, rapidSpeed );
                    const float32                  offset     = -halfWidth + width * static_cast<float32>( across ) / static_cast<float32>( acrossCells );
                    const float3                   local{ sample._center._x + side._x * offset, sample._center._y, sample._center._z + side._y * offset };
                    const float32                  depth = computeDepth( pTerrain, origin._x + local._x, origin._z + local._z, origin._y + local._y );
                    WaterBodyComponent::FlowSample flow{};
                    const bool                     bCovered   = water.tryGetRiverFlow( local._x, local._z, flow );
                    const float32                  turbulence = bCovered ? MathUtil::max( rapid, flow._turbulence ) : rapid;
                    // 거친 띠(폭포)의 옆 가장자리는 b 를 두 배로 적는다 — 셰이더가 1 을 넘는 몫만큼 물을 찢어 비치게 한다(언리얼 폭포 메시의 가장자리 마스크 자리).
                    // 폭이 한 칸이면 두 가장자리가 전부라 띠 전체가 비치므로 두지 않는다.
                    const bool    bSideEdge = acrossCells > 1 && ( across == 0 || across == acrossCells );
                    const float32 encoded   = bSideEdge ? turbulence * 2.0f : turbulence;
                    outVertex               = makeVertex( local, water.deflectFlow( float2{ local._x, local._z }, sample._tangent * speedScale ), encoded, depth );
                } );
                vector<uint32> listGridIndex;
                listGridIndex.reserve( ( listSample.size() - 1 ) * acrossCells * 6 );
                for ( size_t sampleIndex = 0; sampleIndex + 1 < listSample.size(); ++sampleIndex )
                {
                    for ( size_t across = 0; across < acrossCells; ++across )
                    {
                        // 진행 방향이 +x 이고 옆(왼쪽)이 +z 일 때 위에서 본 면이 앞면이다. (x, z) 격자와 같은 감김이다.
                        const size_t base = sampleIndex * rowStride + across;
                        appendQuad( listGridIndex, base, base + rowStride, base + 1, base + rowStride + 1 );
                    }
                }
                storeGrid( listGrid, std::move( listGridIndex ), outData );
                // 강은 높이가 변해 탄젠트를 구한다(호수 · 바다는 평평해 정점이 이미 들었다).
                MeshTangentBuilder::computeTangents( outData._listVertex, outData._listIndex );
            }

            /** @brief @p object 의 물을 차례로 부릅니다(차례 번호가 구간 이름에 든다). */
            template <typename Function>
            static void forEachWater( GameObject& object, Function&& function )
            {
                uint32 index = 0;
                object.forEachComponentOfType<WaterBodyComponent>( [&]( WaterBodyComponent* pWater )
                { function( *pWater, index++ ); } );
            }

            /** @brief 쿠킹 변환의 오브젝트 고치기입니다. 물마다 구운 수면 @p outputID 와 구간을 적습니다. 물이 없으면 `Unchanged` 입니다. */
            static ChangeResult bakeObject( GameObject& object, uint64 key, string_view outputID )
            {
                using Internal      = WaterSurfaceBuilderInternal;
                ChangeResult result = ChangeResult::Unchanged;
                Internal::forEachWater( object, [&]( WaterBodyComponent& water, uint32 index )
                {
                    if ( result == ChangeResult::Failed )
                        return;
                    const hashed_string section = WaterSurfaceBuilder::makeBakedSectionName( key, index );
                    if ( PropertySerializer::applyPropertyText( water, hashed_string( "_bakedSurface" ), outputID ) == false || PropertySerializer::applyPropertyText( water, hashed_string( "_bakedSection" ), section.view() ) == false )
                    {
                        SW_LOG_ERROR_ID( "WaterSurfaceBuilder.WaterNotTransformed", "Water surface cook: the baked fields of the water on '%#' could not be written", object.getName().c_str() );
                        result = ChangeResult::Failed;
                        return;
                    }
                    result = ChangeResult::Changed;
                } );
                return result;
            }

            /** @brief 쿠킹 변환의 곁 출력입니다. 대상 오브젝트의 물을 모두 지어 파일 하나에 씁니다. 물이 없으면 건너뛰고, 지을 수 없는 물이 있으면 오류다. */
            static CookOutputResult writeBakedSurface( const vector<SceneCookObject>& listObject, const AbsolutePath& outputPath )
            {
                using Internal = WaterSurfaceBuilderInternal;
                MeshAssetData baked{};
                baked._colorEncoding = MeshVertexColorEncoding::Float32; // 구간마다 `buildSurface` 의 정점이라 색 칸도 같다
                bool bFailed         = false;
                for ( const SceneCookObject& object : listObject )
                {
                    const GameObjectManager* const pManager = object._pObject->getManager();
                    Internal::forEachWater( *object._pObject, [&]( WaterBodyComponent& water, uint32 index )
                    {
                        // 미리보기와 같은 원점 · 지형으로 짓는다 — 구운 수면 = 미리보기 수면.
                        const float3            origin   = water.getWorldPosition();
                        const TerrainComponent* pTerrain = pManager != nullptr ? TerrainComponent::findTerrainAt( *pManager, origin._x, origin._z ) : nullptr;
                        MeshAssetData           surface{};
                        if ( bFailed || WaterSurfaceBuilder::buildSurface( water, origin, pTerrain != nullptr ? &pTerrain->getHeightfield() : nullptr, surface ) == false )
                        {
                            if ( bFailed == false )
                            {
                                SW_LOG_ERROR_ID( "WaterSurfaceBuilder.WaterNotBaked", "Water surface cook: the water on '%#' for '%#' has no surface (a river needs two points) - not baked", object._pObject->getName().c_str(),
                                                 outputPath.str() );
                            }
                            bFailed = true;
                            return;
                        }
                        const uint32 vertexBase = static_cast<uint32>( baked._listVertex.size() );
                        MeshSection  section;
                        section._name       = WaterSurfaceBuilder::makeBakedSectionName( object._key, index );
                        section._firstIndex = static_cast<uint32>( baked._listIndex.size() );
                        section._indexCount = static_cast<uint32>( surface._listIndex.size() );
                        baked._listSection.push_back( section );
                        baked._listVertex.insert( baked._listVertex.end(), surface._listVertex.begin(), surface._listVertex.end() );
                        for ( const uint32 vertexIndex : surface._listIndex )
                        {
                            baked._listIndex.push_back( vertexBase + vertexIndex );
                        }
                    } );
                    if ( bFailed )
                        return CookOutputResult::Failed;
                }
                if ( baked._listSection.empty() )
                    return CookOutputResult::Skipped;
                if ( MeshAssetFormat::saveToFile( outputPath, baked ) == false )
                {
                    SW_LOG_ERROR_ID( "WaterSurfaceBuilder.MeshNotWritten", "Water surface cook failed to write '%#'", outputPath.str() );
                    return CookOutputResult::Failed;
                }
                SW_LOG_INFO_ID( "WaterSurfaceBuilder.Baked", "Cooked water surfaces '%#' (%# sections, %# triangles)", outputPath.str(), static_cast<uint32>( baked._listSection.size() ),
                                static_cast<uint32>( baked._listIndex.size() / 3 ) );
                return CookOutputResult::Written;
            }
        };

        /** @class WaterSurfacePreview @brief 구운 수면이 없는 물을 그 자리에서 짓는 개발 구현입니다(`IWaterSurfacePreview`). 상태가 없다. */
        class WaterSurfacePreview final : public IWaterSurfacePreview
        {
        public:
            bool buildSurface( const WaterBodyComponent& water, const float3& origin, const TerrainHeightfield* pTerrain, MeshAssetData& outData ) const override
            {
                return WaterSurfaceBuilder::buildSurface( water, origin, pTerrain, outData );
            }
        };

        WaterSurfacePreview                      s_waterSurfacePreview;
        const IWaterSurfacePreview::AutoRegister s_waterSurfacePreviewAutoRegister{ &s_waterSurfacePreview };
        const SceneCookProcessorAutoRegister     s_waterSurfaceCookAutoRegister{ WaterSurfaceBuilder::kCookTransform, WaterSurfaceBuilder::kBakedMeshSuffix, "WaterBodyComponent",
                                                                                 &WaterSurfaceBuilderInternal::bakeObject, &WaterSurfaceBuilderInternal::writeBakedSurface };
    } // namespace

    bool WaterSurfaceBuilder::buildSurface( const WaterBodyComponent& water, const float3& origin, const TerrainHeightfield* pTerrain, MeshAssetData& outData )
    {
        using Internal = WaterSurfaceBuilderInternal;
        outData        = MeshAssetData{};
        // 컴퓨트 셰이더가 아니라 CPU 병렬이다: 같은 함수가 화면 없는 쿠킹에서 돌고(구운 수면 = 미리보기 수면), 프레임마다가 아니라 물이 바뀔 때 한 번이다.
        // 파도는 정점 셰이더가 밀고, 수면 높이 질의(부력)는 메시를 읽지 않는다(`WaterWaveMath`).
        if ( water.getShape() == WaterBodyShape::River )
            Internal::makeRiverGeometry( water, origin, pTerrain, outData );
        else if ( water.getShape() == WaterBodyShape::Ocean )
            Internal::makeOceanGeometry( water, outData );
        else
            Internal::makeLakeGeometry( water, origin, pTerrain, outData );
        if ( outData._listIndex.empty() )
            return false;
        outData._colorEncoding = MeshVertexColorEncoding::Float32; // 색 칸이 깊이(m) · 부호 있는 흐름이다(`makeVertex`). 8 비트 색이면 깊이가 1 m 에서 잘린다
        return true;
    }

    hashed_string WaterSurfaceBuilder::makeBakedSectionName( uint64 key, uint32 index )
    {
        StringBuilder<constant::buffer::kMax64> builder;
        builder.appendFormat( "water%#_%#", key, index );
        return hashed_string( builder.view() );
    }
} // namespace sw
