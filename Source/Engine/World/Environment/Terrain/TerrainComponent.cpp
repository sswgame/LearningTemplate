#include "pch.h"

#include "Engine/World/Environment/Terrain/TerrainComponent.h"

#include "Core/Container/EnumArray.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/AABB.h"
#include "Core/Math/Color.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/PackedValues.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Content/CookJob.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Graphics/Mesh/MeshTangentBuilder.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/Rendering/Visual/MeshInstanceBatch.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/World/Environment/Terrain/HeightfieldAsset.h"
#include "Engine/World/Environment/Terrain/LayerWeightsAsset.h"
#include "Engine/World/Navigation/NavMeshGeometry.h"
#include "Engine/World/Navigation/Scene/NavGeometryContribution.h"
#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/World/Object/GameObject/SceneViewSet.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSpatialGridSubsystem.h"
#include "Engine/World/Object/GameObject/Tick/FrameJob.h"

#include "Foundation/Reflection/HasStaticType.h"

namespace sw
{
    namespace
    {
        struct TerrainComponentInternal
        {
            /** @brief 청크 메시 정점 만들기를 워커로 나누는 최소 청크 수입니다. 청크 하나가 디스패치 비용(수십 us)보다 훨씬 크다. */
            static constexpr uint32 kParallelChunkMeshCount = 2;
            /** @brief `tryGetEditedArea` 가 바뀐 청크 둘레로 더 넓히는 칸 수입니다. 높이 질의는 셀의 두 샘플을, 노멀은 그 이웃 샘플을 읽는다. */
            static constexpr uint32          kEditedAreaMarginCells = 2;
            static constexpr StateFormatDesc kStateFormat{ "TERS" };
            /**
             * @brief 위치로 지형을 찾는 색인 층입니다(`findTerrainAt`). 지형 하나가 항목 하나이자 사용자 하나다 — 질의는 정적 함수라 읽는 쪽을 셀 수 없다.
             * @details 지형이 8 개보다 적으면 목록을 도는 편이 싸다. 언리얼 랜드스케이프도 섹션 좌표 → 컴포넌트 맵(`XYtoComponentMap`)으로 찾는다.
             */
            static constexpr SpatialGridLayerDesc kSpatialLayer{ "Terrain", WorldPlane::XZ, 8u };

            /** @brief 색인 항목의 반 크기입니다. 항목은 오너 자리(지형 모서리) 둘레 상자라 크기의 긴 변만큼 덮어야 지형 전체가 든다. */
            static float32 computeSpatialExtent( const float2& size ) { return MathUtil::max( MathUtil::max( size._x, size._y ), 0.0f ); }

            static const hashed_string& getLayerColorName( uint32 layerIndex )
            {
                static const hashed_string s_arrName[SurfaceLayerWeights::kLayerCount] = { hashed_string( "_layer0Color" ), hashed_string( "_layer1Color" ), hashed_string( "_layer2Color" ),
                                                                                           hashed_string( "_layer3Color" ), hashed_string( "_layer4Color" ), hashed_string( "_layer5Color" ),
                                                                                           hashed_string( "_layer6Color" ), hashed_string( "_layer7Color" ) };
                return s_arrName[layerIndex];
            }
            /** @brief 레이어 @p layerIndex 의 규칙 띠 칸(terrain.hlsl `_layer<N>Rule` — 경사 아래 · 위, 높이 아래 · 위)입니다. */
            static const hashed_string& getLayerRuleName( uint32 layerIndex )
            {
                static const hashed_string s_arrName[SurfaceLayerWeights::kLayerCount] = { hashed_string( "_layer0Rule" ), hashed_string( "_layer1Rule" ), hashed_string( "_layer2Rule" ),
                                                                                           hashed_string( "_layer3Rule" ), hashed_string( "_layer4Rule" ), hashed_string( "_layer5Rule" ),
                                                                                           hashed_string( "_layer6Rule" ), hashed_string( "_layer7Rule" ) };
                return s_arrName[layerIndex];
            }
            /** @brief 레이어 @p layerIndex 의 규칙 페이드 · 세기 · 반짝이 칸(terrain.hlsl `_layer<N>Params`)입니다. */
            static const hashed_string& getLayerParamsName( uint32 layerIndex )
            {
                static const hashed_string s_arrName[SurfaceLayerWeights::kLayerCount] = { hashed_string( "_layer0Params" ), hashed_string( "_layer1Params" ), hashed_string( "_layer2Params" ),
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
                {
                    key |= MathUtil::max( arrNeighborLOD[side], lod ) << ( 4u * ( side + 1u ) );
                }
                return key;
            }

            /**
             * @brief 지형 높이장을 내비메시 베이크 기하로 냅니다. 구멍 셀은 걷지 않는다(언리얼 `ALandscape` 의 내비 기하 · 유니티 NavMeshSurface 의 Terrain 모으기).
             * @details 지형은 메시 컴포넌트 · 강체가 아니라 인스턴스 배치로 그려 기하 모으기가 스스로는 모른다.
             */
            static void contributeNavGeometry( const Component& component, uint8 area, NavMeshGeometry& outGeometry )
            {
                /** @brief 높이장 모양의 사본입니다. 높이 편집이 샘플을 제자리에서 바꾸므로 워커가 컴포넌트의 것을 읽을 수 없다. */
                struct HeightfieldInput final : NavGeometryInput
                {
                    TerrainHeightfield _heightfield;
                    hashed_string      _ownerName;
                    uint8              _area{ 0 };

                    void addTo( NavMeshGeometry& inoutGeometry ) const override
                    {
                        const vector<uint8>& listHoleCell = _heightfield.getHoleCells();
                        const bool           bAdded       = inoutGeometry.addHeightfield( _heightfield.getHeightSamples().data(), _heightfield.getResolution(), _heightfield.getOrigin(),
                                                                                          _heightfield.getCellSize(), listHoleCell.empty() ? nullptr : listHoleCell.data(), _area );
                        if ( bAdded == false )
                            NavMeshGeometry::reportLeftOut( _ownerName.view(), "terrain heightfield" );
                    }
                };
                const TerrainHeightfield& heightfield = static_cast<const TerrainComponent&>( component ).getHeightfield();
                if ( heightfield.isValid() == false )
                    return;
                const shared_ptr<HeightfieldInput> input = make_shared<HeightfieldInput>();
                input->_heightfield.copyShape( heightfield );
                input->_ownerName = component.getOwnerName();
                input->_area      = area;
                outGeometry.queueInput( input );
            }
        };
    } // namespace

    /** @brief 다시 만들 청크 하나의 LOD 와 이웃 LOD 입니다(워커에 넘기는 값). */
    struct TerrainComponent::ChunkMeshRequest
    {
        uint32 _chunkIndex{ 0 };
        uint32 _key{ 0 }; ///< `makeChunkMeshKey( _lod, _arrNeighborLOD )`
        uint32 _lod{ 0 };
        uint32 _arrNeighborLOD[static_cast<uint32>( TerrainChunkSide::Count )]{};
    };

    /** @brief 워커가 지은 청크 하나의 메시입니다. */
    struct TerrainComponent::ChunkMeshBuild
    {
        shared_ptr<Mesh> _mesh{};
        uint32           _vertexCount{ 0 };
        float32          _boundsRadius{ 0.0f }; ///< 청크의 모든 샘플을 덮는 반지름(`TerrainChunkLayout::computeChunkBoundsRadius`). LOD 와 무관하다

