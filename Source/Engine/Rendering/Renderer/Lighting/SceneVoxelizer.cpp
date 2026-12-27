#include "pch.h"

#include "Engine/Rendering/Renderer/Lighting/SceneVoxelizer.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/Math/BitUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"
#include "Core/String/StringUtil.h"

#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Graphics/Material/MaterialStandardProperty.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct SceneVoxelizerInternal
        {
            /** @brief 메시가 그려질 머티리얼입니다 — 렌더러와 같은 한 벌(`Material::resolveDrawMaterial`: 자기 · 인스턴스 부모 · 씬 기본). */
            static const Material* resolveMaterial( const MeshComponent& mesh, Material* pSceneDefault )
            {
                return Material::resolveDrawMaterial( mesh.getMaterial(), mesh.getRawMaterialInstance(), pSceneDefault );
            }

            /** @brief 이 메시 컴포넌트가 복셀에 들어가는지입니다. 불투명(머티리얼이 정하며 렌더러의 그리기 목록과 같은 근거) · 보이는 · 스킨 없는 메시. 그릴 머티리얼이 없으면 렌더러도 그리지 않는다. */
            static bool isOccluder( const MeshComponent& mesh, Material* pSceneDefault )
            {
                const Mesh*     pRawMesh  = mesh.getRawMesh();
                const Material* pMaterial = resolveMaterial( mesh, pSceneDefault );
                return pRawMesh != nullptr && pMaterial != nullptr && mesh.isActiveInHierarchy() && mesh.isVisible() && pMaterial->getBlendMode() == BlendMode::Opaque &&
                       pRawMesh->hasSkin() == false;
            }

            /**
             * @brief 메시 머티리얼의 자체 발광 복사휘도입니다 — 프로퍼티 `_emissiveColor`(rgb) × `_emissiveStrength`(있으면). `_emissiveColor` 가 없으면 발광하지 않는 머티리얼이다(0).
             * @details 머티리얼 셰이더의 발광 훅(`computeMaterialEmissive`)은 GPU 코드라 CPU 가 돌릴 수 없다 — 같은 이름의 프로퍼티를 읽는다(텍스처 발광은 색 값만 본다).
             *          값을 읽지 못하면(글이 수 넷이 아님) 오류를 남기고 0 이다 — 다른 값으로 짐작하지 않는다.
             */
            static float3 computeEmission( const MeshComponent& component, Material* pSceneDefault )
            {
                const Material* pMaterial = resolveMaterial( component, pSceneDefault );
                if ( pMaterial == nullptr )
                    return float3{};
                const MaterialProperty* pColor = pMaterial->findProperty( MaterialStandardPropertyInfo::makeName( MaterialStandardProperty::EmissiveColor ) );
                if ( pColor == nullptr )
                    return float3{};
                float32 arrColor[4]{};
                if ( StringUtil::parseExactFloats( pColor->_value, " ,", arrColor, 4 ) == false )
                {
                    SW_LOG_ERROR_ONCE_ID( "SceneVoxelizer.EmissiveColorUnreadable", "Material property _emissiveColor '%#' is not four numbers - the mesh does not emit into realtime probes", pColor->_value );
                    return float3{};
                }
                float32                 strength  = 1.0f;
                const MaterialProperty* pStrength = pMaterial->findProperty( MaterialStandardPropertyInfo::makeName( MaterialStandardProperty::EmissiveStrength ) );
                if ( pStrength != nullptr && StringUtil::parseFloat( pStrength->_value, strength ) == false )
                {
                    SW_LOG_ERROR_ONCE_ID( "SceneVoxelizer.EmissiveStrengthUnreadable", "Material property _emissiveStrength '%#' is not a number - the mesh does not emit into realtime probes", pStrength->_value );
                    return float3{};
                }
                return float3{ arrColor[0], arrColor[1], arrColor[2] } * strength;
            }

            /** @brief 레지스트리 칸 하나를 지금 값으로 모읍니다. 격자에 칠할 가리개가 아니면(빈 칸 · 가리개 아님 · 격자 밖 · 그릴 구간 없음) 빈 원천입니다. */
            static SceneVoxelSource makeSource( const MeshComponent* pMesh, Material* pSceneDefault, const AABB& gridBounds )
            {
                SceneVoxelSource source{};
                if ( pMesh == nullptr || isOccluder( *pMesh, pSceneDefault ) == false )
                    return source;
                AABB worldBox{};
                if ( pMesh->getWorldBox( worldBox ) == false || worldBox.intersects( gridBounds ) == false )
                    return source;
                uint32 first = 0;
                uint32 count = 0;
                if ( pMesh->findDrawSection( first, count ) == false )
                    return source; // 구간 이름이 메시에 없다 — 그리지 않는 것은 가리지도 않는다
                const uint32 meshIndexCount = pMesh->getRawMesh()->getIndexCount();
                if ( count == 0 )
                    count = meshIndexCount; // 구간 이름이 비면 (0, 0) — 메시 전체
                const bool bOutsideMesh = first > meshIndexCount || count > meshIndexCount - first;
                if ( count < 3 || bOutsideMesh )
                    return source; // LOD 인덱스 흐름의 범위 — 복셀은 LOD 0 만 안다
                source._mesh             = pMesh->getMesh();
                source._contentID        = source._mesh->getContentID();
                source._pDynamicVertices = source._mesh->getDynamicVertices();
                source._world            = pMesh->getWorldMatrix();
                source._box              = worldBox;
                source._firstIndex       = first;
                source._indexCount       = count - count % 3u;
                source._packedEmission   = PackUtil::packRGB9E5( computeEmission( *pMesh, pSceneDefault ) );
                return source;
            }

            /** @brief 지우기 · 칠하기 일 하나의 앞 다섯 행(첫 스레드 · 토막 수 · 자리 · 격자 · 구간)을 붙입니다. 배치는 scene_voxelize.hlsl 머리 주석이다. */
            static void appendJobRows( const SceneVoxelizeTarget& target, const SceneVoxelGrid::CellRange& range, uint32 firstThread, uint32 sliceCount, uint32 emissionRank, uint32 firstIndex,
                                       uint32 firstVertex, vector<float4>& inoutListRow )
            {
                const SceneVoxelGrid& grid = target._pScene->_grid;
                inoutListRow.push_back( SceneVoxelizer::packBits( firstThread, sliceCount, target._wordOffset, target._emissionOffset ) );
                inoutListRow.push_back( SceneVoxelizer::packBits( grid._dimX, grid._dimY, grid._dimZ, emissionRank ) );
                inoutListRow.push_back( SceneVoxelizer::packBits( range._arrFirst[0], range._arrFirst[1], range._arrFirst[2], firstIndex ) );
                inoutListRow.push_back( SceneVoxelizer::packBits( range._arrLast[0], range._arrLast[1], range._arrLast[2], firstVertex ) );
                inoutListRow.push_back( float4{ grid._origin._x, grid._origin._y, grid._origin._z, grid._cellSize } );
            }

            /** @brief 월드 행렬 네 행(행 벡터 규약 — 셰이더는 mul( float4( p, 1 ), world ))을 붙입니다. 지우기는 읽지 않으므로 단위 행렬이다. */
            static void appendMatrixRows( const float4x4& world, vector<float4>& inoutListRow )
            {
                for ( uint32 rowIndex = 0; rowIndex < 4; ++rowIndex )
                {
                    inoutListRow.push_back( world.getRow( rowIndex ) );
                }
            }

            /** @brief 되돌리기 일의 행렬 자리 — 첫 행에 정적 사본의 점유 · 발광 첫 단어, 나머지는 읽지 않는다. */
            static void appendRestoreRows( const SceneVoxelizeTarget& target, vector<float4>& inoutListRow )
            {
                inoutListRow.push_back( SceneVoxelizer::packBits( target._staticWordOffset, target._staticEmissionOffset, 0u, 0u ) );
                inoutListRow.push_back( float4{} );
                inoutListRow.push_back( float4{} );
                inoutListRow.push_back( float4{} );
            }

            /** @brief 격자 전체 구간 하나로 바꿉니다. */
            static void setFullRange( const SceneVoxelGrid& grid, vector<SceneVoxelGrid::CellRange>& outListRange )
            {
                outListRange.clear();
                outListRange.push_back( grid.getFullRange() );
            }

            /** @brief 메시의 정점 · 인덱스 자리를 얻습니다(처음 본 메시면 끝에 붙인다). */
            static SceneVoxelizePlan::MeshSpan getOrCreateMeshSpan( const SceneVoxelSource& source, unordered_map<const Mesh*, uint32>& inoutMapSpan, SceneVoxelizePlan& inoutPlan )
            {
                const shared_ptr<Mesh>& mesh = source._mesh;
                const auto              it   = inoutMapSpan.find( mesh.get() );
                if ( it != inoutMapSpan.end() )
                    return inoutPlan._listMesh[it->second];
                inoutMapSpan[mesh.get()] = static_cast<uint32>( inoutPlan._listMesh.size() );
                inoutPlan._listMesh.push_back( SceneVoxelizePlan::MeshSpan{ mesh, inoutPlan._vertexCount, inoutPlan._indexCount, source._pDynamicVertices } );
                inoutPlan._vertexCount += mesh->getVertexCount();
                inoutPlan._indexCount += mesh->getIndexCount();
                return inoutPlan._listMesh.back();
            }

            /** @brief 구간 @p range 에 닿는 원천 하나를 칠할 일을 덧붙입니다. 칠하지 않는 원천 · 닿지 않는 원천이면 덧붙이지 않습니다. */
            static void appendVoxelizeJob( const SceneVoxelizeTarget& target, const SceneVoxelGrid::CellRange& range, const AABB& rangeBox, const SceneVoxelSource& source,
                                           unordered_map<const Mesh*, uint32>& inoutMapSpan, SceneVoxelizePlan& inoutPlan, vector<float4>& inoutListRow, uint32& inoutThreadCount, uint32& inoutJobCount )
            {
                if ( source.hasMesh() == false || source._box.intersects( rangeBox ) == false )
                    return;
                const SceneVoxelizePlan::MeshSpan span          = getOrCreateMeshSpan( source, inoutMapSpan, inoutPlan );
                const uint32                      triangleCount = source._indexCount / 3u;
                const uint32                      sliceCount    = SceneVoxelizer::computeSliceCount( target._pScene->_grid, range, source._box, triangleCount );
                appendJobRows( target, range, inoutThreadCount, sliceCount, target._pScene->findEmissionRank( source._packedEmission ), span._firstIndex + source._firstIndex, span._firstVertex,
                               inoutListRow );
                appendMatrixRows( source._world, inoutListRow );
                inoutThreadCount += triangleCount * sliceCount;
                ++inoutJobCount;
            }

            /** @brief 원천의 발광입니다(칠하지 않으면 0). */
            static uint32 getEmission( const SceneVoxelSource& source ) { return source.hasMesh() ? source._packedEmission : 0u; }
        };
    } // namespace

    float4 SceneVoxelizer::packBits( uint32 x, uint32 y, uint32 z, uint32 w )
    {
        return float4{ BitUtil::bitsToFloat( x ), BitUtil::bitsToFloat( y ), BitUtil::bitsToFloat( z ), BitUtil::bitsToFloat( w ) };
    }

    SceneVoxelizeInput SceneVoxelizer::makeScene( const PrimitiveRegistry& primitives, Material* pSceneDefault, const AABB& bounds, float32 cellSize )
    {
        SceneVoxelizeInput scene;
        scene._grid = SceneVoxelGrid::make( bounds, cellSize );
        if ( scene._grid.isEmpty() )
            return scene;
        const AABB               gridBounds = scene._grid.getBounds();
        vector<SceneVoxelSource> listSource;
        listSource.reserve( primitives.getAll().size() );
        for ( const MeshComponent* pMesh : primitives.getAll() )
        {
            listSource.push_back( SceneVoxelizerInternal::makeSource( pMesh, pSceneDefault, gridBounds ) );
        }
        scene.setStaticSources( std::move( listSource ) );
        scene.rebuildEmissionPalette();
        return scene;
    }

    bool SceneVoxelizer::updateScene( SceneVoxelizeInput& inoutScene, const PrimitiveRegistry& primitives, Material* pSceneDefault, const vector<uint32>& listChangedSlot )
    {
        if ( inoutScene._grid.isEmpty() )
            return false;
        using Internal                              = SceneVoxelizerInternal;
        const AABB                    gridBounds    = inoutScene._grid.getBounds();
        const vector<MeshComponent*>& listPrimitive = primitives.getAll();
        const SceneVoxelSource        emptySource{};
        vector<SceneVoxelSource>      listStatic; // 정적 층이 바뀔 때만 베낀다
        bool                          bStaticChanged   = false;
        bool                          bMovingChanged   = false;
        bool                          bEmissionChanged = false;
        for ( const uint32 slot : listChangedSlot )
        {
            const MeshComponent* const pMesh   = slot < listPrimitive.size() ? listPrimitive[slot] : nullptr;
            SceneVoxelSource           current = Internal::makeSource( pMesh, pSceneDefault, gridBounds );
            auto                       moving  = VectorUtil::lowerBoundBy<&SceneVoxelMovingSource::_slot>( inoutScene._listMovingSource, slot );
            if ( moving != inoutScene._listMovingSource.end() && moving->_slot == slot )
            {
                if ( current.hasSameVoxelization( moving->_source ) == false )
                {
                    bEmissionChanged = bEmissionChanged || Internal::getEmission( current ) != Internal::getEmission( moving->_source );
                    bMovingChanged   = true;
                    moving->_source  = std::move( current );
                }
                // 빈 칸은 움직이는 층에서 나간다 — 다음 물체가 이 칸을 쓰면 정적으로 다시 시작한다. 격자 밖으로 나간 물체는 남는다(드나들 때마다 정적 층을 오가지 않는다).
                if ( pMesh == nullptr )
                    (void)inoutScene._listMovingSource.erase( moving );
                continue;
            }
            const vector<SceneVoxelSource>& listKept = bStaticChanged ? listStatic : inoutScene.getStaticSources();
            const SceneVoxelSource&         kept     = slot < listKept.size() ? listKept[slot] : emptySource;
            if ( current.hasSameVoxelization( kept ) )
                continue;
            bEmissionChanged = bEmissionChanged || Internal::getEmission( current ) != Internal::getEmission( kept );
            // 칠해 둔 것이 바뀌었으면(움직임 · 다시 지은 메시) 이제부터 움직이는 층이다. 드나든 것은 정적 층이다.
            const bool bMovesNow = kept.hasMesh() && current.hasMesh();
            if ( bStaticChanged == false )
                listStatic = inoutScene.getStaticSources();
            bStaticChanged = true;
            if ( listStatic.size() < listPrimitive.size() )
                listStatic.resize( listPrimitive.size() ); // 메시 칸 영역이 늘었다(늘린 칸은 아직 칠하지 않았다)
            if ( slot >= listStatic.size() )
                continue;
            listStatic[slot] = bMovesNow ? SceneVoxelSource{} : current;
            if ( bMovesNow == false )
                continue;
            (void)inoutScene._listMovingSource.insert( moving, SceneVoxelMovingSource{ slot, std::move( current ) } );
            inoutScene._bMovingLayer = SW_TRUE;
        }
        if ( bStaticChanged )
            inoutScene.setStaticSources( std::move( listStatic ) );
        if ( bEmissionChanged )
            inoutScene.rebuildEmissionPalette();
        return bStaticChanged || bMovingChanged;
    }

    void SceneVoxelizer::collectDirtyRanges( const SceneVoxelizeInput& painted, const SceneVoxelizeInput& scene, vector<SceneVoxelGrid::CellRange>& outListRange )
    {
        outListRange.clear();
        if ( scene._grid.isEmpty() )
            return;
        // 격자 모양이 다르면 칸 번호가, 발광 목록이 다르면 이미 칠한 순위의 뜻이 다르다.
        bool                            bWhole    = painted._grid.hasSameShape( scene._grid ) == false || painted._listEmissionPalette != scene._listEmissionPalette;
        uint64                          cellCount = 0;
        const SceneVoxelSource          emptySource{};
        const vector<SceneVoxelSource>& listBefore = painted.getStaticSources();
        const vector<SceneVoxelSource>& listAfter  = scene.getStaticSources();
        // 정적 층을 나눠 든 장면은 볼 것이 없다(움직이는 것만 바뀐 프레임).
        const size_t slotCount = painted._pListStaticSource == scene._pListStaticSource ? size_t{ 0 } : MathUtil::max( listBefore.size(), listAfter.size() );
        for ( size_t slot = 0; bWhole == false && slot < slotCount; ++slot )
        {
            const SceneVoxelSource& before = slot < listBefore.size() ? listBefore[slot] : emptySource;
            const SceneVoxelSource& after  = slot < listAfter.size() ? listAfter[slot] : emptySource;
            if ( before.hasSameVoxelization( after ) )
                continue;
            for ( const SceneVoxelSource* pSource : { &before, &after } )
            {
                SceneVoxelGrid::CellRange range{};
                if ( pSource->hasMesh() == false || scene._grid.findCellRange( pSource->_box, range ) == false )
                    continue;
                outListRange.push_back( range );
                cellCount += range.getCellCount();
            }
            bWhole = cellCount > scene._grid.getCellCount();
        }
        if ( bWhole )
            SceneVoxelizerInternal::setFullRange( scene._grid, outListRange );
    }

    void SceneVoxelizer::appendMovingRanges( const SceneVoxelizeInput& painted, const SceneVoxelizeInput& scene, vector<SceneVoxelGrid::CellRange>& inoutListRange )
    {
        if ( scene._grid.isEmpty() )
            return;
        const auto appendRange = [&scene, &inoutListRange]( const SceneVoxelSource& source )
        {
            SceneVoxelGrid::CellRange range{};
            if ( source.hasMesh() && scene._grid.findCellRange( source._box, range ) )
                inoutListRange.push_back( range );
        };
        // 두 목록은 칸 번호 오름차순이다 — 나란히 훑어 같은 칸끼리 견준다.
        const vector<SceneVoxelMovingSource>& listBefore  = painted._listMovingSource;
        const vector<SceneVoxelMovingSource>& listAfter   = scene._listMovingSource;
        size_t                                beforeIndex = 0;
        size_t                                afterIndex  = 0;
        while ( beforeIndex < listBefore.size() || afterIndex < listAfter.size() )
        {
            const uint32 beforeSlot = beforeIndex < listBefore.size() ? listBefore[beforeIndex]._slot : constant::invalid_index::kUint32;
            const uint32 afterSlot  = afterIndex < listAfter.size() ? listAfter[afterIndex]._slot : constant::invalid_index::kUint32;
            const bool   bSameSlot  = beforeSlot == afterSlot;
            if ( bSameSlot && listBefore[beforeIndex]._source.hasSameVoxelization( listAfter[afterIndex]._source ) )
            {
                ++beforeIndex;
                ++afterIndex;
                continue;
            }
            if ( beforeSlot <= afterSlot )
            {
                appendRange( listBefore[beforeIndex]._source );
                ++beforeIndex;
            }
            if ( afterSlot <= beforeSlot )
            {
                appendRange( listAfter[afterIndex]._source );
                ++afterIndex;
            }
        }
        uint64 cellCount = 0;
        for ( const SceneVoxelGrid::CellRange& range : inoutListRange )
        {
            cellCount += range.getCellCount();
        }
        if ( cellCount > scene._grid.getCellCount() )
            SceneVoxelizerInternal::setFullRange( scene._grid, inoutListRange );
    }

    uint32 SceneVoxelizer::computeSliceCount( const SceneVoxelGrid& grid, const SceneVoxelGrid::CellRange& range, const AABB& box, uint32 triangleCount )
    {
        SceneVoxelGrid::CellRange boxRange{};
        if ( triangleCount == 0 || grid.findCellRange( box, boxRange ) == false )
            return 1;
        uint32 longest = 1;
        for ( uint32 axis = 0; axis < 3; ++axis )
        {
            const uint32 first = MathUtil::max( boxRange._arrFirst[axis], range._arrFirst[axis] );
            const uint32 last  = MathUtil::min( boxRange._arrLast[axis], range._arrLast[axis] );
            if ( first <= last )
                longest = MathUtil::max( longest, last - first + 1u );
        }
        return MathUtil::roundToIntClamped<uint32>( MathUtil::ceil( MathUtil::max( static_cast<float32>( longest ) / MathUtil::sqrt( static_cast<float32>( triangleCount ) ), 1.0f ) ) );
    }

    void SceneVoxelizer::planVoxelize( const vector<SceneVoxelizeTarget>& listTarget, SceneVoxelizePlan& outPlan )
    {
        using Internal = SceneVoxelizerInternal;
        outPlan.clear();
        // 장면이 그대로인 프레임(대부분)은 목록이 비어 있다 — 머리 행을 쓰지 않은 빈 계획이다(`isEmpty` 는 스레드 수만 본다).
        if ( listTarget.empty() )
            return;
        SceneVoxelizePlan&                  plan      = outPlan;
        unordered_map<const Mesh*, uint32>& mapSpan   = plan._mapSpanScratch;
        vector<SceneVoxelGrid::CellRange>&  listRange = plan._listRangeScratch;
        const float4x4                      identity{};
        uint32                              clearJobCount   = 0;
        uint32                              paintJobCount   = 0;
        uint32                              restoreJobCount = 0;
        uint32                              movingJobCount  = 0;
        for ( vector<float4>* pListRow : { &plan._listClearRow, &plan._listPaintRow, &plan._listRestoreRow, &plan._listMovingRow } )
        {
            pListRow->push_back( float4{} ); // 머리 행 — 수를 다 센 뒤에 채운다
        }
        for ( const SceneVoxelizeTarget& target : listTarget )
        {
            const SceneVoxelizeInput& scene   = *target._pScene;
            const bool                bLayers = target._staticWordOffset != kNoStaticCopy;
            SW_ASSERT( bLayers || scene._listMovingSource.empty() ); // 움직이는 층이 있는 장면은 정적 사본 자리를 받는다(`RealtimeProbeUpdater::planLayout`)
            if ( target._pPainted != nullptr )
                collectDirtyRanges( *target._pPainted, scene, listRange );
            else
                Internal::setFullRange( scene._grid, listRange );
            // 정적 층 — 움직이는 층이 있으면 정적 사본에, 없으면 읽을 자리에 바로 칠한다.
            SceneVoxelizeTarget staticTarget = target;
            if ( bLayers )
            {
                staticTarget._wordOffset     = target._staticWordOffset;
                staticTarget._emissionOffset = target._staticEmissionOffset;
            }
            for ( const SceneVoxelGrid::CellRange& range : listRange )
            {
                Internal::appendJobRows( staticTarget, range, plan._clearThreadCount, 1u, 0u, 0u, 0u, plan._listClearRow );
                Internal::appendMatrixRows( identity, plan._listClearRow );
                plan._clearThreadCount += range.getCellCount();
                ++clearJobCount;
                // 끈 것은 칸 단위라 바뀐 상자보다 넓다 — 그 칸들의 상자에 닿는 원천을 다시 칠해야 가장자리 칸이 비지 않는다.
                const AABB rangeBox = scene._grid.computeRangeBounds( range );
                for ( const SceneVoxelSource& source : scene.getStaticSources() )
                {
                    Internal::appendVoxelizeJob( staticTarget, range, rangeBox, source, mapSpan, plan, plan._listPaintRow, plan._paintThreadCount, paintJobCount );
                }
            }
            if ( bLayers == false )
                continue;
            // 움직이는 층 — 정적 층이 바뀐 구간과 움직인 것의 낡은 · 새 구간을 정적 사본으로 되돌리고, 거기 닿는 움직이는 메시만 칠한다.
            if ( target._pPainted != nullptr )
                appendMovingRanges( *target._pPainted, scene, listRange );
            for ( const SceneVoxelGrid::CellRange& range : listRange )
            {
                Internal::appendJobRows( target, range, plan._restoreThreadCount, 1u, 0u, 0u, 0u, plan._listRestoreRow );
                Internal::appendRestoreRows( target, plan._listRestoreRow );
                plan._restoreThreadCount += range.getCellCount();
                ++restoreJobCount;
                const AABB rangeBox = scene._grid.computeRangeBounds( range );
                for ( const SceneVoxelMovingSource& moving : scene._listMovingSource )
                {
                    Internal::appendVoxelizeJob( target, range, rangeBox, moving._source, mapSpan, plan, plan._listMovingRow, plan._movingThreadCount, movingJobCount );
                }
            }
        }
        plan._listClearRow[0]   = packBits( clearJobCount, plan._clearThreadCount, kJobModeClear, kThreadsPerRow );
        plan._listPaintRow[0]   = packBits( paintJobCount, plan._paintThreadCount, kJobModePaint, kThreadsPerRow );
        plan._listRestoreRow[0] = packBits( restoreJobCount, plan._restoreThreadCount, kJobModeRestore, kThreadsPerRow );
        plan._listMovingRow[0]  = packBits( movingJobCount, plan._movingThreadCount, kJobModePaint, kThreadsPerRow );
    }
} // namespace sw
