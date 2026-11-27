#include "pch.h"

#include "Engine/Environment/Terrain/TerrainComponent.h"

#include "Core/Log/LogOnce.h"
#include "Core/Math/AABB.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/NormalizedInt.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Config/EngineConfig.h"
#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/Environment/Terrain/HeightfieldAsset.h"
#include "Engine/Environment/Terrain/LayerWeightsAsset.h"
#include "Engine/Foundation/EngineParallel.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Graphics/Material/Material.h"
#include "Engine/Graphics/Mesh/Mesh.h"
#include "Engine/Graphics/Texture/Texture2D.h"
#include "Engine/Graphics/Texture/TextureCache.h"
#include "Engine/Navigation/Scene/SceneNavigation.h"
#include "Engine/Object/Component/ComponentStateCodec.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/Profiling/FrameProfiler.h"
#include "Engine/Serialization/Format/FormatDesc.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Visual/MeshInstanceBatch.h"

namespace sw
{
    namespace
    {
        struct TerrainComponentInternal
        {
            /** @brief 청크 메시 정점 만들기를 워커로 나누는 최소 청크 수입니다. 청크 하나가 디스패치 비용(수십 us)보다 훨씬 크다. */
            static constexpr uint32 kParallelChunkMeshCount = 2;
            /** @brief `findEditedArea` 가 바뀐 청크 둘레로 더 넓히는 칸 수입니다. 높이 질의는 셀의 두 샘플을, 노멀은 그 이웃 샘플을 읽는다. */
            static constexpr uint32     kEditedAreaMarginCells = 2;
            static constexpr FormatDesc kStateFormat{ "TERS" };

            static const hashed_string& getLayerColorName( uint32 layerIndex )
            {
                static const hashed_string s_arrName[TerrainComponent::kMaxLayerCount] = { hashed_string( "_layer0Color" ), hashed_string( "_layer1Color" ), hashed_string( "_layer2Color" ),
                                                                                           hashed_string( "_layer3Color" ), hashed_string( "_layer4Color" ), hashed_string( "_layer5Color" ),
                                                                                           hashed_string( "_layer6Color" ), hashed_string( "_layer7Color" ) };
                return s_arrName[layerIndex];
            }
            /** @brief 레이어 @p layerIndex 의 규칙 띠 칸(terrain.hlsl `_layerNRule` — 경사 아래 · 위, 높이 아래 · 위)입니다. */
            static const hashed_string& getLayerRuleName( uint32 layerIndex )
            {
                static const hashed_string s_arrName[TerrainComponent::kMaxLayerCount] = { hashed_string( "_layer0Rule" ), hashed_string( "_layer1Rule" ), hashed_string( "_layer2Rule" ),
                                                                                           hashed_string( "_layer3Rule" ), hashed_string( "_layer4Rule" ), hashed_string( "_layer5Rule" ),
                                                                                           hashed_string( "_layer6Rule" ), hashed_string( "_layer7Rule" ) };
                return s_arrName[layerIndex];
            }
            /** @brief 레이어 @p layerIndex 의 규칙 페이드 · 세기 · 반짝이 칸(terrain.hlsl `_layerNParams`)입니다. */
            static const hashed_string& getLayerParamsName( uint32 layerIndex )
            {
                static const hashed_string s_arrName[TerrainComponent::kMaxLayerCount] = { hashed_string( "_layer0Params" ), hashed_string( "_layer1Params" ), hashed_string( "_layer2Params" ),
                                                                                           hashed_string( "_layer3Params" ), hashed_string( "_layer4Params" ), hashed_string( "_layer5Params" ),
                                                                                           hashed_string( "_layer6Params" ), hashed_string( "_layer7Params" ) };
                return s_arrName[layerIndex];
            }

            /**
             * @brief 샘플 사각형 @p rect 의 샘플을 하나라도 쓰는 청크의 사각형(청크 좌표)입니다.
             * @details 청크 c 는 샘플 c × 칸 .. (c + 1) × 칸 을 쓴다. 그래서 경계 샘플은 양쪽 청크에 든다.
             */
            static TerrainSampleRect findChunksOfSamples( const TerrainChunkLayout& layout, const TerrainSampleRect& rect )
            {
                const uint32      cells = layout._chunkCells;
                TerrainSampleRect chunkRect{};
                chunkRect.include( rect._minX > 0 ? ( rect._minX - 1 ) / cells : 0u, rect._minZ > 0 ? ( rect._minZ - 1 ) / cells : 0u );
                chunkRect.include( MathUtil::min( rect._maxX / cells, layout._chunkCountX - 1 ), MathUtil::min( rect._maxZ / cells, layout._chunkCountZ - 1 ) );
                return chunkRect;
            }

            /** @brief 카메라에서 청크 사각형(xz)까지의 거리와 청크 높이 중간까지의 거리입니다. */
            static float32 computeChunkDistance( const TerrainHeightfield& heightfield, const TerrainChunkLayout& layout, uint32 chunkX, uint32 chunkZ, const float3& viewPosition )
            {
                const float3  origin   = heightfield.getOrigin();
                const float2  cellSize = heightfield.getCellSize();
                const float32 minX     = origin._x + static_cast<float32>( chunkX * layout._chunkCells ) * cellSize._x;
                const float32 minZ     = origin._z + static_cast<float32>( chunkZ * layout._chunkCells ) * cellSize._y;
                const float32 maxX     = minX + static_cast<float32>( layout._chunkCells ) * cellSize._x;
                const float32 maxZ     = minZ + static_cast<float32>( layout._chunkCells ) * cellSize._y;
                const float32 deltaX   = MathUtil::max( MathUtil::max( minX - viewPosition._x, viewPosition._x - maxX ), 0.0f );
                const float32 deltaZ   = MathUtil::max( MathUtil::max( minZ - viewPosition._z, viewPosition._z - maxZ ), 0.0f );
                const int32   centerX  = static_cast<int32>( chunkX * layout._chunkCells + layout._chunkCells / 2 );
                const int32   centerZ  = static_cast<int32>( chunkZ * layout._chunkCells + layout._chunkCells / 2 );
                const float32 deltaY   = viewPosition._y - heightfield.getSampleHeight( centerX, centerZ );
                return MathUtil::sqrt( deltaX * deltaX + deltaY * deltaY + deltaZ * deltaZ );
            }

            /** @brief 청크 메시 열쇠입니다. LOD 와 변마다의 유효 이웃 LOD(`max( 이웃, 자기 )`, 고운 이웃 쪽 변은 이웃이 접는다)를 4 비트씩 묶는다(`_maxLOD` 는 log2( 청크 칸 ) 이라 15 이하). */
            static uint32 makeChunkMeshKey( uint32 lod, const uint32 ( &arrNeighborLOD )[4] )
            {
                uint32 key = lod;
                for ( uint32 side = 0; side < 4; ++side )
                    key |= MathUtil::max( arrNeighborLOD[side], lod ) << ( 4u * ( side + 1u ) );
                return key;
            }

            /** @brief 다시 만들 청크 하나의 LOD 와 이웃 LOD 입니다(워커에 넘기는 값). */
            struct ChunkMeshRequest
            {
                uint32 _chunkIndex{ 0 };
                uint32 _lod{ 0 };
                uint32 _arrNeighborLOD[static_cast<uint32>( TerrainChunkSide::Count )]{};
            };

            /**
             * @brief 청크 메시 정점 만들기 한 덩어리입니다. 워커는 높이장을 읽기만 하고 자기 구간의 정점 배열만 씁니다.
             * @details 탄젠트도 여기서 구한다(`Mesh::computeTangents` — 정점만 읽고 쓴다). 예전에는 게임 스레드의 `Mesh::setVertices` 가 청크마다 구해, 지형 전체(청크 64,
             *          정점 39 만)를 세우는 데 Debug 에서 3.5 초(부하가 걸리면 7 초)가 들었다 — 씬 열기 · 플레이 · 멈춤 · 백엔드 교체마다 세운다.
             */
            /** @brief 청크 하나의 메시 결과 칸입니다(`ChunkVertexJob` 이 청크마다 하나 쓴다). */
            struct ChunkMeshBuild
            {
                vector<MeshVertex> _listVertex; ///< 합친 정점(삼각형 목록으로 만든 뒤 합친다)
                vector<uint32>     _listIndex;  ///< 합친 정점 안의 인덱스
            };

            struct ChunkVertexJob
            {
                const TerrainHeightfield* _pHeightfield{ nullptr };
                const TerrainChunkLayout* _pLayout{ nullptr };
                const ChunkMeshRequest*   _pRequest{ nullptr };
                float32                   _geomorphLODDistance{ 0.0f }; ///< 0 보다 크면 정점에 지오모프 값을 쓴다(`TerrainMeshBuilder::applyGeomorph`)