        /**
         * @brief 요청 @p request 의 청크 메시를 짓습니다. 높이장과 청크 배치는 읽기만 합니다(워커 여럿이 나란히 부른다).
         * @details 탄젠트와 엔진 메시(범위 검사 · 바운드), 워커면 GPU 버퍼까지 여기서 짓는다. 게임 스레드에서 청크마다 지으면 그 비용이 씬 열기 · LOD 고리를 넘는 프레임에 몰린다.
         * @param geomorphLODDistance 0 보다 크면 정점에 지오모프 값을 쓴다(`TerrainMeshBuilder::applyGeomorph`)
         */
        static ChunkMeshBuild make( const TerrainHeightfield& heightfield, const TerrainChunkLayout& layout, float32 geomorphLODDistance, const ChunkMeshRequest& request )
        {
            const uint32       chunkX = layout.getChunkX( request._chunkIndex );
            const uint32       chunkZ = layout.getChunkZ( request._chunkIndex );
            vector<MeshVertex> listVertex; // 격자 점마다 하나
            vector<uint32>     listIndex;
            TerrainMeshBuilder::makeChunkVertices( heightfield, layout, chunkX, chunkZ, request._lod, request._arrNeighborLOD, listVertex, listIndex );
            // 지오모프 정점은 색 · 탄젠트 칸에 섞기 값을 담는다 - 탄젠트를 구하면 지운다.
            if ( geomorphLODDistance > 0.0f )
                TerrainMeshBuilder::applyGeomorph( heightfield, layout, chunkX, chunkZ, request._lod, geomorphLODDistance, listVertex );
            else
                MeshTangentBuilder::computeTangents( listVertex, listIndex );
            ChunkMeshBuild build;
            build._vertexCount  = static_cast<uint32>( listVertex.size() );
            build._boundsRadius = layout.computeChunkBoundsRadius( heightfield, chunkX, chunkZ ); // 샘플을 모두 훑는 일이라 메시와 함께 워커가 한다
            build._mesh         = Mesh::create( MeshCPUAccess::Keep );
            // 지오모프는 색 · 탄젠트 칸에 단위 벡터가 아닌 값(델타 · 청크 경계 · 지면 높이)을 싣는다 — 노멀 · 탄젠트를 줄이는 기본 형식에 넣지 않는다(언리얼 랜드스케이프 전용 vertex factory 자리).
            build._mesh->setVertexFormat( MeshVertexFormat::HighPrecision );
            (void)build._mesh->setGeometryWithTangents( std::move( listVertex ), std::move( listIndex ) ); // 번호는 방금 만든 정점 안이다
            MeshCache::initRHIOnWorker( *build._mesh );
            return build;
        }
    };

    /** @brief 프레임을 넘겨 짓는 청크 메시 묶음입니다. 높이장은 사본을 읽으므로 짓는 동안 편집 · 다시 읽기가 기다리지 않습니다. */
    struct TerrainComponent::LODBuild
    {
        struct Input
        {
            TerrainHeightfield       _heightfield{}; ///< 모양만 베낀 사본(`TerrainHeightfield::copyShape`). 바뀌지 않았으면 다음 넘김이 다시 쓴다
            TerrainChunkLayout       _layout{};
            vector<ChunkMeshRequest> _listRequest{};
            uint32                   _heightfieldGeneration{ 0 };
            float32                  _geomorphLODDistance{ 0.0f };

            /** @brief 사본이 지금 높이장과 같은 모양이면 true 입니다. 높이 · 구멍 · 해상도를 바꾸는 길은 모두 세대를 올리고, 원점 이동만 올리지 않는다. */
            bool isShapeOf( const TerrainHeightfield& heightfield, uint32 generation ) const
            {
                return _heightfield.isValid() && _heightfieldGeneration == generation && _heightfield.getOrigin() == heightfield.getOrigin();
            }
        };
        using Output = vector<ChunkMeshBuild>;

        SnapshotFrameJob<Input, Output> _job{ "TerrainLODBuild", &LODBuild::build };

        static void build( const Input& input, Output& outListBuild )
        {
            // 로드 뒤 첫 짓기는 모든 청크다. 나눈 몫도 Low 줄에 서서 프레임의 합류가 집지 않는다(`TaskSubsystem::parallelFor`).
            buildMeshes( input._heightfield, input._layout, input._geomorphLODDistance, input._listRequest, outListBuild );
        }

        /** @brief 요청마다 청크 메시를 워커에 나눠 짓습니다(그 자리 짓기와 워커에 맡긴 짓기가 같이 쓴다). 읽는 것은 높이장 · 배치 · 요청이고 쓰는 것은 제 칸의 결과뿐이다. */
        static void buildMeshes( const TerrainHeightfield& heightfield, const TerrainChunkLayout& layout, float32 geomorphLODDistance, const vector<ChunkMeshRequest>& listRequest, Output& outListBuild )
        {
            outListBuild.resize( listRequest.size() );
            EngineThreadAccess::parallelFor( span<ChunkMeshBuild>( outListBuild ), ParallelSchedule::serialBelow( TerrainComponentInternal::kParallelChunkMeshCount ),
                                             [&heightfield, &layout, geomorphLODDistance, &listRequest]( uint32 index, ChunkMeshBuild& outBuild )
            { outBuild = ChunkMeshBuild::make( heightfield, layout, geomorphLODDistance, listRequest[index] ); } );
        }
    };

    /**
     * @brief 높이장 · 레이어 가중치 파일을 읽어 월드 높이장까지 세우는 일입니다. 씬 로드는 등록 때 워커에 넘기고 `onPostLoad` 의 `reloadTerrain` 이 가져갑니다.
     * @details 그 사이 게임 스레드는 같은 씬의 다른 오브젝트를 등록한다. 넘기지 않은 다시 읽기는 같은 본문을 그 자리에서 부른다.
     */
    struct TerrainComponent::AssetRead
    {
        struct Input
        {
            string  _heightfieldPath{};
            string  _layerWeightsPath{};
            float3  _origin{};
            float2  _size{};
            float32 _heightMin{ 0.0f };
            float32 _heightMax{ 0.0f };

            bool isSameFiles( const Input& other ) const { return _heightfieldPath == other._heightfieldPath && _layerWeightsPath == other._layerWeightsPath; }
            bool isSamePlacement( const Input& other ) const { return _origin == other._origin && _size == other._size && _heightMin == other._heightMin && _heightMax == other._heightMax; }
        };
        struct Output
        {
            HeightfieldAsset      _heightfield{};
            LayerWeightsAsset     _layerWeights{};
            TerrainHeightfield    _placed{};         ///< 입력의 자리에 놓은 높이장(가중치 포함). 표본 해독 · 바이트 복사를 게임 스레드가 하지 않는다
            vector<vector<uint8>> _listSplatPlane{}; ///< 스플랫 텍스처마다의 RGBA8(`TerrainHeightfield::tryMakeFullSplatPlane`). 뽑지 못한 평면은 비어 있다
            bool                  _bHeightfieldRead{ false };
            bool                  _bPlaced{ false };
            bool                  _bLayerWeightsRead{ false };
        };

        SnapshotFrameJob<Input, Output> _job{ "TerrainAssetRead", &AssetRead::read };

        static void read( const Input& input, Output& outOutput )
        {
            outOutput._bHeightfieldRead = outOutput._heightfield.loadFromAsset( AssetID{ input._heightfieldPath } );
            if ( outOutput._bHeightfieldRead )
                outOutput._bPlaced = outOutput._placed.initialize( outOutput._heightfield, input._origin, input._size, input._heightMin, input._heightMax );
            if ( outOutput._bHeightfieldRead && input._layerWeightsPath.empty() == false )
                outOutput._bLayerWeightsRead = outOutput._layerWeights.loadFromAsset( AssetID{ input._layerWeightsPath } );
            if ( outOutput._bLayerWeightsRead == false )
                return;
            // 텍셀마다 레이어 넷씩 가르는 일이라 읽은 워커가 이어서 한다. 텍스처 만들기(`applySplatWeights`)는 게임 스레드가 한다.
            TerrainHeightfield& splat = outOutput._placed;
            splat.setSplat( outOutput._layerWeights._width, outOutput._layerWeights._height, outOutput._layerWeights._bytes );
            outOutput._listSplatPlane.resize( SurfaceLayerWeights::kPlaneCount );
            EngineThreadAccess::parallelFor( span<vector<uint8>>( outOutput._listSplatPlane ), ParallelSchedule::byCost(), [&splat]( uint32 plane, vector<uint8>& outBytes )
            { (void)splat.tryMakeFullSplatPlane( plane, outBytes ); } );
        }
    };

