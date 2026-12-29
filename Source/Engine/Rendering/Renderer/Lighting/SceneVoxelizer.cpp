#include "pch.h"

#include "Engine/Rendering/Renderer/Lighting/SceneVoxelizer.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/Math/BitUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"

#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Graphics/Material/MaterialPacking.h"
#include "Engine/Rendering/Graphics/Material/MaterialRenderProxy.h"
#include "Engine/Rendering/Graphics/Material/MaterialRenderVersion.h"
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
             *          글을 다시 읽지 않고 GPU 에 올리는 패킹 바이트를 읽는다(sRGB 풀기 · 알파 · Range 자르기가 화면과 같다). 읽지 못한 글은 패커가 오류로 남기고 0 이다.
             *          인스턴스가 있으면 렌더러처럼 그 부모의 배치와 인스턴스의 사본을 읽는다. 발광을 덮어쓰지 않은 인스턴스는 부모 바이트와 같은 값이라 사본을 만들지 않는다.
             */
            static float3 computeEmission( const MeshComponent& component, Material* pSceneDefault )
            {
                MaterialInstance* const pInstance    = component.getRawMaterialInstance();
                const bool              bHasParent   = pInstance != nullptr && pInstance->getParent() != nullptr;
                const Material* const   pMaterial    = bHasParent ? pInstance->getParent() : resolveMaterial( component, pSceneDefault );
                const hashed_string     colorName    = kMaterialStandardProperties._emissiveColor.makeName();
                const hashed_string     strengthName = kMaterialStandardProperties._emissiveStrength.makeName();
                if ( pMaterial == nullptr || pMaterial->findProperty( colorName ) == nullptr )
                    return float3{};
                const bool                  bOverridden = bHasParent && ( pInstance->isParameterOverridden( colorName ) || pInstance->isParameterOverridden( strengthName ) );
                const MaterialRenderBinding binding     = bOverridden ? pInstance->updateRenderBinding( MaterialRenderInputs::capture() ) : MaterialRenderBinding{};
                const vector<uint8>&        bytes       = binding._data != nullptr ? binding._data->_bytes : pMaterial->getBuffer();
                float32                     colors[3]{};
                float32                     strength = 1.0f; // 없는 칸이면 1 그대로다
                if ( tryReadPackedFloats( *pMaterial, bytes, colorName, colors, 3u ) == false )
                    return float3{};
                (void)tryReadPackedFloats( *pMaterial, bytes, strengthName, &strength, 1u );
                return float3{ colors[0], colors[1], colors[2] } * strength;
            }

            /** @brief @p material 의 배치로 패킹한 @p bytes 에서 실수 칸 @p name 의 앞 @p count 성분을 읽습니다. 칸이 없거나 성분이 모자라면 @p pOutValues 를 그대로 두고 false 입니다. */
            [[nodiscard]] static bool tryReadPackedFloats( const Material& material, const vector<uint8>& bytes, const hashed_string& name, float32* pOutValues, uint32 count )
            {
                const MaterialProperty* const pProp    = material.findProperty( name );
                const size_t                  byteSize = count * sizeof( float32 );
                if ( pProp == nullptr || MaterialPacking::getFloatComponentCount( pProp->_type ) < count )
                    return false;
                if ( pProp->_offset + byteSize > bytes.size() )
                    return false;
                Memory::copy( pOutValues, bytes.data() + pProp->_offset, byteSize );
                return true;
            }

            /** @brief 레지스트리 칸 하나를 지금 값으로 모읍니다. 격자에 칠할 가리개가 아니면(빈 칸 · 가리개 아님 · 격자 밖 · 그릴 구간 없음) 빈 원천입니다. */
            static SceneVoxelSource makeSource( const MeshComponent* pMesh, Material* pSceneDefault, const AABB& gridBounds )
            {
                SceneVoxelSource source{};
                if ( pMesh == nullptr || isOccluder( *pMesh, pSceneDefault ) == false )
                    return source;
                AABB worldBox{};
                if ( pMesh->tryGetWorldBox( worldBox ) == false || worldBox.intersects( gridBounds ) == false )
                    return source;
                uint32 first = 0;
                uint32 count = 0;
                if ( pMesh->tryGetDrawSection( first, count ) == false )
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
                                       uint32 firstVertex, vector<float4>& inoutRows )
            {
                const SceneVoxelGrid& grid = target._pScene->_grid;
                inoutRows.push_back( SceneVoxelizer::packBits( firstThread, sliceCount, target._wordOffset, target._emissionOffset ) );
                inoutRows.push_back( SceneVoxelizer::packBits( grid._dimX, grid._dimY, grid._dimZ, emissionRank ) );
                inoutRows.push_back( SceneVoxelizer::packBits( range._firstArray[0], range._firstArray[1], range._firstArray[2], firstIndex ) );
                inoutRows.push_back( SceneVoxelizer::packBits( range._lastArray[0], range._lastArray[1], range._lastArray[2], firstVertex ) );
                inoutRows.push_back( float4{ grid._origin._x, grid._origin._y, grid._origin._z, grid._cellSize } );
            }

            /** @brief 월드 행렬 네 행(행 벡터 규약 — 셰이더는 mul( float4( p, 1 ), world ))을 붙입니다. 지우기는 읽지 않으므로 단위 행렬이다. */
            static void appendMatrixRows( const float4x4& world, vector<float4>& inoutRows )
            {
                for ( uint32 rowIndex = 0; rowIndex < 4; ++rowIndex )
                {
                    inoutRows.push_back( world.getRow( rowIndex ) );
                }
            }

            /** @brief 되돌리기 일의 행렬 자리 — 첫 행에 정적 사본의 점유 · 발광 첫 단어, 나머지는 읽지 않는다. */
            static void appendRestoreRows( const SceneVoxelizeTarget& target, vector<float4>& inoutRows )
            {
                inoutRows.push_back( SceneVoxelizer::packBits( target._staticWordOffset, target._staticEmissionOffset, 0u, 0u ) );
                inoutRows.push_back( float4{} );
                inoutRows.push_back( float4{} );
                inoutRows.push_back( float4{} );
            }

            /** @brief 격자 전체 구간 하나로 바꿉니다. */
            static void setFullRange( const SceneVoxelGrid& grid, vector<SceneVoxelGrid::CellRange>& outRanges )
            {
                outRanges.clear();
                outRanges.push_back( grid.getFullRange() );
            }

            /** @brief 메시의 정점 · 인덱스 자리를 얻습니다(처음 본 메시면 끝에 붙인다). */
            static SceneVoxelizePlan::MeshSpan getOrCreateMeshSpan( const SceneVoxelSource& source, unordered_map<const Mesh*, uint32>& inoutSpanMap, SceneVoxelizePlan& inoutPlan )
            {
                const shared_ptr<Mesh>& mesh = source._mesh;
                const auto              it   = inoutSpanMap.find( mesh.get() );
                if ( it != inoutSpanMap.end() )
                    return inoutPlan._meshes[it->second];
                inoutSpanMap[mesh.get()] = static_cast<uint32>( inoutPlan._meshes.size() );
                inoutPlan._meshes.push_back( SceneVoxelizePlan::MeshSpan{ mesh, inoutPlan._vertexCount, inoutPlan._indexCount, source._pDynamicVertices } );
                inoutPlan._vertexCount += mesh->getVertexCount();
                inoutPlan._indexCount += mesh->getIndexCount();
                return inoutPlan._meshes.back();
            }

            /** @brief 구간 @p range 에 닿는 원천 하나를 칠할 일을 덧붙입니다. 칠하지 않는 원천 · 닿지 않는 원천이면 덧붙이지 않습니다. */
            static void appendVoxelizeJob( const SceneVoxelizeTarget& target, const SceneVoxelGrid::CellRange& range, const AABB& rangeBox, const SceneVoxelSource& source,
                                           unordered_map<const Mesh*, uint32>& inoutSpanMap, SceneVoxelizePlan& inoutPlan, vector<float4>& inoutRows, uint32& inoutThreadCount, uint32& inoutJobCount )
            {
                if ( source.hasMesh() == false || source._box.intersects( rangeBox ) == false )
                    return;
                const SceneVoxelizePlan::MeshSpan span          = getOrCreateMeshSpan( source, inoutSpanMap, inoutPlan );
                const uint32                      triangleCount = source._indexCount / 3u;
                const uint32                      sliceCount    = SceneVoxelizer::computeSliceCount( target._pScene->_grid, range, source._box, triangleCount );
                appendJobRows( target, range, inoutThreadCount, sliceCount, target._pScene->findEmissionRank( source._packedEmission ), span._firstIndex + source._firstIndex, span._firstVertex,
                               inoutRows );
                appendMatrixRows( source._world, inoutRows );
                inoutThreadCount += triangleCount * sliceCount;
                ++inoutJobCount;
            }

            /** @brief 원천의 발광입니다(칠하지 않으면 0). */
            static uint32 getEmission( const SceneVoxelSource& source ) { return source.hasMesh() ? source._packedEmission : 0u; }

            /** @brief 움직이는 층의 바뀐 원천이 덮던 · 덮는 구간들을 @p inoutRanges 뒤에 덧붙입니다. 구간의 칸 합이 격자보다 많으면 격자 전체 하나로 바꿉니다. */
            static void appendMovingRanges( const SceneVoxelizeInput& painted, const SceneVoxelizeInput& scene, vector<SceneVoxelGrid::CellRange>& inoutRanges )
            {
                if ( scene._grid.isEmpty() )
                    return;
                const auto appendRange = [&scene, &inoutRanges]( const SceneVoxelSource& source )
                {
                    SceneVoxelGrid::CellRange range{};
                    if ( source.hasMesh() && scene._grid.tryGetCellRange( source._box, range ) )
                        inoutRanges.push_back( range );
                };
                // 두 목록은 칸 번호 오름차순이다 — 나란히 훑어 같은 칸끼리 견준다.
                const vector<SceneVoxelMovingSource>& beforeList  = painted._movingSources;
                const vector<SceneVoxelMovingSource>& afterList   = scene._movingSources;
                size_t                                beforeIndex = 0;
                size_t                                afterIndex  = 0;
                while ( beforeIndex < beforeList.size() || afterIndex < afterList.size() )
                {
                    const uint32 beforeSlot = beforeIndex < beforeList.size() ? beforeList[beforeIndex]._slot : constant::invalid_index::kUint32;
                    const uint32 afterSlot  = afterIndex < afterList.size() ? afterList[afterIndex]._slot : constant::invalid_index::kUint32;
                    const bool   bSameSlot  = beforeSlot == afterSlot;
                    if ( bSameSlot && beforeList[beforeIndex]._source.hasSameVoxelization( afterList[afterIndex]._source ) )
                    {
                        ++beforeIndex;
                        ++afterIndex;
                        continue;
                    }
                    if ( beforeSlot <= afterSlot )
                    {
                        appendRange( beforeList[beforeIndex]._source );
                        ++beforeIndex;
                    }
                    if ( afterSlot <= beforeSlot )
                    {
                        appendRange( afterList[afterIndex]._source );
                        ++afterIndex;
                    }
                }
                uint64 cellCount = 0;
                for ( const SceneVoxelGrid::CellRange& range : inoutRanges )
                {
                    cellCount += range.getCellCount();
                }
                if ( cellCount > scene._grid.getCellCount() )
                    SceneVoxelizerInternal::setFullRange( scene._grid, inoutRanges );
            }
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
        vector<SceneVoxelSource> sources;
        sources.reserve( primitives.getAll().size() );
        for ( const MeshComponent* pMesh : primitives.getAll() )
        {
            sources.push_back( SceneVoxelizerInternal::makeSource( pMesh, pSceneDefault, gridBounds ) );
        }
        scene.setStaticSources( std::move( sources ) );
        scene.rebuildEmissionPalette();
        return scene;
    }

    bool SceneVoxelizer::updateScene( SceneVoxelizeInput& inoutScene, const PrimitiveRegistry& primitives, Material* pSceneDefault, const vector<uint32>& changedSlots )
    {
        if ( inoutScene._grid.isEmpty() )
            return false;
        using Internal                              = SceneVoxelizerInternal;
        const AABB                    gridBounds    = inoutScene._grid.getBounds();
        const vector<MeshComponent*>& primitiveList = primitives.getAll();
        const SceneVoxelSource        emptySource{};
        vector<SceneVoxelSource>      staticList; // 정적 층이 바뀔 때만 베낀다
        bool                          bStaticChanged   = false;
        bool                          bMovingChanged   = false;
        bool                          bEmissionChanged = false;
        for ( const uint32 slot : changedSlots )
        {
            const MeshComponent* const pMesh   = slot < primitiveList.size() ? primitiveList[slot] : nullptr;
            SceneVoxelSource           current = Internal::makeSource( pMesh, pSceneDefault, gridBounds );
            auto                       moving  = VectorUtil::lowerBoundBy<&SceneVoxelMovingSource::_slot>( inoutScene._movingSources, slot );
            if ( moving != inoutScene._movingSources.end() && moving->_slot == slot )
            {
                if ( current.hasSameVoxelization( moving->_source ) == false )
                {
                    bEmissionChanged = bEmissionChanged || Internal::getEmission( current ) != Internal::getEmission( moving->_source );
                    bMovingChanged   = true;
                    moving->_source  = std::move( current );
                }
                // 빈 칸은 움직이는 층에서 나간다 — 다음 물체가 이 칸을 쓰면 정적으로 다시 시작한다. 격자 밖으로 나간 물체는 남는다(드나들 때마다 정적 층을 오가지 않는다).
                if ( pMesh == nullptr )
                    (void)inoutScene._movingSources.erase( moving );
                continue;
            }
            const vector<SceneVoxelSource>& keptList = bStaticChanged ? staticList : inoutScene.getStaticSources();
            const SceneVoxelSource&         kept     = slot < keptList.size() ? keptList[slot] : emptySource;
            if ( current.hasSameVoxelization( kept ) )
                continue;
            bEmissionChanged = bEmissionChanged || Internal::getEmission( current ) != Internal::getEmission( kept );
            // 칠해 둔 것이 바뀌었으면(움직임 · 다시 지은 메시) 이제부터 움직이는 층이다. 드나든 것은 정적 층이다.
            const bool bMovesNow = kept.hasMesh() && current.hasMesh();
            if ( bStaticChanged == false )
                staticList = inoutScene.getStaticSources();
            bStaticChanged = true;
            if ( staticList.size() < primitiveList.size() )
                staticList.resize( primitiveList.size() ); // 메시 칸 영역이 늘었다(늘린 칸은 아직 칠하지 않았다)
            if ( slot >= staticList.size() )
                continue;
            staticList[slot] = bMovesNow ? SceneVoxelSource{} : current;
            if ( bMovesNow == false )
                continue;
            (void)inoutScene._movingSources.insert( moving, SceneVoxelMovingSource{ slot, std::move( current ) } );
            inoutScene._bMovingLayer = SW_TRUE;
        }
        if ( bStaticChanged )
            inoutScene.setStaticSources( std::move( staticList ) );
        if ( bEmissionChanged )
            inoutScene.rebuildEmissionPalette();
        return bStaticChanged || bMovingChanged;
    }

    void SceneVoxelizer::appendMaterialChangeSlots( const PrimitiveRegistry& primitives, Material* pSceneDefault, const vector<const void*>* pChangedOwners, vector<uint32>& inoutSlots )
    {
        // shortcut: 메시 칸을 한 번 훑는다(포인터 비교 몇 번). 머티리얼 값이 프레임마다 바뀌는 큰 장면에서 드러나면 머티리얼 → 칸 역참조를 둔다.
        const hashed_string           colorName     = kMaterialStandardProperties._emissiveColor.makeName();
        const vector<MeshComponent*>& primitiveList = primitives.getAll();
        const uint32                  slotCount     = static_cast<uint32>( primitiveList.size() );
        const auto                    isChanged     = [pChangedOwners]( const void* pOwner )
        { return pOwner != nullptr && std::binary_search( pChangedOwners->begin(), pChangedOwners->end(), pOwner ); };
        for ( uint32 slot = 0; slot < slotCount; ++slot )
        {
            const MeshComponent* const pMesh = primitiveList[slot];
            if ( pMesh == nullptr )
                continue;
            const MaterialInstance* const pInstance = pMesh->getRawMaterialInstance();
            const Material* const         pParent   = pInstance != nullptr ? pInstance->getParent() : nullptr;
            const Material* const         pMaterial = SceneVoxelizerInternal::resolveMaterial( *pMesh, pSceneDefault );
            bool                          bAffected = false;
            if ( pChangedOwners != nullptr )
                bAffected = isChanged( pMaterial ) || isChanged( pInstance ) || isChanged( pParent );
            else
                bAffected = ( pMaterial != nullptr && pMaterial->findProperty( colorName ) != nullptr ) || ( pParent != nullptr && pParent->findProperty( colorName ) != nullptr );
            if ( bAffected )
                inoutSlots.push_back( slot );
        }
    }

    void SceneVoxelizer::collectDirtyRanges( const SceneVoxelizeInput& painted, const SceneVoxelizeInput& scene, vector<SceneVoxelGrid::CellRange>& outRanges )
    {
        outRanges.clear();
        if ( scene._grid.isEmpty() )
            return;
        // 격자 모양이 다르면 칸 번호가, 발광 목록이 다르면 이미 칠한 순위의 뜻이 다르다.
        bool                            bWhole    = painted._grid.hasSameShape( scene._grid ) == false || painted._emissionPalettes != scene._emissionPalettes;
        uint64                          cellCount = 0;
        const SceneVoxelSource          emptySource{};
        const vector<SceneVoxelSource>& beforeList = painted.getStaticSources();
        const vector<SceneVoxelSource>& afterList  = scene.getStaticSources();
        // 정적 층을 나눠 든 장면은 볼 것이 없다(움직이는 것만 바뀐 프레임).
        const size_t slotCount = painted._pStaticSources == scene._pStaticSources ? size_t{ 0 } : MathUtil::max( beforeList.size(), afterList.size() );
        for ( size_t slot = 0; bWhole == false && slot < slotCount; ++slot )
        {
            const SceneVoxelSource& before = slot < beforeList.size() ? beforeList[slot] : emptySource;
            const SceneVoxelSource& after  = slot < afterList.size() ? afterList[slot] : emptySource;
            if ( before.hasSameVoxelization( after ) )
                continue;
            for ( const SceneVoxelSource* pSource : { &before, &after } )
            {
                SceneVoxelGrid::CellRange range{};
                if ( pSource->hasMesh() == false || scene._grid.tryGetCellRange( pSource->_box, range ) == false )
                    continue;
                outRanges.push_back( range );
                cellCount += range.getCellCount();
            }
            bWhole = cellCount > scene._grid.getCellCount();
        }
        if ( bWhole )
            SceneVoxelizerInternal::setFullRange( scene._grid, outRanges );
    }

    uint32 SceneVoxelizer::computeSliceCount( const SceneVoxelGrid& grid, const SceneVoxelGrid::CellRange& range, const AABB& box, uint32 triangleCount )
    {
        SceneVoxelGrid::CellRange boxRange{};
        if ( triangleCount == 0 || grid.tryGetCellRange( box, boxRange ) == false )
            return 1;
        uint32 longest = 1;
        for ( uint32 axis = 0; axis < 3; ++axis )
        {
            const uint32 first = MathUtil::max( boxRange._firstArray[axis], range._firstArray[axis] );
            const uint32 last  = MathUtil::min( boxRange._lastArray[axis], range._lastArray[axis] );
            if ( first <= last )
                longest = MathUtil::max( longest, last - first + 1u );
        }
        return MathUtil::roundToIntClamped<uint32>( MathUtil::ceil( MathUtil::max( static_cast<float32>( longest ) / MathUtil::sqrt( static_cast<float32>( triangleCount ) ), 1.0f ) ) );
    }

    void SceneVoxelizer::planVoxelize( const vector<SceneVoxelizeTarget>& targets, SceneVoxelizePlan& outPlan )
    {
        using Internal = SceneVoxelizerInternal;
        outPlan.clear();
        // 장면이 그대로인 프레임(대부분)은 목록이 비어 있다 — 머리 행을 쓰지 않은 빈 계획이다(`isEmpty` 는 스레드 수만 본다).
        if ( targets.empty() )
            return;
        SceneVoxelizePlan&                  plan    = outPlan;
        unordered_map<const Mesh*, uint32>& spanMap = plan._spanScratchMap;
        vector<SceneVoxelGrid::CellRange>&  ranges  = plan._rangeScratchList;
        const float4x4                      identity{};
        uint32                              clearJobCount   = 0;
        uint32                              paintJobCount   = 0;
        uint32                              restoreJobCount = 0;
        uint32                              movingJobCount  = 0;
        for ( vector<float4>* pRows : { &plan._clearRows, &plan._paintRows, &plan._restoreRows, &plan._movingRows } )
        {
            pRows->push_back( float4{} ); // 머리 행 — 수를 다 센 뒤에 채운다
        }
        for ( const SceneVoxelizeTarget& target : targets )
        {
            const SceneVoxelizeInput& scene   = *target._pScene;
            const bool                bLayers = target._staticWordOffset != kNoStaticCopy;
            SW_ASSERT( bLayers || scene._movingSources.empty() ); // 움직이는 층이 있는 장면은 정적 사본 자리를 받는다(`RealtimeProbeUpdater::planLayout`)
            if ( target._pPainted != nullptr )
                collectDirtyRanges( *target._pPainted, scene, ranges );
            else
                Internal::setFullRange( scene._grid, ranges );
            // 정적 층 — 움직이는 층이 있으면 정적 사본에, 없으면 읽을 자리에 바로 칠한다.
            SceneVoxelizeTarget staticTarget = target;
            if ( bLayers )
            {
                staticTarget._wordOffset     = target._staticWordOffset;
                staticTarget._emissionOffset = target._staticEmissionOffset;
            }
            for ( const SceneVoxelGrid::CellRange& range : ranges )
            {
                Internal::appendJobRows( staticTarget, range, plan._clearThreadCount, 1u, 0u, 0u, 0u, plan._clearRows );
                Internal::appendMatrixRows( identity, plan._clearRows );
                plan._clearThreadCount += range.getCellCount();
                ++clearJobCount;
                // 끈 것은 칸 단위라 바뀐 상자보다 넓다 — 그 칸들의 상자에 닿는 원천을 다시 칠해야 가장자리 칸이 비지 않는다.
                const AABB rangeBox = scene._grid.computeRangeBounds( range );
                for ( const SceneVoxelSource& source : scene.getStaticSources() )
                {
                    Internal::appendVoxelizeJob( staticTarget, range, rangeBox, source, spanMap, plan, plan._paintRows, plan._paintThreadCount, paintJobCount );
                }
            }
            if ( bLayers == false )
                continue;
            // 움직이는 층 — 정적 층이 바뀐 구간과 움직인 것의 낡은 · 새 구간을 정적 사본으로 되돌리고, 거기 닿는 움직이는 메시만 칠한다.
            if ( target._pPainted != nullptr )
                SceneVoxelizerInternal::appendMovingRanges( *target._pPainted, scene, ranges );
            for ( const SceneVoxelGrid::CellRange& range : ranges )
            {
                Internal::appendJobRows( target, range, plan._restoreThreadCount, 1u, 0u, 0u, 0u, plan._restoreRows );
                Internal::appendRestoreRows( target, plan._restoreRows );
                plan._restoreThreadCount += range.getCellCount();
                ++restoreJobCount;
                const AABB rangeBox = scene._grid.computeRangeBounds( range );
                for ( const SceneVoxelMovingSource& moving : scene._movingSources )
                {
                    Internal::appendVoxelizeJob( target, range, rangeBox, moving._source, spanMap, plan, plan._movingRows, plan._movingThreadCount, movingJobCount );
                }
            }
        }
        plan._clearRows[0]   = packBits( clearJobCount, plan._clearThreadCount, kJobModeClear, kThreadsPerRow );
        plan._paintRows[0]   = packBits( paintJobCount, plan._paintThreadCount, kJobModePaint, kThreadsPerRow );
        plan._restoreRows[0] = packBits( restoreJobCount, plan._restoreThreadCount, kJobModeRestore, kThreadsPerRow );
        plan._movingRows[0]  = packBits( movingJobCount, plan._movingThreadCount, kJobModePaint, kThreadsPerRow );
    }
} // namespace sw