                /** @brief 요청 @p index 의 청크 메시를 지어 제 칸 @p outBuild 에 씁니다(`runParallelInto` 본문 — 높이장 · 배치는 읽기만 한다). */
                void operator()( uint32 index, ChunkMeshBuild& outBuild ) const
                {
                    const ChunkMeshRequest& request = _pRequest[index];
                    const uint32            chunkX  = request._chunkIndex % _pLayout->_chunkCountX;
                    const uint32            chunkZ  = request._chunkIndex / _pLayout->_chunkCountX;
                    vector<MeshVertex>      listTriangleVertex;
                    TerrainMeshBuilder::makeChunkVertices( *_pHeightfield, *_pLayout, chunkX, chunkZ, request._lod, request._arrNeighborLOD, listTriangleVertex );
                    // 지오모프 정점은 색 · 탄젠트 칸에 섞기 값을 담는다 - 탄젠트를 구하면 지운다.
                    if ( _geomorphLODDistance > 0.0f )
                        TerrainMeshBuilder::applyGeomorph( *_pHeightfield, *_pLayout, chunkX, chunkZ, request._lod, _geomorphLODDistance, listTriangleVertex );
                    else
                        Mesh::computeTangents( listTriangleVertex );
                    // 격자 정점은 이웃 삼각형 여섯이 나눠 쓴다 — 비트까지 같은 정점을 합친다(지오모프 값도 정점 칸이라 같이 본다). 정점 셰이더 · 업로드가 약 1/6 이다.
                    Mesh::weldTriangleList( listTriangleVertex, outBuild._listVertex, outBuild._listIndex );
                }
            };
        };
    } // namespace
} // namespace sw

namespace sw
{
    TerrainComponent::TerrainComponent()
        : _heightfieldPath{}
        , _materialPath{}
        , _layerWeightsPath{}
        , _detailTexturePath{}
        , _listLayer{}
        , _size{ 256.0f, 256.0f }
        , _heightMin{ 0.0f }
        , _heightMax{ 32.0f }
        , _detailTiling{ 0.25f }
        , _heightBlendDepth{ 0.0f }
        , _puddleScale{ 6.0f }
        , _sparkleDensity{ 40.0f }
        , _snowSparkle{ 0.04f }
        , _chunkCells{ 32 }
        , _lodDistance{ 40.0f }
        , _bGeomorph{ SW_FALSE }
        , _heightfield{}
        , _listBaseHeight{}
        , _listHeightLayer{}
        , _listComposedHeight{}
        , _layout{}
        , _listChunk{}
        , _listWantedLOD{}
        , _listChunkGeneration{}
        , _listChunkSplatRevision{}
        , _listStaleChunk{}
        , _material{}
        , _pPrimitiveRegistry{ nullptr }
        , _heightfieldGeneration{ 0 }
        , _splatRevision{ 0 }
        , _bOriginDirty{ false }
        , _bHeightsWritten{ false }
        , _bHolesWritten{ false }
        , _bResolutionReplaced{ false }
        , _loadedHeightfieldPath{}
    {
        setCanEverTick( true );
    }

    TerrainComponent::~TerrainComponent()
    {
        releaseChunks();
        releaseCPUSplat();
    }

    void TerrainComponent::onRegister( GameObjectManager& manager )
    {
        SceneComponent::onRegister( manager );
        _pPrimitiveRegistry = &manager.getPrimitiveRegistry();
        if ( _heightfieldPath.empty() == false && isPostLoadPending() == false ) // 로드한 지형은 `onPostLoad` 가 한 번 짓는다
            (void)reloadTerrain();                                               // 실패는 안에서 알린다. 그리지 않을 뿐이다.
    }

    void TerrainComponent::onUnregister( GameObjectManager& manager )
    {
        releaseChunks();
        _material.release();
        releaseCPUSplat();
        _pPrimitiveRegistry = nullptr;
        SceneComponent::onUnregister( manager );
    }

    void TerrainComponent::onPostLoad()
    {
        SceneComponent::onPostLoad();
        (void)reloadTerrain(); // 경로가 없으면 지형 없이 남고, 읽기 실패는 HeightfieldAsset 가 오류로 남긴다
    }

    void TerrainComponent::onPropertyChanged( hashed_string propertyName )
    {
        SceneComponent::onPropertyChanged( propertyName );
        // 켜고 끄기는 기하를 바꾸지 않는다. 청크를 다시 만들지 않고 빌더가 다시 확인하게만 한다.
        if ( propertyName == getActivePropertyName() )
        {
            markChunksDirty();
            return;
        }
        // 트랜스폼(위치)이 바뀐 것도 여기로 온다. 지형 원점이 따라 움직인다. 같은 에셋이면 저장하지 않은 편집은 넘긴다.
        (void)reloadTerrainKeepingEdits();
    }

    void TerrainComponent::onOwnerActiveInHierarchyChanged()
    {
        SceneComponent::onOwnerActiveInHierarchyChanged();
        markChunksDirty();
    }

    void TerrainComponent::markChunksDirty()
    {
        for ( Chunk& chunk : _listChunk )
        {
            if ( chunk._batch != nullptr )
                chunk._batch->markAllEntriesDirty();
        }
    }

    void TerrainComponent::onWorldTransformUpdated()
    {
        SceneComponent::onWorldTransformUpdated();
        // 원점이 실제로 옮겨 갔을 때만 다시 읽는다 — 로드 직후 첫 월드 갱신은 같은 자리를 알려 지형 전체를 한 번 더 읽었다(waterplay Debug 600 ms).
        if ( _heightfield.isValid() && getWorldPosition() != _heightfield.getOrigin() )
            _bOriginDirty.store( true, std::memory_order_relaxed );
    }

    void TerrainComponent::onWorldOriginShifted( const float3& delta )
    {
        (void)delta;
        if ( _heightfield.isValid() == false )
            return;
        _bOriginDirty.store( false, std::memory_order_relaxed ); // 다시 읽지 않는다 — 모양은 그대로고 자리만 옮는다
        _heightfield.setOrigin( getWorldPosition() );            // 루트는 이미 옮겨졌다
        for ( uint32 chunkIndex = 0; chunkIndex < _listChunk.size(); ++chunkIndex )
        {
            const float3 translation = _layout.computeChunkTranslation( _heightfield, chunkIndex % _layout._chunkCountX, chunkIndex / _layout._chunkCountX );
            if ( _listChunk[chunkIndex]._batch != nullptr )
                _listChunk[chunkIndex]._batch->setWorld( 0, float4x4::makeTranslation( translation ) );
        }
    }

    void TerrainComponent::onTick( TickContext& context )
    {
        SceneComponent::onTick( context );
        if ( _bOriginDirty.exchange( false, std::memory_order_relaxed ) )
        {
            // 다시 읽기는 배치를 레지스트리에서 빼고 넣는 구조 변경이다. 틱 뒤로 미루고, 그 사이 사라졌을 수 있으니 핸들로 다시 찾는다.
            context.deferPostTickOnComponent( *this, []( TerrainComponent& terrain )
            {
                (void)terrain.reloadTerrainKeepingEdits(); // 경로가 없으면 지형 없이 남고, 읽기 실패는 HeightfieldAsset 가 오류로 남긴다
            } );
            return;
        }
        rebuildStaleChunkMeshes();
        float3     viewPosition{};
        const bool bHasChunks = _listChunk.empty() == false;
        if ( bHasChunks && EnvironmentUtil::findViewPosition( context.getManager(), viewPosition ) )
            (void)updateLODs( viewPosition );
    }

    void TerrainComponent::rebuildStaleChunkMeshes()
    {
        if ( _listStaleChunk.empty() )
            return;
        const GameObject* const        pOwner   = getOwner();
        const GameObjectManager* const pManager = pOwner != nullptr ? pOwner->getManager() : nullptr;
        const EngineConfig* const      pConfig  = pManager != nullptr ? findSubsystemFrom<EngineConfig>( pManager->getSceneEngineSubsystems()._pEngineSubsystems ) : nullptr;
        if ( pConfig == nullptr )
        {
            SW_LOG_ERROR_ONCE_ID( "Terrain.NoRebuildBudget", "Terrain: the scene has no EngineConfig (_terrain._maxChunkMeshRebuildsPerFrame) - the written chunks keep their old mesh" );
            return;
        }
        (void)rebuildStaleChunkMeshes( pConfig->_terrain._maxChunkMeshRebuildsPerFrame );
    }