    TerrainComponent::TerrainComponent( GameObject& owner )
        : SceneComponent{ owner }
        , _heightfieldGeneration{ 0 }
        , _heightfield{}
        , _listBaseHeight{}
        , _heightOverlay{}
        , _layout{}
        , _listChunk{}
        , _listWantedLOD{}
        , _pLODBuild{}
        , _pAssetRead{}
        , _listChunkGeneration{}
        , _listChunkSplatRevision{}
        , _listStaleChunk{}
        , _material{}
        , _pPrimitiveRegistry{ nullptr }
        , _splatRevision{ 0 }
        , _bOriginDirty{ false }
        , _bHeightsWritten{ SW_FALSE }
        , _bHolesWritten{ SW_FALSE }
        , _bResolutionReplaced{ SW_FALSE }
        , _bLODPending{ SW_FALSE }
        , _bChunksBuilt{ SW_FALSE }
        , _bChunksRegistered{ SW_FALSE }
        , _loadedHeightfieldPath{}
        , _heightfieldSourceHash{ 0 }
        , _layerWeightsSourceHash{ 0 }
        , _spatialEntry{}
    {
    }

    TerrainComponent::~TerrainComponent()
    {
        releaseChunks();
        releaseCPUSplat();
    }

    void TerrainComponent::onRegister( GameObjectManager& manager )
    {
        SceneComponent::onRegister( manager );
        _pPrimitiveRegistry             = &manager.getPrimitiveRegistry();
        SceneSpatialGridSubsystem& grid = manager.getSubsystem<SceneSpatialGridSubsystem>();
        _spatialEntry                   = grid.add( TerrainComponentInternal::kSpatialLayer, *this, *this, TerrainComponentInternal::computeSpatialExtent( _size ) );
        grid.addLayerReader( TerrainComponentInternal::kSpatialLayer );
        if ( _heightfieldPath.empty() )
            return;
        if ( isPostLoadPending() == false )
        {
            (void)reloadTerrain(); // 실패는 안에서 알린다. 그리지 않을 뿐이다.
            return;
        }
        if ( CookJob::needsCallingThreadRead() )
            return; // 쿠킹은 읽은 파일을 이 스레드의 작업에 입력으로 적는다 — 워커에 넘기지 않고 `onPostLoad` 가 그 자리에서 읽는다
        // 로드한 지형은 `onPostLoad` 가 한 번 짓는다. 같은 씬의 나머지를 등록하는 동안 워커가 파일을 읽어 둔다.
        _pAssetRead = make_unique<AssetRead>();
        _pAssetRead->_job.launch( [this]( AssetRead::Input& outInput, AssetRead::Output& )
        {
            outInput = AssetRead::Input{ _heightfieldPath.path(), _layerWeightsPath.path(), getWorldPosition(), _size, _heightMin, _heightMax };
            return true;
        } );
    }

    void TerrainComponent::onUnregister( GameObjectManager& manager )
    {
        releaseChunks();
        _pLODBuild.reset();
        _pAssetRead.reset();
        _material.release();
        releaseCPUSplat();
        _pPrimitiveRegistry             = nullptr;
        SceneSpatialGridSubsystem& grid = manager.getSubsystem<SceneSpatialGridSubsystem>();
        grid.remove( _spatialEntry );
        grid.removeLayerReader( TerrainComponentInternal::kSpatialLayer );
        SceneComponent::onUnregister( manager );
    }

    void TerrainComponent::onPostLoad()
    {
        SceneComponent::onPostLoad();
        (void)reloadTerrain(); // 경로가 없으면 지형 없이 남고, 읽기 실패는 HeightfieldAsset 가 오류로 남긴다
    }