    uint32 TerrainComponent::rebuildStaleChunkMeshes( uint32 maxCount )
    {
        vector<uint32> listRebuild;
        size_t         index{ 0 };
        for ( ; index < _listStaleChunk.size() && listRebuild.size() < maxCount; ++index )
        {
            const uint32 chunkIndex = _listStaleChunk[index];
            // LOD 교체가 먼저 다시 만들었으면 이미 최신이다.
            if ( chunkIndex >= _listChunk.size() || _listChunk[chunkIndex]._bMeshStale == false )
                continue;
            listRebuild.push_back( chunkIndex );
        }
        _listStaleChunk.erase( _listStaleChunk.begin(), _listStaleChunk.begin() + static_cast<ptrdiff_t>( index ) );
        rebuildChunkMeshes( listRebuild );
        return static_cast<uint32>( listRebuild.size() );
    }

    void TerrainComponent::setHeightRange( float32 heightMin, float32 heightMax )
    {
        _heightMin = heightMin;
        _heightMax = heightMax;
    }

    bool TerrainComponent::computeStreamingBounds( AABB& outBox ) const
    {
        const float3 origin = getWorldPosition();
        outBox              = AABB{
            origin + float3{    0.0f, _heightMin,     0.0f},
            origin + float3{_size._x, _heightMax, _size._y}
        };
        return true;
    }

    bool TerrainComponent::reloadTerrainKeepingEdits()
    {
        // 같은 에셋을 다시 읽으면 저장하지 않은 편집을 넘긴다(헤더 설명). 다시 읽은 크기가 맞지 않으면 restoreState 가 알리고 디스크 값으로 둔다.
        vector<uint8> listCarriedEdit;
        const bool    bCarryEdits = hasWrittenEdits() && _heightfieldPath == _loadedHeightfieldPath;
        if ( bCarryEdits )
        {
            Archive archive;
            writeState( archive );
            listCarriedEdit.assign( archive.getData(), archive.getData() + archive.getSize() );
        }
        const bool bLoaded = reloadTerrain();
        if ( bLoaded && listCarriedEdit.empty() == false )
            restoreState( std::move( listCarriedEdit ) );
        return bLoaded;
    }

    bool TerrainComponent::reloadTerrain()
    {
        SW_PROFILE_SCOPE( "GT.Terrain.reload" );
        releaseChunks();
        _heightfield.shutdown();
        _listChunkGeneration.clear();
        _listChunkSplatRevision.clear();
        ++_heightfieldGeneration; // 실패해도 오른다 — 비워진 높이장으로 만든 바디도 낡았다
        _splatRevision       = 0;
        _bHeightsWritten     = false;
        _bHolesWritten       = false;
        _bResolutionReplaced = false;
        releaseCPUSplat(); // 칠한 것은 버리고 디스크 가중치로 다시 만든다
        if ( _heightfieldPath.empty() )
            return false;

        HeightfieldAsset data;
        _loadedHeightfieldPath = _heightfieldPath.path();
        if ( data.loadFromAsset( AssetID{ _heightfieldPath } ) == false )
            return false;
        if ( _heightfield.initialize( data, getWorldPosition(), _size, _heightMin, _heightMax ) == false )
            return false;
        _listBaseHeight = _heightfield.getHeightSamples(); // 에셋이 원본이고, 레이어는 낸 쪽이 넣은 채로 남아 다시 덮는다
        composeAllBeforeChunks();
        applyLayerRules();
        if ( TerrainMeshBuilder::makeLayout( data._resolution, _chunkCells, _layout ) == false )
        {
            SW_LOG_ERROR_ID( "TerrainComponent.TerrainChunkSizeMust", "Terrain '%#': chunk size %# must be a power of two dividing resolution - 1 (%#)", _heightfieldPath.c_str(), _chunkCells, data._resolution - 1 );
            _heightfield.shutdown();
            return false;
        }
        if ( loadSplatWeights() == false )
        {
            _heightfield.shutdown();
            return false;
        }
        acquireMaterial();
        createChunks();
        _listChunkGeneration.assign( _layout.getChunkCount(), _heightfieldGeneration );
        _listChunkSplatRevision.assign( _layout.getChunkCount(), 0u );
        return true;
    }

    bool TerrainComponent::writeHeights( const vector<float32>& listHeight, const TerrainSampleRect& rect )
    {
        // 레이어가 없으면 원본이 곧 그려진 높이다(합치기 비용 0).
        const vector<float32>& listComposed = _listHeightLayer.empty() ? listHeight : composeHeights( listHeight, rect );
        if ( writeComposedHeights( listComposed, rect ) == false )
            return false;
        _bHeightsWritten = true;
        for ( uint32 sampleZ = rect._minZ; sampleZ <= rect._maxZ; ++sampleZ )
        {
            const size_t rowStart = static_cast<size_t>( sampleZ ) * _heightfield.getResolution();
            std::copy( listHeight.begin() + static_cast<ptrdiff_t>( rowStart + rect._minX ), listHeight.begin() + static_cast<ptrdiff_t>( rowStart + rect._maxX + 1 ),
                       _listBaseHeight.begin() + static_cast<ptrdiff_t>( rowStart + rect._minX ) );
        }
        return true;
    }

    void TerrainHeightLayer::applyTo( vector<float32>& inoutListHeight, uint32 resolution, const TerrainSampleRect& rect ) const
    {
        const size_t sampleCount = static_cast<size_t>( resolution ) * resolution;
        if ( inoutListHeight.size() != sampleCount || _listHeight.size() != sampleCount || _listWeight.size() != sampleCount || _rect.isEmpty() || rect.isEmpty() )
            return;
        const uint32 minX = MathUtil::max( rect._minX, _rect._minX );
        const uint32 maxX = MathUtil::min( MathUtil::min( rect._maxX, _rect._maxX ), resolution - 1 );
        const uint32 minZ = MathUtil::max( rect._minZ, _rect._minZ );
        const uint32 maxZ = MathUtil::min( MathUtil::min( rect._maxZ, _rect._maxZ ), resolution - 1 );
        for ( uint32 sampleZ = minZ; sampleZ <= maxZ && minX <= maxX; ++sampleZ )
        {
            for ( uint32 sampleX = minX; sampleX <= maxX; ++sampleX )
            {
                const size_t  index  = static_cast<size_t>( sampleZ ) * resolution + sampleX;
                const float32 weight = _listWeight[index];
                float32&      height = inoutListHeight[index];
                height               = _blend == TerrainHeightBlend::Replace ? MathUtil::lerp( height, _listHeight[index], weight ) : height + _listHeight[index] * weight;
            }
        }
    }

    const vector<float32>& TerrainComponent::composeHeights( const vector<float32>& listBase, const TerrainSampleRect& rect )
    {
        _listComposedHeight = listBase;
        for ( const TerrainHeightLayer& layer : _listHeightLayer )
        {
            layer.applyTo( _listComposedHeight, _heightfield.getResolution(), rect );
        }
        return _listComposedHeight;
    }

    void TerrainComponent::composeAllBeforeChunks()
    {
        if ( _listHeightLayer.empty() || _heightfield.isValid() == false )
            return;
        TerrainSampleRect all{};
        all.include( 0, 0 );
        all.include( _heightfield.getResolution() - 1, _heightfield.getResolution() - 1 );
        (void)_heightfield.writeHeightSamples( composeHeights( _listBaseHeight, all ), all ); // 크기는 원본과 같다 — 레이어는 크기가 맞을 때만 덮인다
    }

    void TerrainComponent::makeBaseHeightfieldAsset( HeightfieldAsset& outData ) const
    {
        _heightfield.makeHeightfieldAsset( _listBaseHeight, _heightMin, _heightMax, outData );
    }

    bool TerrainComponent::setHeightLayer( TerrainHeightLayer layer )
    {
        const size_t sampleCount = static_cast<size_t>( _heightfield.getResolution() ) * _heightfield.getResolution();
        const uint32 resolution  = _heightfield.getResolution();
        const bool   bRectFits   = layer._rect.isEmpty() || ( layer._rect._maxX < resolution && layer._rect._maxZ < resolution );
        const bool   bFits       = _listChunk.empty() == false && layer._pSource != nullptr && layer._listHeight.size() == sampleCount && layer._listWeight.size() == sampleCount && bRectFits;
        if ( bFits == false )
        {
            SW_LOG_ERROR_ID( "TerrainComponent.HeightLayerDoesNotFit", "Terrain '%#': a height layer needs a loaded terrain, a source and %# heights and weights", _heightfieldPath.c_str(),
                             static_cast<uint32>( sampleCount ) );
            return false;
        }
        TerrainSampleRect dirty    = layer._rect;
        bool              bSwapped = false;
        for ( TerrainHeightLayer& existing : _listHeightLayer )
        {
            if ( existing._pSource != layer._pSource )
                continue;
            if ( existing._rect.isEmpty() == false )
            {
                dirty.include( existing._rect._minX, existing._rect._minZ );
                dirty.include( existing._rect._maxX, existing._rect._maxZ );
            }
            existing = std::move( layer );
            bSwapped = true;
            break;
        }
        if ( bSwapped == false )
            _listHeightLayer.push_back( std::move( layer ) );
        std::stable_sort( _listHeightLayer.begin(), _listHeightLayer.end(), []( const TerrainHeightLayer& lhs, const TerrainHeightLayer& rhs )
        { return lhs._order < rhs._order; } );
        return dirty.isEmpty() || writeComposedHeights( composeHeights( _listBaseHeight, dirty ), dirty );
    }

    bool TerrainComponent::removeHeightLayer( const void* pSource )
    {
        for ( size_t index = 0; index < _listHeightLayer.size(); ++index )
        {
            if ( _listHeightLayer[index]._pSource != pSource )
                continue;
            const TerrainSampleRect dirty = _listHeightLayer[index]._rect;
            _listHeightLayer.erase( _listHeightLayer.begin() + static_cast<ptrdiff_t>( index ) );
            if ( dirty.isEmpty() == false && _listChunk.empty() == false )
                (void)writeComposedHeights( composeHeights( _listBaseHeight, dirty ), dirty ); // 범위는 레이어를 넣을 때 맞췄다
            return true;
        }
        return false;
    }

    bool TerrainComponent::writeComposedHeights( const vector<float32>& listComposed, const TerrainSampleRect& rect )
    {
        if ( _listChunk.empty() || _heightfield.writeHeightSamples( listComposed, rect ) == false )
            return false;
        using Internal = TerrainComponentInternal;
        // 충돌은 바뀐 샘플을 가진 청크만 낡는다(청크 경계 샘플은 양쪽 청크가 쓴다). 메시는 노멀이 이웃 샘플을 읽으므로 한 샘플 바깥까지 다시 만든다.
        const uint32      last = _heightfield.getResolution() - 1;
        TerrainSampleRect grown{};
        grown.include( rect._minX > 0 ? rect._minX - 1 : 0, rect._minZ > 0 ? rect._minZ - 1 : 0 );
        grown.include( MathUtil::min( rect._maxX + 1, last ), MathUtil::min( rect._maxZ + 1, last ) );
        markChunksEdited( Internal::findChunksOfSamples( _layout, rect ), Internal::findChunksOfSamples( _layout, grown ), rect );
        return true;
    }

    bool TerrainComponent::writeHoles( const vector<uint8>& listHole, const TerrainSampleRect& cellRect )
    {
        if ( _listChunk.empty() || _heightfield.writeHoleCells( listHole, cellRect ) == false )
            return false;
        _bHolesWritten = true;
        // 셀 c 는 청크 c / 칸 하나에만 든다 — 충돌과 메시 모두 그 청크만 낡는다(노멀은 구멍을 보지 않는다).
        const uint32      cells = _layout._chunkCells;
        TerrainSampleRect chunkRect{};
        chunkRect.include( cellRect._minX / cells, cellRect._minZ / cells );
        chunkRect.include( cellRect._maxX / cells, cellRect._maxZ / cells );
        TerrainSampleRect sampleRect{};
        sampleRect.include( cellRect._minX, cellRect._minZ );
        sampleRect.include( cellRect._maxX + 1, cellRect._maxZ + 1 );
        markChunksEdited( chunkRect, chunkRect, sampleRect );
        return true;
    }

    void TerrainComponent::markChunksEdited( const TerrainSampleRect& generationChunks, const TerrainSampleRect& meshChunks, const TerrainSampleRect& sampleRect )
    {
        using Internal = TerrainComponentInternal;
        ++_heightfieldGeneration;
        for ( uint32 chunkZ = generationChunks._minZ; chunkZ <= generationChunks._maxZ; ++chunkZ )
        {
            for ( uint32 chunkX = generationChunks._minX; chunkX <= generationChunks._maxX; ++chunkX )
            {
                _listChunkGeneration[static_cast<size_t>( chunkZ ) * _layout._chunkCountX + chunkX] = _heightfieldGeneration;
            }
        }
        for ( uint32 chunkZ = meshChunks._minZ; chunkZ <= meshChunks._maxZ; ++chunkZ )
        {
            for ( uint32 chunkX = meshChunks._minX; chunkX <= meshChunks._maxX; ++chunkX )
            {
                const uint32 chunkIndex = chunkZ * _layout._chunkCountX + chunkX;
                Chunk&       chunk      = _listChunk[chunkIndex];
                chunk._batch->setBoundsRadius( 0, _layout.computeChunkBoundsRadius( _heightfield, chunkX, chunkZ ) );
                if ( chunk._bMeshStale == false )
                    _listStaleChunk.push_back( chunkIndex );
                chunk._bMeshStale = true;
                for ( ChunkMeshCacheEntry& cached : chunk._arrCachedMesh )
                    cached = ChunkMeshCacheEntry{}; // 옛 높이로 만든 메시다
            }
        }
        // 큰 사각형은 청크 메시를 프레임마다 나눠 다시 만든다(남은 것은 틱이 이어서). 브러시 한 번(청크 넷 이하)은 바로 끝난다.
        rebuildStaleChunkMeshes();
        invalidateNavigation( sampleRect );
    }

    void TerrainComponent::invalidateNavigation( const TerrainSampleRect& sampleRect )
    {
        // 내비메시는 바뀐 자리의 타일만 워커가 다시 베이크한다(타일은 XZ 로 고르므로 높이는 범위 전체로 둔다).
        GameObject*        pOwner   = getOwner();
        GameObjectManager* pManager = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        if ( pManager == nullptr )
            return;
        const float3 low  = _heightfield.getSamplePosition( sampleRect._minX, sampleRect._minZ );
        const float3 high = _heightfield.getSamplePosition( sampleRect._maxX, sampleRect._maxZ );
        const AABB   box{
            float3{ low._x, _heightfield.getOrigin()._y + _heightMin,  low._z},
            float3{high._x, _heightfield.getOrigin()._y + _heightMax, high._z}
        };
        pManager->getSubsystem<SceneNavigation>().invalidateArea( box, true );
    }

    bool TerrainComponent::isResolutionUsable( uint32 resolution ) const
    {
        TerrainChunkLayout layout{};
        return resolution >= 2 && TerrainMeshBuilder::makeLayout( resolution, _chunkCells, layout );
    }

    bool TerrainComponent::replaceHeightfield( uint32 resolution, const vector<float32>& listHeight, const vector<uint8>& listHole )
    {
        TerrainChunkLayout layout{};
        const bool         bLayoutFits = resolution >= 2 && TerrainMeshBuilder::makeLayout( resolution, _chunkCells, layout );
        if ( _listChunk.empty() )
            return false;
        if ( bLayoutFits == false )
        {
            SW_LOG_ERROR_ID( "TerrainComponent.TerrainResolutionDoesNot", "Terrain '%#': resolution %# does not divide into chunks of %# cells (resolution - 1 must be a multiple)", _heightfieldPath.c_str(), resolution, _chunkCells );
            return false;
        }
        if ( _heightfield.replaceSamples( resolution, listHeight, listHole ) == false )
        {
            SW_LOG_ERROR_ID( "TerrainComponent.TerrainHeightsHoleCells", "Terrain '%#': %# heights and %# hole cells do not fit resolution %#", _heightfieldPath.c_str(), static_cast<uint32>( listHeight.size() ),
                             static_cast<uint32>( listHole.size() ), resolution );
            return false;
        }
        _layout              = layout;
        _bHeightsWritten     = true;
        _bHolesWritten       = true;
        _bResolutionReplaced = true;
        _listBaseHeight      = listHeight;
        composeAllBeforeChunks(); // 크기가 다른 레이어는 덮이지 않는다 — 낸 쪽이 새 크기로 다시 넣는다
        ++_heightfieldGeneration;
        createChunks();
        _listChunkGeneration.assign( _layout.getChunkCount(), _heightfieldGeneration );
        // 청크 배치가 바뀌었다 — 스플랫으로 만든 것도 모든 청크가 바뀐 것으로 친다(`findEditedArea`).
        _listChunkSplatRevision.assign( _layout.getChunkCount(), _splatRevision );
        TerrainSampleRect all{};
        all.include( 0, 0 );
        all.include( resolution - 1, resolution - 1 );
        invalidateNavigation( all );
        return true;
    }

    bool TerrainComponent::resampleHeightfield( uint32 resolution )
    {
        const uint32 current = _heightfield.getResolution();
        if ( _heightfield.isValid() == false || resolution == current )
            return false;
        vector<float32> listHeight;
        vector<uint8>   listHole;
        if ( TerrainHeightfield::resampleHeights( _listBaseHeight, current, resolution, listHeight ) == false ||
             TerrainHeightfield::resampleHoles( _heightfield.getHoleCells(), current, resolution, listHole ) == false )
            return false;
        return replaceHeightfield( resolution, listHeight, listHole );
    }