    void TerrainComponent::onPropertyChanged( PropertyName propertyName )
    {
        SceneComponent::onPropertyChanged( propertyName );
        // 패스 · 레이어 값은 지금 청크에 바로 싣는다. 같은 에셋의 다시 읽기는 청크를 그대로 둔다.
        for ( Chunk& chunk : _listChunk )
        {
            if ( chunk._batch != nullptr )
                chunk._batch->setOwnerComponent( this, _renderFlags );
        }
        // 켜고 끄기는 기하를 바꾸지 않는다. 청크를 다시 만들지 않고 빌더가 다시 확인하게만 한다.
        if ( propertyName == getActivePropertyName() )
        {
            markChunksDirty();
            return;
        }
        // 그리기 깃발은 위에서 실었다. LOD 거리는 `updateLODs` 가 틱마다 읽는다(지오모프는 메시가 거리를 담아 다시 만든다).
        const bool bLODOnly = propertyName == SW_PROPERTY_NAME( TerrainComponent, _lodDistance ) && _bGeomorph == SW_FALSE;
        if ( propertyName == SW_PROPERTY_NAME( TerrainComponent, _renderFlags ) || bLODOnly )
            return;
        // 머티리얼 값에만 닿는 칸은 지형을 다시 읽지 않는다.
        const bool bDetailValue  = propertyName == SW_PROPERTY_NAME( TerrainComponent, _detailTiling ) || propertyName == SW_PROPERTY_NAME( TerrainComponent, _heightBlendDepth );
        const bool bWeatherValue = propertyName == SW_PROPERTY_NAME( TerrainComponent, _puddleScale ) || propertyName == SW_PROPERTY_NAME( TerrainComponent, _sparkleDensity ) ||
                                   propertyName == SW_PROPERTY_NAME( TerrainComponent, _snowSparkle );
        if ( bDetailValue || bWeatherValue )
        {
            writeMaterialParameters();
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
        // 원점이 실제로 옮겨 갔을 때만 다시 읽는다. 로드 직후 첫 월드 갱신은 같은 자리를 알린다(지형 전체를 다시 읽으면 water_play Debug 600 ms).
        if ( _heightfield.isValid() && getWorldPosition() != _heightfield.getOrigin() )
            _bOriginDirty.store( true, std::memory_order_relaxed );
    }

    void TerrainComponent::onWorldOriginShifted( const float3& /*delta*/ )
    {
        if ( _heightfield.isValid() == false )
            return;
        _bOriginDirty.store( false, std::memory_order_relaxed ); // 다시 읽지 않는다 — 모양은 그대로고 자리만 옮는다
        _heightfield.setOrigin( getWorldPosition() );            // 루트는 이미 옮겨졌다
        for ( uint32 chunkIndex = 0; chunkIndex < _listChunk.size(); ++chunkIndex )
        {
            const float3 translation = _layout.computeChunkTranslation( _heightfield, _layout.getChunkX( chunkIndex ), _layout.getChunkZ( chunkIndex ) );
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
        if ( tryFinishLODBuild() == false || _listChunk.empty() )
            return;
        if ( chooseSceneViewLODs() == false )
            return;
        if ( FrameJob::isBackgroundAvailable() == false )
        {
            (void)applyWantedLODs();
            return;
        }
        vector<ChunkMeshRequest> listRequest;
        collectWantedBuilds( listRequest );
        if ( listRequest.empty() )
        {
            (void)applyWantedLODs();
            return;
        }
        // 여기서 넘기면 틱 태스크의 자식이 되어 프레임이 기다린다.
        context.deferPostTickOnComponent( *this, []( TerrainComponent& terrain )
        { terrain.launchLODBuild(); } );
    }

    void TerrainComponent::rebuildStaleChunkMeshes()
    {
        if ( _listStaleChunk.empty() )
            return;
        const GameObjectManager* const pManager = findManager();
        const EngineConfig* const      pConfig  = pManager != nullptr ? ISubsystemLocator::findSubsystemFrom<EngineConfig>( pManager->getSceneEngineSubsystems()._pEngineSubsystems ) : nullptr;
        if ( pConfig == nullptr )
        {
            SW_LOG_ERROR_ONCE_ID( "Terrain.NoRebuildBudget", "Terrain: the scene has no EngineConfig (_terrain._maxChunkMeshRebuildsPerFrame) - the written chunks keep their old mesh" );
            return;
        }
        (void)rebuildStaleChunkMeshes( FrameCountLimit::fromCount( pConfig->_terrain._maxChunkMeshRebuildsPerFrame ).getMaxCount() );
    }

    uint32 TerrainComponent::rebuildStaleChunkMeshes( uint32 maxCount )
    {
        SW_PROFILE_SCOPE( "Terrain.rebuildStaleChunks" ); // 틱 워커에서도 돌아 `GT.` 을 붙이지 않는다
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

    bool TerrainComponent::tryComputeStreamingBounds( AABB& outBox ) const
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
        // 같은 에셋을 다시 읽으면 저장하지 않은 편집을 넘긴다(헤더 설명). 다시 읽은 크기가 맞지 않으면 상태 코덱이 알리고 디스크 값으로 둔다.
        vector<uint8> listCarriedEdit;
        const bool    bCarryEdits = hasWrittenEdits() && _heightfieldPath == _loadedHeightfieldPath;
        if ( bCarryEdits && StateIO::writeBytes( *this, listCarriedEdit ) == false )
        {
            SW_LOG_ERROR_ID( "TerrainComponent.CarryEditsWriteFailed", "Terrain '%#': could not write the unsaved edits - the heightfield is not reloaded so the edits are kept", getOwnerName().c_str() );
            return false; // 다시 읽으면 저장하지 않은 편집을 잃는다 — 읽지 않고 지금 상태를 둔다
        }
        const bool bLoaded = reloadTerrain();
        if ( bLoaded && listCarriedEdit.empty() == false )
            ComponentStateCodec::restoreComponent( *this, std::move( listCarriedEdit ) );
        return bLoaded;
    }

    bool TerrainComponent::reloadTerrain()
    {
        SW_PROFILE_SCOPE( "GT.Terrain.reload" );
        const bool bWasShown = _bChunksRegistered == SW_TRUE;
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
        GameObjectManager* pManager = findMutableManager();
        if ( pManager != nullptr && _spatialEntry.isValid() ) // 크기가 바뀌면 프로퍼티 변경이 이 길로 다시 읽는다
            pManager->getSubsystem<SceneSpatialGridSubsystem>().setExtent( _spatialEntry, TerrainComponentInternal::computeSpatialExtent( _size ) );
        if ( _heightfieldPath.empty() )
            return false;

        const unique_ptr<AssetRead> pReadAhead = std::move( _pAssetRead );
        const AssetRead::Input      input{ _heightfieldPath.path(), _layerWeightsPath.path(), getWorldPosition(), _size, _heightMin, _heightMax };
        AssetRead::Output           read;
        bool                        bPlacedHere = true; // 읽는 사이 자리가 옮겨지지 않았다
        {
            SW_PROFILE_SCOPE( "GT.Terrain.reload.read" ); // 워커를 기다린 시간이거나(로드) 그 자리에서 읽은 시간이다(편집)
            const bool bSameFiles = pReadAhead != nullptr && pReadAhead->_job.getInput().isSameFiles( input );
            if ( bSameFiles && pReadAhead->_job.tryTake( read ) )
                bPlacedHere = pReadAhead->_job.getInput().isSamePlacement( input );
            else
                AssetRead::read( input, read );
        }
        const HeightfieldAsset& data = read._heightfield;
        _loadedHeightfieldPath       = _heightfieldPath.path();
        _heightfieldSourceHash       = 0;
        if ( read._bHeightfieldRead == false )
            return false;
        _heightfieldSourceHash = data._sourceHash;
        _heightfield           = std::move( read._placed );
        const bool bPlaced     = bPlacedHere ? read._bPlaced : _heightfield.initialize( data, input._origin, input._size, input._heightMin, input._heightMax );
        if ( bPlaced == false )
            return false;
        // 에셋이 원본이다. 덮개(개발 구성)가 남아 있을 때만 원본 사본을 두고 다시 덮는다. 덮개가 없으면 높이장이 곧 원본이라 사본이 없다(배포는 늘 그렇다).
        composeAllBeforeChunks( _heightfield.getHeightSamples() );
        applyLayerRules();
        if ( TerrainMeshBuilder::tryMakeLayout( data._resolution, _chunkCells, _layout ) == false )
        {
            SW_LOG_ERROR_ID( "TerrainComponent.TerrainChunkSizeMust", "Terrain '%#': chunk size %# must be a power of two dividing resolution - 1 (%#)", _heightfieldPath.c_str(), _chunkCells, data._resolution - 1 );
            _heightfield.shutdown();
            return false;
        }
        if ( applySplatWeights( read._bLayerWeightsRead ? &read._layerWeights : nullptr, read._listSplatPlane ) == false )
        {
            _heightfield.shutdown();
            return false;
        }
        createMaterial();
        // 높이장은 여기까지 그 자리에서 세운다 - 콜라이더 · 내비 · 식생 · 높이 질의가 같은 프레임에 읽는다. 그리기만 하는 청크 메시는 로드라면 뒤로 넘긴다.
        createChunks( bWasShown == false );
        _listChunkGeneration.assign( _layout.getChunkCount(), _heightfieldGeneration );
        _listChunkSplatRevision.assign( _layout.getChunkCount(), 0u );
        return true;
    }

    bool TerrainComponent::writeHeights( const vector<float32>& listHeight, const TerrainSampleRect& rect )
    {
        // 덮개가 없으면 원본이 곧 그려진 높이다(합치기 · 원본 사본 비용 0).
        const vector<float32>& listComposed = applyHeightOverlay( listHeight, rect );
        if ( writeComposedHeights( listComposed, rect ) == false )
            return false;
        _bHeightsWritten = true;
        if ( _listBaseHeight.empty() )
            return true;
        for ( uint32 sampleZ = rect._minZ; sampleZ <= rect._maxZ; ++sampleZ )
        {
            const size_t rowStart = static_cast<size_t>( sampleZ ) * _heightfield.getResolution();
            std::copy( listHeight.begin() + static_cast<ptrdiff_t>( rowStart + rect._minX ), listHeight.begin() + static_cast<ptrdiff_t>( rowStart + rect._maxX + 1 ),
                       _listBaseHeight.begin() + static_cast<ptrdiff_t>( rowStart + rect._minX ) );
        }
        return true;
    }

    const vector<float32>& TerrainComponent::applyHeightOverlay( const vector<float32>& listBase, const TerrainSampleRect& rect )
    {
        return _heightOverlay != nullptr ? _heightOverlay->compose( listBase, _heightfield.getResolution(), rect ) : listBase;
    }

    void TerrainComponent::composeAllBeforeChunks( const vector<float32>& listBase )
    {
        _listBaseHeight.clear();
        if ( _heightOverlay == nullptr || _heightfield.isValid() == false )
            return;
        _listBaseHeight             = listBase; // 인자가 높이장 자신일 수 있어 먼저 복사한다
        const TerrainSampleRect all = TerrainSampleRect::whole( _heightfield.getResolution(), _heightfield.getResolution() );
        (void)_heightfield.writeHeightSamples( applyHeightOverlay( _listBaseHeight, all ), all ); // 크기는 원본과 같다 — 레이어는 크기가 맞을 때만 덮인다
    }

    void TerrainComponent::setHeightOverlay( unique_ptr<TerrainHeightOverlay> pOverlay )
    {
        if ( _heightOverlay == nullptr && pOverlay != nullptr )
            _listBaseHeight = _heightfield.getHeightSamples(); // 덮개가 없는 동안은 높이장이 곧 원본이다
        else if ( pOverlay == nullptr )
            _listBaseHeight.clear();
        _heightOverlay = std::move( pOverlay );
    }

    bool TerrainComponent::composeHeights( const TerrainSampleRect& rect )
    {
        const vector<float32>& listComposed = applyHeightOverlay( getBaseHeights(), rect );
        if ( _listChunk.empty() == false )
            return writeComposedHeights( listComposed, rect );
        return _heightfield.writeHeightSamples( listComposed, rect ); // 등록 전이면 청크가 없다. 높이장만 고치고 등록이 청크를 짓는다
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
        SW_PROFILE_SCOPE( "GT.Terrain.edit" );
        ++_heightfieldGeneration;
        for ( uint32 chunkZ = generationChunks._minZ; chunkZ <= generationChunks._maxZ; ++chunkZ )
        {
            for ( uint32 chunkX = generationChunks._minX; chunkX <= generationChunks._maxX; ++chunkX )
            {
                _listChunkGeneration[_layout.toChunkIndex( chunkX, chunkZ )] = _heightfieldGeneration;
            }
        }
        for ( uint32 chunkZ = meshChunks._minZ; chunkZ <= meshChunks._maxZ; ++chunkZ )
        {
            for ( uint32 chunkX = meshChunks._minX; chunkX <= meshChunks._maxX; ++chunkX )
            {
                const uint32 chunkIndex = _layout.toChunkIndex( chunkX, chunkZ );
                Chunk&       chunk      = _listChunk[chunkIndex];
                chunk._batch->setLocalBoundsRadius( 0, _layout.computeChunkBoundsRadius( _heightfield, chunkX, chunkZ ) );
                if ( chunk._bMeshStale == false )
                    _listStaleChunk.push_back( chunkIndex );
                chunk._bMeshStale = true;
                for ( ChunkMeshCacheEntry& cached : chunk._arrCachedMesh )
                {
                    cached = ChunkMeshCacheEntry{}; // 옛 높이로 만든 메시다
                }
            }
        }
        // 큰 사각형은 청크 메시를 프레임마다 나눠 다시 만든다(남은 것은 틱이 이어서). 브러시 한 번(청크 넷 이하)은 바로 끝난다.
        rebuildStaleChunkMeshes();
        invalidateNavigation( sampleRect );
    }

    void TerrainComponent::invalidateNavigation( const TerrainSampleRect& sampleRect )
    {
        SW_PROFILE_SCOPE( "GT.Terrain.edit.navigation" );
        // 내비메시는 바뀐 자리의 타일만 워커가 다시 베이크한다(타일은 XZ 로 고르므로 높이는 범위 전체로 둔다).
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        const float3 low  = _heightfield.getSamplePosition( sampleRect._minX, sampleRect._minZ );
        const float3 high = _heightfield.getSamplePosition( sampleRect._maxX, sampleRect._maxZ );
        const AABB   box{
            float3{ low._x, _heightfield.getOrigin()._y + _heightMin,  low._z},
            float3{high._x, _heightfield.getOrigin()._y + _heightMax, high._z}
        };
        pManager->getSubsystem<SceneNavigationSubsystem>().invalidateArea( box, true );
    }

    bool TerrainComponent::isResolutionUsable( uint32 resolution ) const
    {
        TerrainChunkLayout layout{};
        return resolution >= 2 && TerrainMeshBuilder::tryMakeLayout( resolution, _chunkCells, layout );
    }

    bool TerrainComponent::replaceHeightfield( uint32 resolution, const vector<float32>& listHeight, const vector<uint8>& listHole )
    {
        TerrainChunkLayout layout{};
        const bool         bLayoutFits = resolution >= 2 && TerrainMeshBuilder::tryMakeLayout( resolution, _chunkCells, layout );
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
        composeAllBeforeChunks( listHeight ); // 크기가 다른 레이어는 덮이지 않는다 — 낸 쪽이 새 크기로 다시 넣는다
        ++_heightfieldGeneration;
        createChunks( false );
        _listChunkGeneration.assign( _layout.getChunkCount(), _heightfieldGeneration );
        // 청크 배치가 바뀌었다 — 스플랫으로 만든 것도 모든 청크가 바뀐 것으로 친다(`tryGetEditedArea`).
        _listChunkSplatRevision.assign( _layout.getChunkCount(), _splatRevision );
        invalidateNavigation( TerrainSampleRect::whole( resolution, resolution ) );
        return true;
    }

    bool TerrainComponent::resampleHeightfield( uint32 resolution )
    {
        const uint32 current = _heightfield.getResolution();
        if ( _heightfield.isValid() == false || resolution == current )
            return false;
        vector<float32> listHeight;
        vector<uint8>   listHole;
        if ( TerrainHeightfield::resampleHeights( getBaseHeights(), current, resolution, listHeight ) == false ||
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
        TextureCache& textures = engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<TextureCache>();
        const uint32  width    = rect._maxX - rect._minX + 1;
        const uint32  height   = rect._maxZ - rect._minZ + 1;
        for ( uint32 plane = 0; plane < SurfaceLayerWeights::kPlaneCount; ++plane )
        {
            vector<uint8> rgbaBytes;
            const bool    bPlaneMade = _heightfield.tryMakeSplatPlane( plane, rect, rgbaBytes );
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
                _listChunkSplatRevision[_layout.toChunkIndex( chunkX, chunkZ )] = _splatRevision;
            }
        }
    }

    bool TerrainComponent::tryGetEditedArea( uint32 sinceGeneration, uint32 sinceSplatRevision, float2& outMin, float2& outMax ) const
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
                chunkRect.include( _layout.getChunkX( chunkIndex ), _layout.getChunkZ( chunkIndex ) );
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
            if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() )
                engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<TextureCache>().releaseCPUTexture( path );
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
        uint32                 resolution  = _heightfield.getResolution();
        bool                   bResized    = _bResolutionReplaced;
        const vector<float32>& listBase    = getBaseHeights(); // 원본만 싣는다. 레이어는 낸 쪽이 다시 넣는다
        uint32                 sampleCount = static_cast<uint32>( listBase.size() );
        uint64                 sourceHash  = _heightfieldSourceHash;
        io.value( sourceHash );
        io.value( resolution );
        io.value( bResized );
        io.value( sampleCount );
        Archive& archive = io.getArchive(); // 높이는 개수 뒤 날 float 바이트다(유한 값만 읽는다) — 칸 함수가 없는 코덱이다
        if ( io.isWriting() )
        {
            archive.writeBytes( listBase.data(), listBase.size() * sizeof( float32 ) );
            return true;
        }
        // 크기를 먼저 비교해 맞지 않는 수로 버퍼를 잡지 않는다. 해상도가 달라도 되는 것은 크기를 바꾼 편집(`replaceHeightfield`)뿐이다.
        // 디스크 에셋을 다른 해상도로 다시 가져왔으면 낡은 편집이 그것을 덮지 않는다.
        const uint32    current    = _heightfield.getResolution();
        const bool      bSameSize  = resolution == current;
        const bool      bSizeKnown = bSameSize || ( bResized && isResolutionUsable( resolution ) );
        const bool      bFits      = io.isOk() && bSizeKnown && static_cast<uint64>( sampleCount ) == static_cast<uint64>( resolution ) * resolution &&
                                     archive.hasBytesAvailable( static_cast<uint64>( sampleCount ) * sizeof( float32 ) );
        vector<float32> listHeight( bFits ? sampleCount : 0u ); // 위 bFits 가 남은 바이트로 걸렀다
        if ( bFits )
            archive.readFiniteFloats( listHeight.data(), sampleCount ); // NaN 높이는 물리 · 렌더 어디서도 걸러지지 않는다
        const bool bRead    = bFits && io.isOk();
        bool       bWritten = false;
        if ( bRead && bSameSize )
        {
            bWritten = writeHeights( listHeight, TerrainSampleRect::whole( resolution, resolution ) );
        }
        else if ( bRead )
        {
            vector<uint8> listHole;
            bWritten = TerrainHeightfield::resampleHoles( _heightfield.getHoleCells(), current, resolution, listHole ) && replaceHeightfield( resolution, listHeight, listHole );
        }
        if ( bWritten )
        {
            _heightfieldSourceHash = sourceHash;
            return true;
        }
        SW_LOG_WARNING_ID( "TerrainComponent.TerrainUnsavedHeightEdits", "Terrain '%#': unsaved height edits (%#x%#) do not fit the reloaded heightfield - keeping the asset values", _heightfieldPath.c_str(), resolution, resolution );
        io.fail();
        return false;
    }