    bool TerrainComponent::writeLayerWeights( const vector<SurfaceLayerWeights>& listWeight, const TerrainSampleRect& rect )
    {
        if ( _heightfield.writeSplatWeights( listWeight, rect ) == false )
            return false;
        ++_splatRevision;
        markSplatChunks( rect );
        // 엔진 서비스가 없으면(CPU 테스트) 텍스처가 없고 CPU 값만 바뀐다.
        if ( _arrCPUSplatPath[0].empty() )
            return true;
        // 바뀐 사각형만 평면마다 한 번에 올린다(렌더 스레드가 다음 프레임 기록 전에 올린다).
        TextureCache& textures = engine::getSubsystem<AssetManager>().getAssetCache<TextureCache>();
        const uint32  width    = rect._maxX - rect._minX + 1;
        const uint32  height   = rect._maxZ - rect._minZ + 1;
        for ( uint32 plane = 0; plane < SurfaceLayerWeights::kPlaneCount; ++plane )
        {
            vector<uint8> rgbaBytes;
            const bool    bPlaneMade = _heightfield.makeSplatPlane( plane, rect, rgbaBytes );
            SW_ASSERT( bPlaneMade ); // 쓰기가 막 성공했으므로 사각형은 스플랫 안이다
            if ( bPlaneMade == false )
                continue;
            textures.requestRegionUpdate( _arrCPUSplatPath[plane], rect._minX, rect._minZ, width, height, std::move( rgbaBytes ) );
        }
        return true;
    }

    void TerrainComponent::markSplatChunks( const TerrainSampleRect& texelRect )
    {
        using Internal           = TerrainComponentInternal;
        const uint32 chunkCount  = _layout.getChunkCount();
        const uint32 splatWidth  = _heightfield.getSplatWidth();
        const uint32 splatHeight = _heightfield.getSplatHeight();
        const bool   bTracked    = chunkCount > 0 && _listChunkSplatRevision.size() == chunkCount && splatWidth > 0 && splatHeight > 0 && texelRect.isEmpty() == false;
        if ( bTracked == false )
            return;
        // 쌍선형은 한 텍셀 바깥까지 읽는다. 텍셀 t 는 지형 정규 좌표 t / (너비 - 1) 이고 샘플로는 그 × (해상도 - 1) 이다.
        const uint32      lastSample = _heightfield.getResolution() - 1;
        const uint32      lastTexelX = splatWidth - 1;
        const uint32      lastTexelZ = splatHeight - 1;
        const uint32      minTexelX  = texelRect._minX > 0 ? texelRect._minX - 1 : 0u;
        const uint32      minTexelZ  = texelRect._minZ > 0 ? texelRect._minZ - 1 : 0u;
        const uint32      maxTexelX  = MathUtil::min( texelRect._maxX + 1, lastTexelX );
        const uint32      maxTexelZ  = MathUtil::min( texelRect._maxZ + 1, lastTexelZ );
        TerrainSampleRect sampleRect{};
        sampleRect.include( lastTexelX > 0 ? minTexelX * lastSample / lastTexelX : 0u, lastTexelZ > 0 ? minTexelZ * lastSample / lastTexelZ : 0u );
        sampleRect.include( lastTexelX > 0 ? ( maxTexelX * lastSample + lastTexelX - 1 ) / lastTexelX : lastSample,
                            lastTexelZ > 0 ? ( maxTexelZ * lastSample + lastTexelZ - 1 ) / lastTexelZ : lastSample );
        const TerrainSampleRect chunkRect = Internal::findChunksOfSamples( _layout, sampleRect );
        for ( uint32 chunkZ = chunkRect._minZ; chunkZ <= chunkRect._maxZ; ++chunkZ )
        {
            for ( uint32 chunkX = chunkRect._minX; chunkX <= chunkRect._maxX; ++chunkX )
            {
                _listChunkSplatRevision[static_cast<size_t>( chunkZ ) * _layout._chunkCountX + chunkX] = _splatRevision;
            }
        }
    }

    bool TerrainComponent::findEditedArea( uint32 sinceGeneration, uint32 sinceSplatRevision, float2& outMin, float2& outMax ) const
    {
        using Internal          = TerrainComponentInternal;
        const uint32 chunkCount = _layout.getChunkCount();
        const bool   bTracked   = _heightfield.isValid() && chunkCount > 0 && _listChunkGeneration.size() == chunkCount && _listChunkSplatRevision.size() == chunkCount;
        if ( bTracked == false )
            return false;
        TerrainSampleRect chunkRect{};
        for ( uint32 chunkIndex = 0; chunkIndex < chunkCount; ++chunkIndex )
        {
            const bool bEdited = _listChunkGeneration[chunkIndex] > sinceGeneration || _listChunkSplatRevision[chunkIndex] > sinceSplatRevision;
            if ( bEdited )
                chunkRect.include( chunkIndex % _layout._chunkCountX, chunkIndex / _layout._chunkCountX );
        }
        if ( chunkRect.isEmpty() )
            return false;
        const float3  origin   = _heightfield.getOrigin();
        const float2  cellSize = _heightfield.getCellSize();
        const float32 cells    = static_cast<float32>( _layout._chunkCells );
        const float32 margin   = static_cast<float32>( Internal::kEditedAreaMarginCells );
        outMin                 = float2{ origin._x + ( static_cast<float32>( chunkRect._minX ) * cells - margin ) * cellSize._x,
                         origin._z + ( static_cast<float32>( chunkRect._minZ ) * cells - margin ) * cellSize._y };
        outMax                 = float2{ origin._x + ( static_cast<float32>( chunkRect._maxX + 1 ) * cells + margin ) * cellSize._x,
                         origin._z + ( static_cast<float32>( chunkRect._maxZ + 1 ) * cells + margin ) * cellSize._y };
        return true;
    }

    void TerrainComponent::releaseCPUSplat()
    {
        for ( string& path : _arrCPUSplatPath )
        {
            if ( path.empty() )
                continue;
            if ( engine::areEngineSubsystemsBound() )
                engine::getSubsystem<AssetManager>().getAssetCache<TextureCache>().releaseCPUTexture( path );
            path.clear();
        }
    }

    void TerrainComponent::serializeState( StateIO& io )
    {
        // 쓸 값으로 채운 지역 변수를 놓는다 — 읽을 때는 읽은 값으로 덮인다.
        bool bHeights = _bHeightsWritten && _heightfield.isValid();
        io.header( TerrainComponentInternal::kStateFormat );
        io.value( bHeights );
        if ( io.isOk() == false )
        {
            SW_LOG_WARNING_ID( "TerrainComponent.TerrainUnsavedEditState", "Terrain '%#': unsaved edit state did not read - keeping the asset values", _heightfieldPath.c_str() );
            return;
        }
        if ( bHeights && serializeHeightEdits( io ) == false )
            return;
        bool bHoles = _bHolesWritten && _heightfield.isValid();
        io.value( bHoles );
        if ( bHoles && serializeHoleEdits( io ) == false )
            return;
        bool bSplat = _splatRevision > 0 && _heightfield.getSplatWidth() > 0;
        io.value( bSplat );
        if ( bSplat )
            serializeSplatEdits( io );
    }

    bool TerrainComponent::serializeHeightEdits( StateIO& io )
    {
        uint32 resolution  = _heightfield.getResolution();
        bool   bResized    = _bResolutionReplaced;
        uint32 sampleCount = static_cast<uint32>( _listBaseHeight.size() ); // 원본만 싣는다 — 레이어는 낸 쪽이 다시 넣는다
        io.value( resolution );
        io.value( bResized );
        io.value( sampleCount );
        Archive& archive = io.getArchive(); // 높이는 개수 뒤 날 float 바이트다(유한 값만 읽는다) — 칸 함수가 없는 코덱이다
        if ( io.isWriting() )
        {
            archive.writeBytes( _listBaseHeight.data(), _listBaseHeight.size() * sizeof( float32 ) );
            return true;
        }
        // 크기를 먼저 비교해 맞지 않는 수로 버퍼를 잡지 않는다. 해상도가 달라도 되는 것은 크기를 바꾼 편집(`replaceHeightfield`)뿐이다.
        // 디스크 에셋을 다른 해상도로 다시 가져왔으면 낡은 편집이 그것을 덮지 않는다.
        const uint32 current    = _heightfield.getResolution();
        const bool   bSameSize  = resolution == current;
        const bool   bSizeKnown = bSameSize || ( bResized && isResolutionUsable( resolution ) );
        const bool   bFits      = io.isOk() && bSizeKnown && static_cast<uint64>( sampleCount ) == static_cast<uint64>( resolution ) * resolution &&
                           archive.hasBytesAvailable( static_cast<uint64>( sampleCount ) * sizeof( float32 ) );
        vector<float32> listHeight( bFits ? sampleCount : 0u ); // 위 bFits 가 남은 바이트로 걸렀다
        if ( bFits )
            archive.readFiniteFloats( listHeight.data(), sampleCount ); // NaN 높이는 물리 · 렌더 어디서도 걸러지지 않는다
        const bool bRead    = bFits && io.isOk();
        bool       bWritten = false;
        if ( bRead && bSameSize )
        {
            TerrainSampleRect all{};
            all.include( 0, 0 );
            all.include( resolution - 1, resolution - 1 );
            bWritten = writeHeights( listHeight, all );
        }
        else if ( bRead )
        {
            vector<uint8> listHole;
            bWritten = TerrainHeightfield::resampleHoles( _heightfield.getHoleCells(), current, resolution, listHole ) && replaceHeightfield( resolution, listHeight, listHole );
        }
        if ( bWritten )
            return true;
        SW_LOG_WARNING_ID( "TerrainComponent.TerrainUnsavedHeightEdits", "Terrain '%#': unsaved height edits (%#x%#) do not fit the reloaded heightfield - keeping the asset values", _heightfieldPath.c_str(), resolution, resolution );
        io.fail();
        return false;
    }

    bool TerrainComponent::serializeHoleEdits( StateIO& io )
    {
        uint32        resolution = _heightfield.getResolution();
        vector<uint8> listHole   = _heightfield.getHoleCells(); // 비었으면 구멍 없음
        io.value( resolution );
        io.value( listHole );
        if ( io.isWriting() )
            return true;
        const uint32 cells    = resolution >= 2 ? resolution - 1 : 0u;
        const bool   bSizeOk  = listHole.empty() || listHole.size() == static_cast<size_t>( cells ) * cells;
        const bool   bFits    = io.isOk() && cells > 0 && resolution == _heightfield.getResolution() && bSizeOk;
        bool         bWritten = false;
        if ( bFits )
        {
            // 빈 마스크는 구멍 없음이다 — 다시 읽은 에셋에 구멍이 있어도 모두 0 으로 쓴다.
            vector<uint8>     listAll = listHole.empty() ? vector<uint8>( static_cast<size_t>( cells ) * cells, 0u ) : std::move( listHole );
            TerrainSampleRect all{};
            all.include( 0, 0 );
            all.include( cells - 1, cells - 1 );
            bWritten = writeHoles( listAll, all );
        }
        if ( bWritten )
            return true;
        SW_LOG_WARNING_ID( "TerrainComponent.TerrainUnsavedHoleEdits", "Terrain '%#': unsaved hole edits (%#x%#) do not fit the reloaded heightfield - keeping the asset values", _heightfieldPath.c_str(), resolution, resolution );
        io.fail();
        return false;
    }

    void TerrainComponent::serializeSplatEdits( StateIO& io )
    {
        uint32        width      = _heightfield.getSplatWidth();
        uint32        height     = _heightfield.getSplatHeight();
        vector<uint8> splatBytes = _heightfield.getSplatBytes();
        io.value( width );
        io.value( height );
        io.value( splatBytes );
        if ( io.isWriting() )
            return;
        const size_t texelCount = static_cast<size_t>( width ) * height;
        const bool   bFits      = io.isOk() && texelCount > 0 && width == _heightfield.getSplatWidth() && height == _heightfield.getSplatHeight();
        if ( bFits == false || splatBytes.size() != texelCount * SurfaceLayerWeights::kLayerCount )
        {
            SW_LOG_WARNING_ID( "TerrainComponent.TerrainUnsavedSplatEdits", "Terrain '%#': unsaved splat edits (%#x%#) do not fit the reloaded splat - keeping the asset values", _heightfieldPath.c_str(), width, height );
            io.fail();
            return;
        }
        // 바이트를 그대로 되돌리도록 가중치는 정규화하지 않는다(`writeLayerWeights` 는 x 255 를 반올림한다).
        vector<SurfaceLayerWeights> listWeight( texelCount );
        for ( size_t texel = 0; texel < texelCount; ++texel )
        {
            const uint8* pTexel = &splatBytes[texel * SurfaceLayerWeights::kLayerCount];
            for ( uint32 layer = 0; layer < SurfaceLayerWeights::kLayerCount; ++layer )
            {
                listWeight[texel].set( layer, unorm8::fromRaw( pTexel[layer] ).toFloat() );
            }
        }
        TerrainSampleRect all{};
        all.include( 0, 0 );
        all.include( width - 1, height - 1 );
        if ( writeLayerWeights( listWeight, all ) == false )
            SW_LOG_WARNING_ID( "TerrainComponent.TerrainCouldNotWrite", "Terrain '%#': could not write back the unsaved splat edits", _heightfieldPath.c_str() );
    }

    SW_COMPONENT_STATE_CODEC( TerrainComponent )

    void TerrainComponent::restoreState( vector<uint8>&& bytes )
    {
        Archive archive( bytes.data(), static_cast<uint64>( bytes.size() ) );
        (void)readState( archive ); // 맞지 않는 묶음은 serializeState 가 알리고 디스크 값으로 둔다
    }

    bool TerrainComponent::loadSplatWeights()
    {
        _heightfield.setSplat( 0, 0, {} );
        // 경로가 비었으면 이 지형은 레이어를 칠하지 않는다(데이터가 정한 것이다). 정한 가중치를 읽지 못하면 레이어 0 으로 두지 않고 지형을 읽지 않는다.
        if ( _layerWeightsPath.empty() )
            return true;
        LayerWeightsAsset data;
        if ( data.loadFromAsset( AssetID{ _layerWeightsPath } ) == false )
        {
            SW_LOG_ERROR_ID( "TerrainComponent.TerrainLayerWeightsDid", "Terrain '%#': layer weights '%#' did not load - the terrain is not loaded (expected a %# asset)", _heightfieldPath.c_str(), _layerWeightsPath.c_str(),
                             string( LayerWeightsAsset::kExtension ).c_str() );
            return false;
        }
        _heightfield.setSplat( data._width, data._height, data._bytes );
        // 그리는 호스트는 이 바이트로 자기 GPU 텍스처를 만든다(칠하기도 이 텍스처를 고친다). 엔진 서비스가 없으면(CPU 테스트) CPU 값만 둔다.
        if ( engine::areEngineSubsystemsBound() == false )
            return true;
        // RGBA8 한 장에 레이어 넷이다 - 평면마다 텍스처 하나를 만든다.
        TextureCache& textures = engine::getSubsystem<AssetManager>().getAssetCache<TextureCache>();
        for ( uint32 plane = 0; plane < SurfaceLayerWeights::kPlaneCount; ++plane )
        {
            vector<uint8> rgbaBytes;
            string        path  = textures.makeUniqueCPUTexturePath( "terrain/splat" );
            const bool    bMade = _heightfield.makeFullSplatPlane( plane, rgbaBytes ) && textures.createCPUTexture( path, data._width, data._height, std::move( rgbaBytes ) );
            if ( bMade == false )
            {
                SW_LOG_ERROR_ID( "TerrainComponent.TerrainCouldNotCreate", "Terrain '%#': could not create splat texture %# for '%#' (%#x%#)", _heightfieldPath.c_str(), plane, _layerWeightsPath.c_str(), data._width, data._height );
                releaseCPUSplat(); // 만든 평면이 있으면 놓는다 - 반쪽 스플랫으로 그리지 않는다
                return false;
            }
            _arrCPUSplatPath[plane] = std::move( path );
        }
        return true;
    }

    void TerrainComponent::applyLayerRules()
    {
        vector<TerrainLayerRule> listRule;
        listRule.reserve( _listLayer.size() );
        for ( const TerrainLayer& layer : _listLayer )
        {
            listRule.push_back( layer._rule );
        }
        _heightfield.setLayerRules( listRule );
    }