    bool TerrainComponent::serializeHoleEdits( StateIO& io )
    {
        uint32        resolution = _heightfield.getResolution();
        vector<uint8> listHole   = _heightfield.getHoleCells(); // 비었으면 구멍 없음
        uint64        sourceHash = _heightfieldSourceHash;
        io.value( sourceHash );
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
            vector<uint8> listAll = listHole.empty() ? vector<uint8>( static_cast<size_t>( cells ) * cells, 0u ) : std::move( listHole );
            bWritten              = writeHoles( listAll, TerrainSampleRect::whole( cells, cells ) );
        }
        if ( bWritten )
        {
            _heightfieldSourceHash = sourceHash;
            return true;
        }
        SW_LOG_WARNING_ID( "TerrainComponent.TerrainUnsavedHoleEdits", "Terrain '%#': unsaved hole edits (%#x%#) do not fit the reloaded heightfield - keeping the asset values", _heightfieldPath.c_str(), resolution, resolution );
        io.fail();
        return false;
    }

    void TerrainComponent::serializeSplatEdits( StateIO& io )
    {
        uint32        width      = _heightfield.getSplatWidth();
        uint32        height     = _heightfield.getSplatHeight();
        vector<uint8> splatBytes = _heightfield.getSplatBytes();
        uint64        sourceHash = _layerWeightsSourceHash;
        io.value( sourceHash );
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
        if ( writeLayerWeights( listWeight, TerrainSampleRect::whole( width, height ) ) )
            _layerWeightsSourceHash = sourceHash;
        else
            SW_LOG_WARNING_ID( "TerrainComponent.TerrainCouldNotWrite", "Terrain '%#': could not write back the unsaved splat edits", _heightfieldPath.c_str() );
    }