    void TerrainComponent::acquireMaterial()
    {
        using Internal = TerrainComponentInternal;
        // 칸이 비면 엔진 기본 지형 머티리얼이다 - 지오모프를 켰으면 정점 변형을 켠 쌍둥이 머티리얼이다(둘 다 값의 기준은 엔진 기본 에셋 표).
        const EngineDefaultAssets& defaults     = engine::getSubsystem<EngineDefaultAssets>();
        const string&              defaultPath  = _bGeomorph == SW_TRUE ? defaults._terrainGeomorphMaterial.get() : defaults._terrainMaterial.get();
        const string&              materialPath = _materialPath.empty() ? defaultPath : _materialPath.path();
        if ( _material.acquire( materialPath ) == false )
            return;
        // 없는 레이어(목록보다 뒤)는 색 흰색 · 디테일 0 · 나머지 기본 레이어 값이다 — 가중치가 0 이라 그림에 닿지 않지만 칸은 정의된 값으로 채운다.
        const TerrainLayer defaultLayer{};
        float32            arrDetail[kMaxLayerCount]{};
        float32            arrTriplanar[kMaxLayerCount]{};
        float32            arrRoughness[kMaxLayerCount]{};
        float32            arrPorosity[kMaxLayerCount]{};
        float32            arrWetness[kMaxLayerCount]{};
        for ( uint32 layerIndex = 0; layerIndex < kMaxLayerCount; ++layerIndex )
        {
            const bool              bListed = layerIndex < _listLayer.size();
            const TerrainLayer&     layer   = bListed ? _listLayer[layerIndex] : defaultLayer;
            const TerrainLayerRule& rule    = layer._rule;
            _material.setVector( Internal::getLayerColorName( layerIndex ), layer._color );
            _material.setVector( Internal::getLayerRuleName( layerIndex ), float4{ rule._slopeMin.radians(), rule._slopeMax.radians(), rule._altitudeRange._x, rule._altitudeRange._y } );
            _material.setVector( Internal::getLayerParamsName( layerIndex ), float4{ rule._slopeFade.radians(), rule._altitudeFade, rule._strength, layer._sparkle } );
            arrDetail[layerIndex]    = bListed ? layer._detailStrength : 0.0f;
            arrTriplanar[layerIndex] = layer._bTriplanar ? 1.0f : 0.0f;
            arrRoughness[layerIndex] = layer._roughness;
            arrPorosity[layerIndex]  = layer._porosity;
            arrWetness[layerIndex]   = layer._wetness;
        }
        // 레이어 넷마다 벡터 하나 - 평면 0 은 레이어 0..3 (이름 끝 숫자 없음), 평면 1 은 레이어 4..7 (이름 끝 1).
        _material.setVector( hashed_string( "_layerDetail" ), float4{ arrDetail[0], arrDetail[1], arrDetail[2], arrDetail[3] } );
        _material.setVector( hashed_string( "_layerTriplanar" ), float4{ arrTriplanar[0], arrTriplanar[1], arrTriplanar[2], arrTriplanar[3] } );
        _material.setVector( hashed_string( "_layerDetail1" ), float4{ arrDetail[4], arrDetail[5], arrDetail[6], arrDetail[7] } );
        _material.setVector( hashed_string( "_layerTriplanar1" ), float4{ arrTriplanar[4], arrTriplanar[5], arrTriplanar[6], arrTriplanar[7] } );
        _material.setVector( hashed_string( "_layerRoughness" ), float4{ arrRoughness[0], arrRoughness[1], arrRoughness[2], arrRoughness[3] } );
        _material.setVector( hashed_string( "_layerRoughness1" ), float4{ arrRoughness[4], arrRoughness[5], arrRoughness[6], arrRoughness[7] } );
        _material.setVector( hashed_string( "_layerPorosity" ), float4{ arrPorosity[0], arrPorosity[1], arrPorosity[2], arrPorosity[3] } );
        _material.setVector( hashed_string( "_layerPorosity1" ), float4{ arrPorosity[4], arrPorosity[5], arrPorosity[6], arrPorosity[7] } );
        _material.setVector( hashed_string( "_layerWetness" ), float4{ arrWetness[0], arrWetness[1], arrWetness[2], arrWetness[3] } );
        _material.setVector( hashed_string( "_layerWetness1" ), float4{ arrWetness[4], arrWetness[5], arrWetness[6], arrWetness[7] } );
        // x 는 스플랫 너비(텍셀 중심 맞추기), y 는 디테일 반복(1/m), z 는 높이 섞기 깊이(0 = 끔)다. 날씨(_weather)는 파라미터 묶음이 싣는다.
        const float32 splatWidth = static_cast<float32>( _heightfield.getSplatWidth() );
        _material.setVector( hashed_string( "_terrainParams" ), float4{ splatWidth, _detailTiling, _heightBlendDepth, 0.0f } );
        _material.setVector( hashed_string( "_terrainSurface" ), float4{ _puddleScale, _sparkleDensity, _snowSparkle, 0.0f } );
        _material.setTexture( hashed_string( "_splatMap" ), _arrCPUSplatPath[0] );
        _material.setTexture( hashed_string( "_splatMap1" ), _arrCPUSplatPath[1] );
        _material.setTexture( hashed_string( "_detailMap" ), _detailTexturePath );
    }

    void TerrainComponent::releaseChunks()
    {
        // 레지스트리에서 한 번에 빼고(배치마다 소멸자가 빼면 목록을 청크 수만큼 접는다) 놓는다. 이미 빠진 배치의 소멸자는 아무것도 하지 않는다.
        if ( _pPrimitiveRegistry != nullptr )
        {
            vector<PrimitiveBatch*> listBatch;
            listBatch.reserve( _listChunk.size() );
            for ( Chunk& chunk : _listChunk )
            {
                listBatch.push_back( chunk._batch.get() );
            }
            _pPrimitiveRegistry->removeInstanceBatches( vector_reference<PrimitiveBatch* const>( listBatch.data(), listBatch.size() ) );
        }
        _listChunk.clear();
        _listStaleChunk.clear();
    }

    void TerrainComponent::createChunks()
    {
        releaseChunks();
        const uint32 chunkCount = _layout.getChunkCount();
        _listChunk.resize( chunkCount );
        vector<uint32> listAllChunk( chunkCount );
        for ( uint32 chunkIndex = 0; chunkIndex < chunkCount; ++chunkIndex )
        {
            const uint32 chunkX = chunkIndex % _layout._chunkCountX;
            const uint32 chunkZ = chunkIndex / _layout._chunkCountX;
            Chunk&       chunk  = _listChunk[chunkIndex];
            chunk._lod          = 0;
            for ( uint32& neighborLOD : chunk._arrNeighborLOD )
            {
                neighborLOD = 0;
            }
            shared_ptr<Mesh> placeholder = Mesh::create( MeshCPUAccess::Keep );
            placeholder->setVertexFormat( MeshVertexFormat::HighPrecision ); // 청크 메시와 같은 형식(아래 setMesh)
            chunk._batch = sw::make_unique<MeshInstanceBatch>( std::move( placeholder ), _material.getMaterial(), _material.getInstance(), 1u, MeshInstanceWriter::CPU );
            chunk._batch->setOwnerComponent( this );
            chunk._batch->setWorld( 0, float4x4::makeTranslation( _layout.computeChunkTranslation( _heightfield, chunkX, chunkZ ) ) );
            chunk._batch->setBoundsRadius( 0, _layout.computeChunkBoundsRadius( _heightfield, chunkX, chunkZ ) );
            listAllChunk[chunkIndex] = chunkIndex;
        }
        // 메시를 모두 채운 뒤에 등록한다 — 빈 메시 배치가 레지스트리에 한 번도 보이지 않는다.
        rebuildChunkMeshes( listAllChunk );
        if ( _pPrimitiveRegistry == nullptr )
            return;
        for ( Chunk& chunk : _listChunk )
        {
            _pPrimitiveRegistry->addInstanceBatch( chunk._batch.get() );
        }
    }