    SW_COMPONENT_STATE_CODEC( TerrainComponent )

    bool TerrainComponent::applySplatWeights( const LayerWeightsAsset* pData, vector<vector<uint8>>& inoutListSplatPlane )
    {
        SW_PROFILE_SCOPE( "GT.Terrain.reload.splat" );
        _layerWeightsSourceHash = 0;
        // 경로가 비었으면 이 지형은 레이어를 칠하지 않는다(데이터가 정한 것이다). 정한 가중치를 읽지 못하면 레이어 0 으로 두지 않고 지형을 읽지 않는다.
        if ( _layerWeightsPath.empty() )
            return true;
        if ( pData == nullptr )
        {
            SW_LOG_ERROR_ID( "TerrainComponent.TerrainLayerWeightsDid", "Terrain '%#': layer weights '%#' did not load - the terrain is not loaded (expected a %# asset)", _heightfieldPath.c_str(), _layerWeightsPath.c_str(),
                             string( LayerWeightsAsset::kExtension ).c_str() );
            return false;
        }
        const LayerWeightsAsset& data = *pData;
        _layerWeightsSourceHash       = data._sourceHash; // CPU 가중치는 높이장이 이미 들고 왔다(`AssetRead::read`)
        // 그리는 호스트는 이 바이트로 자기 GPU 텍스처를 만든다(칠하기도 이 텍스처를 고친다). 엔진 서비스가 없으면(CPU 테스트) CPU 값만 둔다.
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() == false )
            return true;
        // RGBA8 한 장에 레이어 넷이다 - 평면마다 텍스처 하나를 만든다. 뽑지 못한 평면은 비어 있어 텍스처 만들기가 거절한다.
        TextureCache& textures = engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<TextureCache>();
        for ( uint32 plane = 0; plane < SurfaceLayerWeights::kPlaneCount; ++plane )
        {
            string     path  = textures.makeUniqueCPUTexturePath( "terrain/splat" );
            const bool bMade = textures.createCPUTexture( path, data._width, data._height, std::move( inoutListSplatPlane[plane] ) );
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

    void TerrainComponent::createMaterial()
    {
        SW_PROFILE_SCOPE( "GT.Terrain.createMaterial" ); // 머티리얼과 텍스처 읽기는 캐시의 일이다. 다시 읽기 안의 몫을 가른다
        // 필수 칸이라 비면 읽기 · 플레이 시작이 이미 오류를 남겼다 - 엔진 기본 머티리얼로 대신하지 않는다.
        if ( _material.acquire( _materialPath.path() ) == false )
            return;
        writeMaterialParameters();
    }

    void TerrainComponent::writeMaterialParameters()
    {
        using Internal = TerrainComponentInternal;
        // 없는 레이어(목록보다 뒤)는 색 흰색 · 디테일 0 · 나머지 기본 레이어 값이다 — 가중치가 0 이라 그림에 닿지 않지만 칸은 정의된 값으로 채운다.
        const TerrainLayer defaultLayer{};
        float32            arrDetail[SurfaceLayerWeights::kLayerCount]{};
        float32            arrTriplanar[SurfaceLayerWeights::kLayerCount]{};
        float32            arrRoughness[SurfaceLayerWeights::kLayerCount]{};
        float32            arrPorosity[SurfaceLayerWeights::kLayerCount]{};
        float32            arrWetness[SurfaceLayerWeights::kLayerCount]{};
        for ( uint32 layerIndex = 0; layerIndex < SurfaceLayerWeights::kLayerCount; ++layerIndex )
        {
            const bool              bListed = layerIndex < _listLayer.size();
            const TerrainLayer&     layer   = bListed ? _listLayer[layerIndex] : defaultLayer;
            const TerrainLayerRule& rule    = layer._rule;
            _material.setVector( Internal::getLayerColorName( layerIndex ), layer._color.toLinear() );
            _material.setVector( Internal::getLayerRuleName( layerIndex ), float4{ rule._slopeMin.radians(), rule._slopeMax.radians(), rule._altitudeRange._x, rule._altitudeRange._y } );
            _material.setVector( Internal::getLayerParamsName( layerIndex ), float4{ rule._slopeFade.radians(), rule._altitudeFade, rule._strength, layer._sparkle } );
            arrDetail[layerIndex]    = bListed ? layer._detailStrength : 0.0f;
            arrTriplanar[layerIndex] = layer._bTriplanar ? 1.0f : 0.0f;
            arrRoughness[layerIndex] = layer._roughness;
            arrPorosity[layerIndex]  = layer._porosity;
            arrWetness[layerIndex]   = layer._wetness;
        }
        // 레이어 넷마다 벡터 하나 - 평면 0 은 레이어 0..3 (이름 끝 숫자 없음), 평면 1 은 레이어 4..7 (이름 끝 1).
        const auto setPlanes = [this]( const utf8* pPlane0, const utf8* pPlane1, const float32( &arrValue )[SurfaceLayerWeights::kLayerCount] )
        {
            _material.setVector( hashed_string( pPlane0 ), float4{ arrValue[0], arrValue[1], arrValue[2], arrValue[3] } );
            _material.setVector( hashed_string( pPlane1 ), float4{ arrValue[4], arrValue[5], arrValue[6], arrValue[7] } );
        };
        setPlanes( "_layerDetail", "_layerDetail1", arrDetail );
        setPlanes( "_layerTriplanar", "_layerTriplanar1", arrTriplanar );
        setPlanes( "_layerRoughness", "_layerRoughness1", arrRoughness );
        setPlanes( "_layerPorosity", "_layerPorosity1", arrPorosity );
        setPlanes( "_layerWetness", "_layerWetness1", arrWetness );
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
        _listWantedLOD.clear(); // 짓는 중이던 LOD 메시는 `tryFinishLODBuild` 가 버린다
        _bLODPending       = SW_FALSE;
        _bChunksBuilt      = SW_FALSE;
        _bChunksRegistered = SW_FALSE;
    }

    void TerrainComponent::createChunks( bool bDeferMeshes )
    {
        SW_PROFILE_SCOPE( "GT.Terrain.reload.chunks" );
        releaseChunks();
        const uint32 chunkCount = _layout.getChunkCount();
        _listChunk.resize( chunkCount );
        vector<uint32> listAllChunk( chunkCount );
        // 그리지 않는 자리라 빈 메시 하나를 모든 청크가 함께 든다. 지은 메시로 바꿔 건 뒤에야 레지스트리에 오른다(`registerBuiltChunks`).
        const shared_ptr<Mesh> placeholder = Mesh::create( MeshCPUAccess::Keep );
        placeholder->setVertexFormat( MeshVertexFormat::HighPrecision ); // 청크 메시와 같은 형식(`ChunkMeshBuild::make`)
        for ( uint32 chunkIndex = 0; chunkIndex < chunkCount; ++chunkIndex )
        {
            const uint32 chunkX = _layout.getChunkX( chunkIndex );
            const uint32 chunkZ = _layout.getChunkZ( chunkIndex );
            Chunk&       chunk  = _listChunk[chunkIndex];
            // 시점을 모르는 동안은 가장 거친 메시로 둔다. LOD 0 으로 지으면 첫 틱이 먼 청크를 버리고 다시 짓는다.
            chunk._lod = _layout._maxLOD;
            for ( uint32& neighborLOD : chunk._arrNeighborLOD )
            {
                neighborLOD = _layout._maxLOD;
            }
            chunk._batch = sw::make_unique<MeshInstanceBatch>( placeholder, _material.getMaterial(), _material.getInstance(), 1u, ProcessorType::CPU );
            chunk._batch->setOwnerComponent( this, _renderFlags );
            chunk._batch->setWorld( 0, float4x4::makeTranslation( _layout.computeChunkTranslation( _heightfield, chunkX, chunkZ ) ) );
            listAllChunk[chunkIndex] = chunkIndex;
        }
        _bLODPending = SW_TRUE;
        // 첫 LOD 고르기가 볼 메시를 바로 백그라운드로 짓는다. 거친 메시를 여기서 지으면 한 번도 그리지 않고 버린다.
        if ( bDeferMeshes && FrameJob::isBackgroundAvailable() )
            return;
        rebuildChunkMeshes( listAllChunk );
        _bChunksBuilt = SW_TRUE;
        registerBuiltChunks();
    }

    void TerrainComponent::registerBuiltChunks()
    {
        // 메시를 모두 채운 뒤에 등록한다 — 빈 메시 배치가 레지스트리에 한 번도 보이지 않는다.
        const bool bAwaitingRegistration = _bChunksBuilt == SW_TRUE && _bChunksRegistered == SW_FALSE;
        if ( bAwaitingRegistration == false || _pPrimitiveRegistry == nullptr )
            return;
        for ( Chunk& chunk : _listChunk )
        {
            _pPrimitiveRegistry->addInstanceBatch( chunk._batch.get() );
        }
        _bChunksRegistered = SW_TRUE;
    }

    void TerrainComponent::rebuildChunkMeshes( const vector<uint32>& listChunkIndex )
    {
        using Internal = TerrainComponentInternal;
        // 들고 있던 메시가 맞으면 그것을 앞으로 옮겨 쓰고, 나머지만 만든다. 낡은(높이를 쓴) 청크는 캐시를 이미 비웠다.
        vector<ChunkMeshRequest> listRequest;
        for ( const uint32 chunkIndex : listChunkIndex )
        {
            Chunk&       chunk = _listChunk[chunkIndex];
            const uint32 key   = Internal::makeChunkMeshKey( chunk._lod, chunk._arrNeighborLOD );
            const uint32 slot  = findCachedMesh( chunk, key );
            if ( slot < kChunkMeshCacheCount )
            {
                showCachedMesh( chunk, slot );
                continue;
            }
            ChunkMeshRequest request{};
            request._chunkIndex = chunkIndex;
            request._key        = key;
            request._lod        = chunk._lod;
            std::copy( std::begin( chunk._arrNeighborLOD ), std::end( chunk._arrNeighborLOD ), std::begin( request._arrNeighborLOD ) );
            listRequest.push_back( request );
        }
        if ( listRequest.empty() )
            return;

        vector<ChunkMeshBuild> listBuild;
        LODBuild::buildMeshes( _heightfield, _layout, getGeomorphLODDistance(), listRequest, listBuild );
        // 배치 교체는 레지스트리 더티 표시를 건드리므로 이 스레드에서 한다.
        for ( size_t index = 0; index < listRequest.size(); ++index )
        {
            Chunk& chunk = _listChunk[listRequest[index]._chunkIndex];
            storeChunkMesh( chunk, listRequest[index]._key, listBuild[index] );
            showCachedMesh( chunk, 0 );
        }
    }

    uint32 TerrainComponent::findCachedMesh( const Chunk& chunk, uint32 key )
    {
        for ( uint32 slot = 0; slot < kChunkMeshCacheCount && chunk._bMeshStale == false; ++slot )
        {
            if ( chunk._arrCachedMesh[slot]._mesh != nullptr && chunk._arrCachedMesh[slot]._key == key )
                return slot;
        }
        return kChunkMeshCacheCount;
    }

    void TerrainComponent::storeChunkMesh( Chunk& chunk, uint32 key, const ChunkMeshBuild& build )
    {
        _chunkMeshBuildCount.add( 1 );
        chunk._bMeshStale = false;
        std::rotate( chunk._arrCachedMesh, chunk._arrCachedMesh + kChunkMeshCacheCount - 1, chunk._arrCachedMesh + kChunkMeshCacheCount );
        chunk._arrCachedMesh[0] = ChunkMeshCacheEntry{ build._mesh, key, build._vertexCount };
        chunk._batch->setLocalBoundsRadius( 0, build._boundsRadius );
    }

    void TerrainComponent::showCachedMesh( Chunk& chunk, uint32 slot )
    {
        std::rotate( chunk._arrCachedMesh, chunk._arrCachedMesh + slot, chunk._arrCachedMesh + slot + 1 );
        chunk._vertexCount = chunk._arrCachedMesh[0]._vertexCount;
        chunk._batch->setMesh( chunk._arrCachedMesh[0]._mesh );
    }

    void TerrainComponent::fillNeighborLODs( uint32 chunkX, uint32 chunkZ, const vector<uint32>& listLOD, uint32 ( &outArrLOD )[4] ) const
    {
        const uint32 ownLOD                                       = listLOD[_layout.toChunkIndex( chunkX, chunkZ )];
        outArrLOD[static_cast<uint32>( TerrainChunkSide::West )]  = chunkX > 0 ? listLOD[_layout.toChunkIndex( chunkX - 1, chunkZ )] : ownLOD;
        outArrLOD[static_cast<uint32>( TerrainChunkSide::East )]  = chunkX + 1 < _layout._chunkCountX ? listLOD[_layout.toChunkIndex( chunkX + 1, chunkZ )] : ownLOD;
        outArrLOD[static_cast<uint32>( TerrainChunkSide::South )] = chunkZ > 0 ? listLOD[_layout.toChunkIndex( chunkX, chunkZ - 1 )] : ownLOD;
        outArrLOD[static_cast<uint32>( TerrainChunkSide::North )] = chunkZ + 1 < _layout._chunkCountZ ? listLOD[_layout.toChunkIndex( chunkX, chunkZ + 1 )] : ownLOD;
    }

    uint32 TerrainComponent::updateLODs( const float3& viewPosition, bool bKeepHysteresis )
    {
        chooseWantedLODs( viewPosition, bKeepHysteresis );
        return applyWantedLODs();
    }

    void TerrainComponent::requestLODs( const float3& viewPosition, bool bKeepHysteresis )
    {
        if ( FrameJob::isBackgroundAvailable() == false )
        {
            (void)updateLODs( viewPosition, bKeepHysteresis );
            return;
        }
        if ( tryFinishLODBuild() == false )
            return;
        chooseWantedLODs( viewPosition, bKeepHysteresis );
        launchLODBuild();
    }

    bool TerrainComponent::chooseSceneViewLODs()
    {
        const GameObjectManager* const pManager = findManager();
        float3                         viewPosition{};
        float3                         viewForward{};
        if ( pManager != nullptr && pManager->getViews().tryGetPose( viewPosition, viewForward ) )
        {
            chooseWantedLODs( viewPosition, true );
            return true;
        }
        if ( _bLODPending == SW_FALSE )
            return false;
        // 카메라 컴포넌트가 없는 씬(미리보기)은 거리를 재지 못한다 — 가까이 보아도 맞는 LOD 0 으로 둔다.
        _listWantedLOD.assign( _listChunk.size(), 0u );
        return true;
    }

    void TerrainComponent::chooseWantedLODs( const float3& viewPosition, bool bKeepHysteresis )
    {
        using Internal          = TerrainComponentInternal;
        const uint32 chunkCount = static_cast<uint32>( _listChunk.size() );
        _listWantedLOD.resize( chunkCount );
        for ( uint32 chunkIndex = 0; chunkIndex < chunkCount; ++chunkIndex )
        {
            const float32 distance   = Internal::computeChunkDistance( _heightfield, _layout, _layout.getChunkX( chunkIndex ), _layout.getChunkZ( chunkIndex ), viewPosition );
            const uint32  currentLOD = _bLODPending == SW_TRUE ? 0u : _listChunk[chunkIndex]._lod; // 처음 고를 때의 거친 메시는 이력이 아니다 — 여유는 고운 쪽을 붙든다
            uint32        wantedLOD  = TerrainMeshBuilder::selectLOD( distance, _lodDistance, _layout._maxLOD );
            // 임계값 근처에서 흔들리지 않게 한다. 바꾸는 쪽으로 10 % 더 넘어야 바꾼다.
            if ( bKeepHysteresis && wantedLOD != currentLOD )
            {
                const float32 margin = wantedLOD > currentLOD ? ( 1.0f - TerrainMeshBuilder::kLODHysteresis ) : ( 1.0f + TerrainMeshBuilder::kLODHysteresis );
                if ( TerrainMeshBuilder::selectLOD( distance * margin, _lodDistance, _layout._maxLOD ) != wantedLOD )
                    wantedLOD = currentLOD;
            }
            _listWantedLOD[chunkIndex] = wantedLOD;
        }
    }

    void TerrainComponent::chooseInitialLODs()
    {
        // 틱하지 않는 씬(편집 모드 · 미리보기)은 넘긴 메시를 여기서 거둔다.
        const bool bFirstChoiceDue = tryFinishLODBuild() && _bLODPending == SW_TRUE; // 거두면 첫 고르기가 끝나 있을 수 있다
        if ( bFirstChoiceDue && chooseSceneViewLODs() )
        {
            if ( FrameJob::isBackgroundAvailable() )
                launchLODBuild();
            else
                (void)applyWantedLODs();
        }
        registerBuiltChunks();
    }

    uint32 TerrainComponent::applyWantedLODs()
    {
        using Internal          = TerrainComponentInternal;
        const uint32 chunkCount = static_cast<uint32>( _listChunk.size() );
        _bLODPending            = SW_FALSE;
        vector<uint32> listRebuild;
        for ( uint32 chunkIndex = 0; chunkIndex < chunkCount; ++chunkIndex )
        {
            Chunk&       chunk  = _listChunk[chunkIndex];
            const uint32 oldKey = Internal::makeChunkMeshKey( chunk._lod, chunk._arrNeighborLOD );
            chunk._lod          = _listWantedLOD[chunkIndex];
            fillNeighborLODs( _layout.getChunkX( chunkIndex ), _layout.getChunkZ( chunkIndex ), _listWantedLOD, chunk._arrNeighborLOD );
            // 열쇠는 유효 이웃 LOD 를 묶는다. 이웃이 이쪽보다 고우면 접는 것은 이웃의 일이라 그 변은 이쪽 메시에 영향이 없다.
            if ( _bChunksBuilt == SW_FALSE || Internal::makeChunkMeshKey( chunk._lod, chunk._arrNeighborLOD ) != oldKey )
                listRebuild.push_back( chunkIndex );
        }
        // 고리를 넘는 프레임에 바뀐 청크를 한꺼번에 나눠 만든다(이웃 이음매가 같은 프레임에 맞는다).
        rebuildChunkMeshes( listRebuild );
        _bChunksBuilt = SW_TRUE;
        return static_cast<uint32>( listRebuild.size() );
    }

    void TerrainComponent::collectWantedBuilds( vector<ChunkMeshRequest>& outListRequest ) const
    {
        using Internal = TerrainComponentInternal;
        outListRequest.clear();
        for ( uint32 chunkIndex = 0; chunkIndex < _listChunk.size(); ++chunkIndex )
        {
            const Chunk&     chunk = _listChunk[chunkIndex];
            ChunkMeshRequest request{};
            request._chunkIndex = chunkIndex;
            request._lod        = _listWantedLOD[chunkIndex];
            fillNeighborLODs( _layout.getChunkX( chunkIndex ), _layout.getChunkZ( chunkIndex ), _listWantedLOD, request._arrNeighborLOD );
            request._key         = Internal::makeChunkMeshKey( request._lod, request._arrNeighborLOD );
            const bool bSameMesh = _bChunksBuilt == SW_TRUE && request._key == Internal::makeChunkMeshKey( chunk._lod, chunk._arrNeighborLOD );
            if ( bSameMesh == false && findCachedMesh( chunk, request._key ) == kChunkMeshCacheCount )
                outListRequest.push_back( request );
        }
    }

    void TerrainComponent::launchLODBuild()
    {
        if ( _listWantedLOD.size() != _listChunk.size() )
            return; // 고른 뒤 지형을 다시 읽었다. 다음 틱이 다시 고른다
        vector<ChunkMeshRequest> listRequest;
        collectWantedBuilds( listRequest );
        if ( listRequest.empty() )
        {
            (void)applyWantedLODs();
            return;
        }
        if ( _pLODBuild == nullptr )
            _pLODBuild = make_unique<LODBuild>();
        _pLODBuild->_job.launchBackground( [this, &listRequest]( LODBuild::Input& inoutInput, LODBuild::Output& outOutput )
        {
            outOutput.clear();
            if ( inoutInput.isShapeOf( _heightfield, _heightfieldGeneration ) == false )
                inoutInput._heightfield.copyShape( _heightfield );
            inoutInput._heightfieldGeneration = _heightfieldGeneration;
            inoutInput._layout                = _layout;
            inoutInput._listRequest           = std::move( listRequest );
            inoutInput._geomorphLODDistance   = getGeomorphLODDistance();
            return true;
        } );
    }

    bool TerrainComponent::tryFinishLODBuild()
    {
        if ( _pLODBuild == nullptr )
            return true;
        if ( _pLODBuild->_job.isDone() == false )
            return false;
        const LODBuild::Output* const pListBuild = _pLODBuild->_job.finish();
        if ( pListBuild == nullptr )
            return true;
        const LODBuild::Input& input   = _pLODBuild->_job.getInput();
        const bool             bUsable = input.isShapeOf( _heightfield, _heightfieldGeneration ) && _listWantedLOD.size() == _listChunk.size();
        if ( bUsable == false )
        {
            _pLODBuild.reset(); // 넘긴 뒤 높이를 썼거나 지형을 다시 읽었다. 이어지는 고르기가 새 높이로 다시 넘긴다(첫 고르기였으면 `_bLODPending` 이 아직 서 있다)
            return true;
        }
        for ( size_t index = 0; index < pListBuild->size(); ++index )
        {
            const ChunkMeshRequest& request = input._listRequest[index];
            Chunk&                  chunk   = _listChunk[request._chunkIndex];
            if ( findCachedMesh( chunk, request._key ) == kChunkMeshCacheCount )
                storeChunkMesh( chunk, request._key, ( *pListBuild )[index] );
        }
        (void)applyWantedLODs(); // 새 메시는 모두 캐시에 있다. 배치를 바꿔 걸기만 한다
        return true;
    }

    uint32 TerrainComponent::getChunkLOD( uint32 chunkX, uint32 chunkZ ) const
    {
        const size_t chunkIndex = static_cast<size_t>( chunkZ ) * _layout._chunkCountX + chunkX; // size_t 로 곱한다: 범위 밖 좌표가 uint32 에서 감겨 안쪽 청크를 가리키지 않게
        return ( chunkX < _layout._chunkCountX && chunkIndex < _listChunk.size() ) ? _listChunk[chunkIndex]._lod : 0u;
    }

    TerrainComponent* TerrainComponent::findTerrainAt( const GameObjectManager& manager, float32 worldX, float32 worldZ )
    {
        return manager.getSubsystem<SceneSpatialGridSubsystem>().findFirstAt<TerrainComponent>( TerrainComponentInternal::kSpatialLayer, worldX, worldZ, manager.getComponentRegistry().getAll<TerrainComponent>(),
                                                                                                [worldX, worldZ]( const TerrainComponent& terrain )
        {
            if ( terrain._heightfield.isValid() == false )
                return false;
            const float3 origin = terrain._heightfield.getOrigin();
            const float2 size   = terrain._heightfield.getSize();
            return origin._x <= worldX && worldX <= origin._x + size._x && origin._z <= worldZ && worldZ <= origin._z + size._y;
        } );
    }

    uint64 TerrainComponent::computeSceneEditSignature( const GameObjectManager& manager )
    {
        uint64 signature{};
        for ( const TerrainComponent* pTerrain : manager.getComponentRegistry().getAll<TerrainComponent>() )
        {
            signature = Hash::compute<HashAlgorithm::Local>( signature, pTerrain->getComponentID(), pTerrain->getHeightfieldGeneration(), pTerrain->getSplatRevision() );
        }
        return signature;
    }

    SW_STATIC_REGISTRATION( NavGeometryContribution, TerrainComponent, "TerrainComponent", &TypeCastUtil::findStaticType<TerrainComponent>, &TerrainComponentInternal::contributeNavGeometry );
} // namespace sw