    void TerrainComponent::rebuildChunkMeshes( const vector<uint32>& listChunkIndex )
    {
        using Internal = TerrainComponentInternal;
        // 들고 있던 메시가 맞으면 그것을 앞으로 옮겨 쓰고, 나머지만 만든다. 낡은(높이를 쓴) 청크는 캐시를 이미 비웠다.
        vector<uint32> listBuildChunk;
        listBuildChunk.reserve( listChunkIndex.size() );
        for ( const uint32 chunkIndex : listChunkIndex )
        {
            Chunk&       chunk = _listChunk[chunkIndex];
            const uint32 key   = Internal::makeChunkMeshKey( chunk._lod, chunk._arrNeighborLOD );
            uint32       found = kChunkMeshCacheCount;
            for ( uint32 slot = 0; slot < kChunkMeshCacheCount && chunk._bMeshStale == false; ++slot )
            {
                if ( chunk._arrCachedMesh[slot]._mesh != nullptr && chunk._arrCachedMesh[slot]._key == key )
                {
                    found = slot;
                    break;
                }
            }
            if ( found == kChunkMeshCacheCount )
            {
                listBuildChunk.push_back( chunkIndex );
                continue;
            }
            std::rotate( chunk._arrCachedMesh, chunk._arrCachedMesh + found, chunk._arrCachedMesh + found + 1 );
            chunk._vertexCount = chunk._arrCachedMesh[0]._vertexCount;
            chunk._batch->setMesh( chunk._arrCachedMesh[0]._mesh );
        }

        const uint32 rebuildCount = static_cast<uint32>( listBuildChunk.size() );
        if ( rebuildCount == 0 )
            return;
        _chunkMeshBuildCount.add( rebuildCount );
        vector<Internal::ChunkMeshRequest> listRequest( rebuildCount );
        vector<Internal::ChunkMeshBuild>   listBuild( rebuildCount );
        for ( uint32 index = 0; index < rebuildCount; ++index )
        {
            const Chunk&                chunk   = _listChunk[listBuildChunk[index]];
            Internal::ChunkMeshRequest& request = listRequest[index];
            request._chunkIndex                 = listBuildChunk[index];
            request._lod                        = chunk._lod;
            for ( uint32 side = 0; side < static_cast<uint32>( TerrainChunkSide::Count ); ++side )
            {
                request._arrNeighborLOD[side] = chunk._arrNeighborLOD[side];
            }
        }
        Internal::ChunkVertexJob job{};
        job._pHeightfield        = &_heightfield;
        job._pLayout             = &_layout;
        job._pRequest            = listRequest.data();
        job._geomorphLODDistance = _bGeomorph == SW_TRUE ? _lodDistance : 0.0f;
        engine::runParallelInto<Internal::ChunkMeshBuild>( listBuild, Internal::kParallelChunkMeshCount, job );

        // 메시 생성과 배치 교체는 레지스트리 더티 표시를 건드리므로 이 스레드에서 한다.
        for ( uint32 index = 0; index < rebuildCount; ++index )
        {
            Chunk& chunk          = _listChunk[listBuildChunk[index]];
            chunk._vertexCount    = static_cast<uint32>( listBuild[index]._listVertex.size() );
            chunk._bMeshStale     = false;
            shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
            // 지오모프는 색 · 탄젠트 칸에 단위 벡터가 아닌 값(델타 · 청크 경계 · 지면 높이)을 싣는다 — 노멀 · 탄젠트를 줄이는 기본 형식에 넣지 않는다(언리얼 랜드스케이프 전용 vertex factory 자리).
            mesh->setVertexFormat( MeshVertexFormat::HighPrecision );
            // 탄젠트(또는 지오모프 값)와 인덱스는 워커가 채웠다 — 번호는 합친 정점 안이다.
            (void)mesh->setGeometryWithTangents( std::move( listBuild[index]._listVertex ), std::move( listBuild[index]._listIndex ) );
            // 가장 오래 쓰지 않은 칸을 버리고 앞에 넣는다.
            std::rotate( chunk._arrCachedMesh, chunk._arrCachedMesh + kChunkMeshCacheCount - 1, chunk._arrCachedMesh + kChunkMeshCacheCount );
            chunk._arrCachedMesh[0] = ChunkMeshCacheEntry{ mesh, Internal::makeChunkMeshKey( chunk._lod, chunk._arrNeighborLOD ), chunk._vertexCount };
            chunk._batch->setMesh( std::move( mesh ) );
        }
    }

    void TerrainComponent::fillNeighborLODs( uint32 chunkX, uint32 chunkZ, const vector<uint32>& listLOD, uint32 ( &outArrLOD )[4] ) const
    {
        const uint32 ownLOD                                       = listLOD[static_cast<size_t>( chunkZ ) * _layout._chunkCountX + chunkX];
        outArrLOD[static_cast<uint32>( TerrainChunkSide::West )]  = chunkX > 0 ? listLOD[static_cast<size_t>( chunkZ ) * _layout._chunkCountX + chunkX - 1] : ownLOD;
        outArrLOD[static_cast<uint32>( TerrainChunkSide::East )]  = chunkX + 1 < _layout._chunkCountX ? listLOD[static_cast<size_t>( chunkZ ) * _layout._chunkCountX + chunkX + 1] : ownLOD;
        outArrLOD[static_cast<uint32>( TerrainChunkSide::South )] = chunkZ > 0 ? listLOD[static_cast<size_t>( chunkZ - 1 ) * _layout._chunkCountX + chunkX] : ownLOD;
        outArrLOD[static_cast<uint32>( TerrainChunkSide::North )] = chunkZ + 1 < _layout._chunkCountZ ? listLOD[static_cast<size_t>( chunkZ + 1 ) * _layout._chunkCountX + chunkX] : ownLOD;
    }

    uint32 TerrainComponent::updateLODs( const float3& viewPosition )
    {
        using Internal          = TerrainComponentInternal;
        const uint32 chunkCount = static_cast<uint32>( _listChunk.size() );
        _listWantedLOD.resize( chunkCount );
        for ( uint32 chunkIndex = 0; chunkIndex < chunkCount; ++chunkIndex )
        {
            const uint32  chunkX     = chunkIndex % _layout._chunkCountX;
            const uint32  chunkZ     = chunkIndex / _layout._chunkCountX;
            const float32 distance   = Internal::computeChunkDistance( _heightfield, _layout, chunkX, chunkZ, viewPosition );
            const uint32  currentLOD = _listChunk[chunkIndex]._lod;
            uint32        wantedLOD  = TerrainMeshBuilder::selectLOD( distance, _lodDistance, _layout._maxLOD );
            // 임계값 근처에서 흔들리지 않게 한다. 바꾸는 쪽으로 10 % 더 넘어야 바꾼다.
            if ( wantedLOD != currentLOD )
            {
                const float32 margin = wantedLOD > currentLOD ? ( 1.0f - TerrainMeshBuilder::kLODHysteresis ) : ( 1.0f + TerrainMeshBuilder::kLODHysteresis );
                if ( TerrainMeshBuilder::selectLOD( distance * margin, _lodDistance, _layout._maxLOD ) != wantedLOD )
                    wantedLOD = currentLOD;
            }
            _listWantedLOD[chunkIndex] = wantedLOD;
        }

        vector<uint32> listRebuild;
        for ( uint32 chunkIndex = 0; chunkIndex < chunkCount; ++chunkIndex )
        {
            Chunk&       chunk  = _listChunk[chunkIndex];
            const uint32 chunkX = chunkIndex % _layout._chunkCountX;
            const uint32 chunkZ = chunkIndex / _layout._chunkCountX;
            uint32       arrNeighborLOD[4]{};
            fillNeighborLODs( chunkX, chunkZ, _listWantedLOD, arrNeighborLOD );
            bool bChanged = chunk._lod != _listWantedLOD[chunkIndex];
            for ( uint32 side = 0; side < 4; ++side )
            {
                // 이웃이 이쪽보다 고우면 접는 것은 이웃의 일이다. 그 변은 이쪽 메시에 영향이 없다.
                const uint32 oldEffective   = MathUtil::max( chunk._arrNeighborLOD[side], chunk._lod );
                const uint32 newEffective   = MathUtil::max( arrNeighborLOD[side], _listWantedLOD[chunkIndex] );
                bChanged                    = bChanged || oldEffective != newEffective;
                chunk._arrNeighborLOD[side] = arrNeighborLOD[side];
            }
            chunk._lod = _listWantedLOD[chunkIndex];
            if ( bChanged == false )
                continue;
            listRebuild.push_back( chunkIndex );
        }
        // 고리를 넘는 프레임에 바뀐 청크를 한꺼번에 나눠 만든다(이웃 이음매가 같은 프레임에 맞는다).
        rebuildChunkMeshes( listRebuild );
        return static_cast<uint32>( listRebuild.size() );
    }

    uint32 TerrainComponent::getChunkLOD( uint32 chunkX, uint32 chunkZ ) const
    {
        const size_t chunkIndex = static_cast<size_t>( chunkZ ) * _layout._chunkCountX + chunkX;
        return ( chunkX < _layout._chunkCountX && chunkIndex < _listChunk.size() ) ? _listChunk[chunkIndex]._lod : 0u;
    }

    TerrainComponent* TerrainComponent::findTerrainAt( const GameObjectManager& manager, float32 worldX, float32 worldZ )
    {
        for ( TerrainComponent* pTerrain : manager.getComponentRegistry().getAll<TerrainComponent>() )
        {
            if ( pTerrain->isPendingDestroy() || pTerrain->_heightfield.isValid() == false )
                continue;
            const float3 origin  = pTerrain->_heightfield.getOrigin();
            const float2 size    = pTerrain->_heightfield.getSize();
            const bool   bInside = origin._x <= worldX && worldX <= origin._x + size._x && origin._z <= worldZ && worldZ <= origin._z + size._y;
            if ( bInside )
                return pTerrain;
        }
        return nullptr;
    }

    uint32 TerrainComponent::removeHeightLayerExcept( const GameObjectManager& manager, const void* pSource, const TerrainComponent* pKeep )
    {
        uint32 removedCount = 0;
        for ( TerrainComponent* pTerrain : manager.getComponentRegistry().getAll<TerrainComponent>() )
        {
            if ( pTerrain != pKeep && pTerrain->isPendingDestroy() == false && pTerrain->removeHeightLayer( pSource ) )
                ++removedCount;
        }
        return removedCount;
    }
} // namespace sw
