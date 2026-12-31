#include "pch.h"

#include "Engine/World/Environment/Foliage/FoliageComponent.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/map.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/AABB.h"
#include "Core/Math/Color.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Material/CachedMaterialInstance.h"
#include "Engine/Rendering/Graphics/Material/MaterialStandardProperty.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Visual/MeshInstanceBatch.h"
#include "Engine/Rendering/Visual/MeshLODSettings.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/World/Environment/Mask/MaskVolumeComponent.h"
#include "Engine/World/Environment/Terrain/TerrainComponent.h"
#include "Engine/World/Navigation/NavMeshGeometry.h"
#include "Engine/World/Navigation/NavPath.h"
#include "Engine/World/Navigation/Scene/NavGeometryContribution.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/World/Object/GameObject/SceneViewSet.h"
#include "Engine/World/Object/GameObject/Tick/FrameJob.h"
#include "Engine/World/Physics/Field/WindComponent.h"

#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    namespace
    {
        /** @brief 지형이 없을 때의 표면입니다. 놓을 높이의 평평한 땅이라 제외 모양 · 높이 필터가 실제 월드 높이를 본다(식생 · 소품 흩뿌리기). */
        class FlatPlacementSurface final : public IPlacementSurface
        {
        public:
            explicit FlatPlacementSurface( float32 height )
                : _height{ height }
            {
            }

            [[nodiscard]] bool trySampleSurface( const float2& /*planePosition*/, PlacementSurfaceSample& outSample ) const override
            {
                outSample         = PlacementSurfaceSample{};
                outSample._height = _height;
                outSample._normal = float3{ 0.0f, 1.0f, 0.0f };
                outSample._bValid = SW_TRUE;
                return true;
            }

        private:
            float32 _height;
        };

        struct FoliageComponentInternal
        {
            static constexpr float32 kMinMeshRadius = 0.01f;
            static constexpr float32 kMinCellSize   = 4.0f;

            /** @brief 틱마다 쓰는 머티리얼 값 이름입니다. 틱은 워커라 프레임마다 intern 하면 샤드 뮤텍스를 지난다. */
            struct ViewMaterialNames
            {
                hashed_string _windParams{ "_windParams" };
                hashed_string _windWave{ "_windWave" };
                hashed_string _fadeParams{ "_fadeParams" };
            };

            static const ViewMaterialNames& getViewMaterialNames()
            {
                static const ViewMaterialNames s_names;
                return s_names;
            }

            /** @brief 메시 원점(인스턴스 위치)에서 정점까지의 가장 먼 거리입니다. 바운드 중심이 인스턴스 위치라 그만큼 덮어야 합니다. 0 이면 셀 바운드가 무너지므로 1 cm 아래로 내리지 않는다. */
            static float32 computeOriginRadius( const Mesh& mesh )
            {
                return MathUtil::max( AABB{ mesh.getLocalBoundsMin(), mesh.getLocalBoundsMax() }.getOriginRadius(), kMinMeshRadius );
            }

            /** @brief 항목 @p world 의 식물 키입니다. 흔들림이 다 차는 높이에 위 축 길이(크기 배율)를 곱한다. */
            static float32 computePlantHeight( const FoliageLayer& layer, const float4x4& world ) { return layer._swayHeight * float3{ world._21, world._22, world._23 }.getLength(); }

            /**
             * @brief 레이어의 배치에 닿는 칸들을 글로 냅니다. 값만 실으면 되는 칸을 기본값으로 맞춰 직렬화하므로, 새로 더한 칸은 저절로 "바뀌면 다시 짓기" 가 된다.
             */
            static string makeShapeKey( const FoliageLayer& layer )
            {
                const FoliageLayer defaultLayer{};
                FoliageLayer       shape = layer;
                shape._name              = defaultLayer._name;
                shape._tint              = defaultLayer._tint;
                shape._fadeStart         = defaultLayer._fadeStart;
                shape._fadeEnd           = defaultLayer._fadeEnd;
                shape._windResponse      = defaultLayer._windResponse;
                shape._bendStrength      = defaultLayer._bendStrength;
                return XMLSerializer::serialize( &shape, *FoliageLayer::StaticType() );
            }

            /** @brief 레이어 메시들의 비중(배치의 항목 비중)입니다. */
            static vector<float32> makeMeshWeights( const FoliageLayer& layer )
            {
                vector<float32> listWeight;
                listWeight.reserve( layer._listMesh.size() );
                for ( const FoliageMesh& mesh : layer._listMesh )
                {
                    listWeight.push_back( mesh._weight );
                }
                return listWeight;
            }

            /**
             * @brief 레이어의 메시를 로드(@p listLoad — `requestLayerMeshes` 가 다 받았다)에서 얻어 메시마다 원점 반지름과 함께 채웁니다.
             *        얻지 못한 메시는 nullptr 로 두고(그 인스턴스는 건너뛴다) 경고한다. 구간 목록이 메시와 맞지 않는 메시도 nullptr 로 두고 오류다(`validateMeshSections`).
             */
            static void resolveLayerMeshes( const FoliageLayer& layer, const vector<MeshHandle>& listLoad, vector<shared_ptr<Mesh>>& outListMesh, vector<float32>& outListRadius )
            {
                for ( size_t meshIndex = 0; meshIndex < layer._listMesh.size(); ++meshIndex )
                {
                    const FoliageMesh& foliageMesh = layer._listMesh[meshIndex];
                    const MeshHandle   load        = meshIndex < listLoad.size() ? listLoad[meshIndex] : MeshHandle{};
                    shared_ptr<Mesh>   mesh        = MeshCache::resolveRequested( load, foliageMesh._meshID.path() );
                    if ( mesh == nullptr )
                        SW_LOG_WARNING_ID( "FoliageComponent.FoliageLayerMeshCould", "Foliage layer '%#': mesh '%#' could not be acquired - its instances are skipped", layer._name.c_str(), foliageMesh._meshID.c_str() );
                    const expected<void> sections = mesh != nullptr ? FoliageComponent::validateMeshSections( foliageMesh, *mesh ) : expected<void>{};
                    if ( sections.has_value() == false )
                    {
                        SW_LOG_ERROR_ID( "FoliageComponent.FoliageMeshSections", "Foliage layer '%#': mesh '%#' is not drawn - %#", layer._name.c_str(), foliageMesh._meshID.c_str(),
                                         sections.error() );
                        mesh = nullptr;
                    }
                    outListRadius.push_back( mesh != nullptr ? computeOriginRadius( *mesh ) : 0.0f );
                    outListMesh.push_back( std::move( mesh ) );
                }
            }

            /** @brief 로드 @p load 가 받은 메시의 임포스터 서술입니다. 아직 없거나(읽는 중 · 실패 · 내장 도형) 임포스터가 없으면 빈 값이다. */
            static MeshImpostor findLoadedImpostor( const MeshHandle& load )
            {
                const shared_ptr<Mesh> mesh = load.isValid() ? load.get() : shared_ptr<Mesh>{};
                return mesh != nullptr ? mesh->getImpostor() : MeshImpostor{};
            }

            static bool isSameImpostor( const MeshImpostor& left, const MeshImpostor& right )
            {
                return left._framesPerAxis == right._framesPerAxis && left._frameResolution == right._frameResolution && left._radius == right._radius &&
                       left._center._x == right._center._x && left._center._y == right._center._y && left._center._z == right._center._z;
            }

            /** @brief 메시 @p meshPath 의 임포스터 머티리얼입니다 — 엔진 기본 임포스터 머티리얼에 아틀라스 · 경계 구 · 프레임 격자 · 레이어 색을 싣는다. */
            static unique_ptr<CachedMaterialInstance> createImpostorMaterial( const FoliageLayer& layer, const MeshImpostor& impostor, string_view meshPath )
            {
                unique_ptr<CachedMaterialInstance> pMaterial = sw::make_unique<CachedMaterialInstance>();
                (void)pMaterial->acquire( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>()._impostorMaterial.get() );
                if ( pMaterial->getInstance() != nullptr )
                    impostor.applyMaterialParameters( *pMaterial->getInstance(), meshPath, layer._tint.toLinear() );
                return pMaterial;
            }

            /** @brief 머티리얼 @p path 를 잡고 레이어 색(선형으로 푼 값)을 싣습니다(못 잡으면 씬 기본 머티리얼 — 경고는 안에서). */
            static unique_ptr<CachedMaterialInstance> createLayerMaterial( string_view path, const SRGBColor& tint )
            {
                unique_ptr<CachedMaterialInstance> pMaterial = sw::make_unique<CachedMaterialInstance>();
                (void)pMaterial->acquire( path );
                pMaterial->setVector( kMaterialStandardProperties._tint.makeName(), tint.toLinear() );
                return pMaterial;
            }

            /** @brief 셀 단위 좌표(내림한 값)를 셀 번호로 바꿉니다. int32 밖이거나 NaN 이면 셀이 없다(범위 밖 float → int32 변환은 정의되지 않은 동작이다). */
            static optional<int32> toCellIndex( float32 cellUnits )
            {
                constexpr float32 kLimit = 2147483648.0f; // 2^31 — float32 로 정확히 나타난다
                if ( ( -kLimit <= cellUnits && cellUnits < kLimit ) == false )
                    return nullopt;
                return static_cast<int32>( cellUnits );
            }

            /** @brief 셀 하나의 인스턴스들(@p listIndex 순서)의 내용 해시입니다. 같으면 셀 배치를 다시 만들지 않는다. */
            static uint64 computeCellHash( const vector<PlacementInstance>& listInstance, const vector<uint32>& listIndex )
            {
                Hasher hasher;
                for ( const uint32 instanceIndex : listIndex )
                {
                    const PlacementInstance& instance = listInstance[instanceIndex];
                    hasher.add( instance._normal ).add( instance._planePosition ).add( instance._height ).add( instance._scale ).add( instance._yaw ).add( instance._alignToNormal );
                    hasher.add( instance._hash ).add( instance._entryIndex );
                }
                return hasher.finish();
            }

            /**
             * @brief 식생 레이어 중 길을 막는 것(`FoliageLayer::_navBlockRadius` 가 0 보다 크다)을 인스턴스마다 걷지 않는 상자로 베이크 기하에 냅니다.
             * @details 식생은 인스턴스 배치로 그려 기하 모으기가 스스로는 모른다. 배치는 결정적이라(같은 규칙 · 시드 · 지형이면 같은 인스턴스) 쿠킹과 런타임 베이크가 같은 구멍을 낸다.
             *          언리얼 Foliage 의 `bCanEverAffectNavigation` · 유니티 Terrain 나무의 NavMeshObstacle 에 해당한다.
             */
            static void contributeNavGeometry( const Component& component, uint8 /*area*/, NavMeshGeometry& outGeometry )
            {
                // 막는 식생은 늘 걷지 않는 영역이다 — 표면(지형)의 영역을 따르지 않는다
                const FoliageComponent&   foliage = static_cast<const FoliageComponent&>( component );
                vector<PlacementInstance> listInstance;
                for ( uint32 layerIndex = 0; layerIndex < foliage.getLayerCount(); ++layerIndex )
                {
                    const FoliageLayer& layer = foliage.getLayer( layerIndex );
                    if ( layer._navBlockRadius <= 0.0f )
                        continue;
                    if ( foliage.tryComputeLayerPlacements( layerIndex, listInstance ) == false )
                        continue;
                    const float3 halfExtents{ layer._navBlockRadius, layer._navBlockHeight * 0.5f, layer._navBlockRadius };
                    for ( const PlacementInstance& instance : listInstance )
                    {
                        // 상자 중심은 뿌리 위 반 높이(배율을 곱한 것)다. 배치의 월드 원점은 0 이다(`FoliageComponent` 가 배치를 만들 때와 같다).
                        const float32  centerHeight = instance._height + halfExtents._y * instance._scale;
                        const float3   center{ instance._planePosition._x, centerHeight, instance._planePosition._y };
                        const float4x4 world = float4x4::makeTrs( center, float3{ 0.0f, instance._yaw, 0.0f }, float3{ instance._scale, instance._scale, instance._scale } );
                        if ( outGeometry.addBox( halfExtents, world, NavigationConstant::kNotWalkableArea ) == false )
                            NavMeshGeometry::reportLeftOut( component.getOwnerName().view(), "foliage blocker" );
                    }
                }
            }
        };
    } // namespace

    /** @brief 레이어 하나의 배치 결과입니다. 게임 스레드는 이것으로 셀 배치만 만든다. */
    struct FoliageComponent::PlacementLayer
    {
        /** @brief 셀 하나에 드는 인스턴스들입니다. */
        struct CellGroup
        {
            CellKey        _key{};
            uint64         _contentHash{ 0 }; ///< 같으면 셀 배치를 다시 만들지 않는다
            vector<uint32> _listInstanceIndex{};
        };

        vector<PlacementCandidate> _listCandidate{}; ///< 후보마다 표면 판정. 다음 지형 편집의 부분 계산이 이어 쓴다. 평면 위면 비어 있다
        vector<PlacementInstance>  _listInstance{};
        vector<CellGroup>          _listCell{};               ///< 키 순서라 새 셀을 등록하는 차례가 결정적이다
        bool                       _bCellOutOfRange{ false }; ///< 셀 번호가 int32 를 넘는 자리가 있다

        /** @brief 인스턴스를 메시마다 셀마다 묶어 `_listCell` 을 채웁니다. */
        void groupByCell( float32 cellSize )
        {
            using Internal = FoliageComponentInternal;
            _listCell.clear();
            _bCellOutOfRange = false;
            map<CellKey, vector<uint32>> mapCellToInstance;
            for ( uint32 instanceIndex = 0; instanceIndex < _listInstance.size(); ++instanceIndex )
            {
                const PlacementInstance& instance = _listInstance[instanceIndex];
                if ( instance._entryIndex < 0 )
                    continue;
                const optional<int32> cellX = Internal::toCellIndex( MathUtil::floor( instance._planePosition._x / cellSize ) );
                const optional<int32> cellZ = Internal::toCellIndex( MathUtil::floor( instance._planePosition._y / cellSize ) );
                if ( cellX.has_value() == false || cellZ.has_value() == false )
                {
                    _bCellOutOfRange = true;
                    return;
                }
                mapCellToInstance[CellKey{ static_cast<uint32>( instance._entryIndex ), *cellX, *cellZ }].push_back( instanceIndex );
            }
            _listCell.reserve( mapCellToInstance.size() );
            for ( auto& [key, listIndex] : mapCellToInstance )
            {
                const uint64 contentHash = Internal::computeCellHash( _listInstance, listIndex );
                _listCell.push_back( CellGroup{ key, contentHash, std::move( listIndex ) } );
            }
        }
    };

    /**
     * @brief 모든 레이어의 배치 계산입니다. 워커에 넘길 때는 높이장 사본을 읽으므로 짓는 동안 지형 편집 · 다시 읽기 · 씬 해제가 기다리지 않습니다.
     * @details 결과의 후보 판정은 계산 뒤에도 남아 다음 부분 계산이 이어 쓴다(`keepOnlyCandidates`).
     */
    struct FoliageComponent::PlacementBuild
    {
        struct LayerInput
        {
            PlacementRule   _rule{};
            vector<float32> _listMeshWeight{};
        };
        struct Input
        {
            vector<LayerInput>        _listLayer{};
            vector<PlacedVolumeShape> _listExclusionShape{}; ///< 게임 스레드가 모은 제외 모양(`collectExclusionShapes`). 워커가 씬 레지스트리를 읽지 않는다
            TerrainHeightfield        _heightfield{};        ///< 지형 위 배치를 워커에 넘길 때만 채우고, 받으면 비운다
            AABB2D                    _region{};
            optional<AABB2D>          _dirtyArea{}; ///< 있으면 앞 결과의 후보 판정에서 이 안만 다시 판정한다
            float32                   _flatHeight{ 0.0f };
            float32                   _cellSize{ 0.0f };
            bool                      _bRefresh{ false }; ///< 지형 편집을 따라가는 계산이다(로그)
        };
        using Output = vector<PlacementLayer>;

        /** @brief 레이어 하나의 새 셀을 만드는 진행입니다(`prepareCells`). 프레임을 넘겨 잇고, 다 걸면 비운다. */
        struct PreparedLayer
        {
            vector<shared_ptr<Mesh>> _listMesh{}; ///< 레이어 메시마다(얻지 못했으면 nullptr)
            vector<float32>          _listMeshRadius{};
            map<CellKey, uint32>     _mapKeyToCell{};  ///< 이 레이어의 지금 셀 번호
            vector<Cell>             _listAddedCell{}; ///< 만들었지만 아직 레지스트리에 넣지 않은 셀
            size_t                   _nextGroup{ 0 };  ///< 다음에 볼 `PlacementLayer::_listCell` 번호

            // 셀 배치를 혼자 가지므로 옮기기만 한다(목록이 자랄 때 복사를 고르지 않게 적어 둔다).
            PreparedLayer()                                  = default;
            PreparedLayer( PreparedLayer&& )                 = default;
            PreparedLayer& operator=( PreparedLayer&& )      = default;
            PreparedLayer( const PreparedLayer& )            = delete;
            PreparedLayer& operator=( const PreparedLayer& ) = delete;
        };

        SnapshotFrameJob<Input, Output> _job{ "FoliagePlacement", &PlacementBuild::build };
        const Output*                   _pListReady{ nullptr }; ///< 받은 배치(`_job` 의 출력). 셀을 준비하는 중이 아니면 nullptr
        vector<PreparedLayer>           _listPrepared{};        ///< 레이어 차례로 준비한 셀
        Stopwatch                       _stopwatch{};           ///< 넘긴 뒤 셀에 걸 때까지(로그)

        static void build( const Input& input, Output& inoutListLayer ) { compute( input, input._heightfield.isValid() ? &input._heightfield : nullptr, inoutListLayer ); }

        /**
         * @brief 레이어마다 배치를 계산합니다. @p pHeightfield 가 nullptr 이면 오너 높이의 평면 위입니다.
         * @details 레이어 계산은 읽기 전용 입력(규칙 · 영역 · 높이장 · 제외 모양)을 읽고 제 레이어 칸만 쓴다. 레이어끼리 독립이라 병렬 for 하나로 나눈다(언리얼 ParallelFor).
         *          레이어 안의 후보 판정도 병렬 for 라 겹쳐 돈다. 백그라운드 본문에서 부르면 나눈 몫도 Low 줄에 선다. 작업 시스템이 없으면 이 스레드에서 차례로 돈다.
         */
        static void compute( const Input& input, const TerrainHeightfield* pHeightfield, Output& inoutListLayer )
        {
            inoutListLayer.resize( input._listLayer.size() );
            EngineThreadAccess::parallelFor( span<PlacementLayer>( inoutListLayer ), ParallelSchedule::byCost(), [&input, pHeightfield]( uint32 layerIndex, PlacementLayer& inoutLayer )
            {
                if ( pHeightfield != nullptr )
                {
                    computeLayer( input, input._listLayer[layerIndex], TerrainPlacementSurface( *pHeightfield ), inoutLayer );
                    return;
                }
                computeLayer( input, input._listLayer[layerIndex], FlatPlacementSurface( input._flatHeight ), inoutLayer );
                inoutLayer._listCandidate.clear(); // 따라갈 지형이 없다
            } );
        }

        static void computeLayer( const Input& input, const LayerInput& layer, const IPlacementSurface& surface, PlacementLayer& inoutLayer )
        {
            // 들고 있는 판정이 이 규칙 · 영역의 것이 아니면(후보 수가 다르다) 처음부터 판정한다.
            const bool bResampled = input._dirtyArea.has_value() &&
                                    PlacementScatter::resampleCandidates( layer._rule, input._region, &surface, input._listExclusionShape, *input._dirtyArea, inoutLayer._listCandidate );
            if ( bResampled == false )
                PlacementScatter::sampleCandidates( layer._rule, input._region, &surface, input._listExclusionShape, inoutLayer._listCandidate );
            PlacementScatter::resolveCandidates( layer._rule, input._region, inoutLayer._listCandidate, layer._listMeshWeight, inoutLayer._listInstance );
            inoutLayer.groupByCell( input._cellSize );
        }

        /** @brief 셀에 건 뒤 다음 계산이 이어 쓸 후보 판정만 남기고 놓습니다(높이장 사본 · 인스턴스 · 셀 묶음). */
        static void keepOnlyCandidates( Input& inoutInput, Output& inoutListLayer )
        {
            inoutInput._heightfield = TerrainHeightfield{};
            for ( PlacementLayer& layer : inoutListLayer )
            {
                layer._listInstance = vector<PlacementInstance>{};
                layer._listCell     = vector<PlacementLayer::CellGroup>{};
            }
        }
    };

    FoliageComponent::FoliageComponent( GameObject& owner )
        : SceneComponent{ owner }
        , _listCell{}
        , _listLayerMaterial{}
        , _pPlacementBuild{}
        , _listBuiltLayerShape{}
        , _listLayerMeshLoad{}
        , _builtRegion{}
        , _pPrimitiveRegistry{ nullptr }
        , _terrainStabilityFrames{ 0 }
        , _instanceCount{ 0 }
        , _lastRebuiltBatchCount{ 0 }
        , _builtTerrainGeneration{ 0 }
        , _builtSplatRevision{ 0 }
        , _seenTerrainGeneration{ 0 }
        , _seenSplatRevision{ 0 }
        , _bBuiltOnTerrain{ SW_FALSE }
        , _bWaitingForMeshes{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    FoliageComponent::~FoliageComponent()
    {
        releaseCells();
    }

    void FoliageComponent::onRegister( GameObjectManager& manager )
    {
        SceneComponent::onRegister( manager );
        _pPrimitiveRegistry = &manager.getPrimitiveRegistry();
    }

    void FoliageComponent::onUnregister( GameObjectManager& manager )
    {
        _pPlacementBuild.reset(); // 넘긴 배치를 기다려 버린다
        releaseCells();
        _listLayerMaterial.clear();
        _listLayerMeshLoad.clear();
        if ( _pPrimitiveRegistry != nullptr )
            _pPrimitiveRegistry->removeAssetWaiter( this );
        _bWaitingForMeshes  = SW_FALSE;
        _pPrimitiveRegistry = nullptr;
        SceneComponent::onUnregister( manager );
    }

    void FoliageComponent::onPostLoad()
    {
        SceneComponent::onPostLoad();
        // 짓기는 게임 스레드에서만 한다 - 머티리얼 인스턴스와 프리미티브 레지스트리를 만진다. 비동기 씬 로드는 이 함수를 워커에서 부르고(`Component::onPostLoad`),
        // 거기서 지으면 다른 스레드가 쓰는 공유 머티리얼을 읽는다. 워커면 씬 프레임(틱 뒤)으로 미룬다 - 편집 모드에서도 돈다(`onBeginPlay` 는 편집 모드에서 오지 않는다).
        // 그때는 씬이 다 섰으므로 지형이 뒤에 생기는 로드 순서에서도 한 번에 지형 위다.
        const TaskSubsystem*     pTaskManager   = engine::EngineScopeUtil::findSubsystem<TaskSubsystem>(); // 선택: 작업 시스템 없는 호스트(테스트)는 한 스레드다
        const GameObjectManager* pManager       = findManager();
        const bool               bOffMainThread = pTaskManager != nullptr && pTaskManager->isMainThread() == false;
        if ( bOffMainThread && pManager != nullptr )
        {
            pManager->deferPostTickOnComponent( *this, []( FoliageComponent& foliage )
            { foliage.startRebuild( true ); } );
            return;
        }
        startRebuild( true );
    }

    void FoliageComponent::setLayers( const vector<FoliageLayer>& listLayer )
    {
        _pPlacementBuild.reset();
        _listLayer = listLayer;
    }

    void FoliageComponent::onBeginPlay()
    {
        SceneComponent::onBeginPlay();
        // 로드 순서상 지형이 뒤에 생성되면 처음 계산은 평면 위에서 했다. 모두 생성된 지금 지형을 다시 찾는다. 레지스트리를 바꾸므로 틱 뒤에 한다.
        // 시작 때 한 번이라 틱 뒤 큐에 둔다 — 매 프레임 지형 따라가기는 씬 서브시스템(`FoliageTerrainFollowerSubsystem`)이 한다.
        // 메시를 기다리는 중이면 도착 단계가 지금 지형으로 짓고, 평면 그대로면 같은 셀이라 다시 짓지 않는다(`onPostLoad` 가 지은 것을 시작 때 또 지었다).
        const GameObjectManager* pManager        = findManager();
        const bool               bNothingToCheck = _bBuiltOnTerrain == SW_TRUE || _bWaitingForMeshes == SW_TRUE;
        if ( pManager == nullptr || bNothingToCheck )
            return;
        const bool bBuilt = _listBuiltLayerShape.size() == _listLayer.size() && computeRegion() == _builtRegion;
        if ( bBuilt && findUnderlyingTerrain() == nullptr )
            return;
        pManager->executeOrDeferPostTickOnComponent( *this, []( FoliageComponent& foliage )
        { foliage.startRebuild( true ); } );
    }

    void FoliageComponent::onPropertyChanged( PropertyName propertyName )
    {
        SceneComponent::onPropertyChanged( propertyName );
        // 패스 · 레이어 값은 지금 셀에 바로 싣는다. 다시 짓기는 내용이 같은 셀을 그대로 둔다.
        for ( Cell& cell : _listCell )
        {
            for ( const unique_ptr<MeshInstanceBatch>& pBatch : cell._listBatch )
            {
                pBatch->setOwnerComponent( this, _renderFlags );
            }
        }
        // 켜고 끄기는 배치를 바꾸지 않는다. 셀을 다시 만들지 않고 빌더가 다시 확인하게만 한다.
        if ( propertyName == getActivePropertyName() )
        {
            markCellsDirty();
            return;
        }
        // 그리기 깃발은 위에서 실었고 다시 자라는 시간은 벨 때 읽는다.
        if ( propertyName == SW_PROPERTY_NAME( FoliageComponent, _renderFlags ) || propertyName == SW_PROPERTY_NAME( FoliageComponent, _regrow ) )
            return;
        if ( propertyName == SW_PROPERTY_NAME( FoliageComponent, _listLayer ) && tryApplyLayerValues() )
            return;
        rebuildFoliage();
    }

    bool FoliageComponent::tryApplyLayerValues()
    {
        if ( _listBuiltLayerShape.size() != _listLayer.size() )
            return false;
        for ( size_t layerIndex = 0; layerIndex < _listLayer.size(); ++layerIndex )
        {
            if ( FoliageComponentInternal::makeShapeKey( _listLayer[layerIndex] ) != _listBuiltLayerShape[layerIndex] )
                return false;
        }
        // 페이드 · 바람 반응 · 휘는 세기는 `updateView` 가 틱마다 레이어에서 읽는다. 색만 여기서 싣는다. 메시를 기다리는 중이면 다시 짓기가 새 값을 읽는다.
        const hashed_string tintName = kMaterialStandardProperties._tint.makeName();
        for ( size_t layerIndex = 0; layerIndex < MathUtil::min( _listLayer.size(), _listLayerMaterial.size() ); ++layerIndex )
        {
            const float4    tint      = _listLayer[layerIndex]._tint.toLinear();
            LayerMaterials& materials = _listLayerMaterial[layerIndex];
            if ( materials._layer != nullptr )
                materials._layer->setVector( tintName, tint );
            for ( vector<unique_ptr<CachedMaterialInstance>>& listSection : materials._listMeshSection )
            {
                for ( unique_ptr<CachedMaterialInstance>& pSection : listSection )
                {
                    pSection->setVector( tintName, tint );
                }
            }
            for ( unique_ptr<CachedMaterialInstance>& pImpostor : materials._listMeshImpostor )
            {
                if ( pImpostor != nullptr )
                    pImpostor->setVector( tintName, tint );
            }
        }
        return true;
    }

    void FoliageComponent::onOwnerActiveInHierarchyChanged()
    {
        SceneComponent::onOwnerActiveInHierarchyChanged();
        markCellsDirty();
    }

    void FoliageComponent::onWorldOriginShifted( const float3& delta )
    {
        // 넘긴 배치는 옛 자리의 것이라 지금 받아 다른 셀과 함께 옮긴다. 원점 옮기기는 드물어 기다려도 된다.
        const bool bWasBuilding = isPlacementBuilding();
        if ( bWasBuilding )
        {
            _pPlacementBuild->_job.getFrameJob()->wait();
            (void)tryFinishPlacement();
        }
        // 배치는 영역에 상대적이라 그대로다 — 지은 셀과 영역만 옮긴다(셀 키 · 내용 해시는 다음 다시 계산 때 새 자리로 갈린다).
        for ( Cell& cell : _listCell )
        {
            cell._center += delta;
            for ( const unique_ptr<MeshInstanceBatch>& pBatch : cell._listBatch )
            {
                for ( uint32 entry = 0; entry < cell._instanceCount; ++entry )
                {
                    float4x4 world = pBatch->getEntry( entry )._world;
                    world.setTranslation( world.getTranslation() + delta );
                    pBatch->setWorld( entry, world );
                }
            }
        }
        _builtRegion._min += float2{ delta._x, delta._z };
        _builtRegion._max += float2{ delta._x, delta._z };
        if ( bWasBuilding == false )
            return;
        // 오너는 이미 옮겨져, 방금 만든 셀은 옛 자리에서 벤 자리와 견줬다.
        for ( Cell& cell : _listCell )
        {
            applyCuts( cell );
        }
        updateCutInstanceCount();
    }

    void FoliageComponent::markCellsDirty()
    {
        for ( Cell& cell : _listCell )
        {
            for ( const unique_ptr<MeshInstanceBatch>& pBatch : cell._listBatch )
            {
                pBatch->markAllEntriesDirty();
            }
        }
    }

    expected<void> FoliageComponent::validateMeshSections( const FoliageMesh& foliageMesh, const Mesh& mesh )
    {
        const vector<MeshSection>& listMeshSection = mesh.getSections();
        utf8                       arrCount[constant::buffer::kMax64]{};
        if ( foliageMesh._listSection.empty() )
        {
            if ( listMeshSection.empty() )
                return {};
            formatstring( arrCount, constant::buffer::kMax64, "%# sections", static_cast<uint32>( listMeshSection.size() ) );
            return unexpected( Error{ Error::Type::InvalidArgument, "the mesh has sections - list each one with its material (_listSection)", arrCount } );
        }
        if ( listMeshSection.empty() )
            return unexpected( Error{ Error::Type::InvalidArgument, "section materials are listed but the mesh has no sections - use the layer material" } );
        for ( size_t index = 0; index < foliageMesh._listSection.size(); ++index )
        {
            const MeshSectionMaterial& section = foliageMesh._listSection[index];
            if ( section._sectionName.empty() || section._materialPath.empty() )
            {
                formatstring( arrCount, constant::buffer::kMax64, "section %#", static_cast<uint32>( index ) );
                return unexpected( Error{ Error::Type::InvalidArgument, "a section needs both a name and a material", arrCount } );
            }
            for ( size_t earlier = 0; earlier < index; ++earlier )
            {
                if ( foliageMesh._listSection[earlier]._sectionName == section._sectionName )
                    return unexpected( Error{ Error::Type::AlreadyExists, "a section is listed twice", section._sectionName.c_str() } );
            }
            if ( mesh.findSectionIndex( hashed_string( section._sectionName.c_str() ) ).has_value() == false )
                return unexpected( Error{ Error::Type::NotFound, "the mesh has no section of that name", section._sectionName.c_str() } );
        }
        // 이름이 모두 메시에 있고 겹치지 않으니 수가 같으면 모든 구간을 적은 것이다.
        if ( foliageMesh._listSection.size() != listMeshSection.size() )
        {
            formatstring( arrCount, constant::buffer::kMax64, "%# of %# sections", static_cast<uint32>( foliageMesh._listSection.size() ), static_cast<uint32>( listMeshSection.size() ) );
            return unexpected( Error{ Error::Type::InvalidArgument, "not every mesh section is listed - list every section", arrCount } );
        }
        return {};
    }

    void FoliageComponent::onTick( TickContext& context )
    {
        SceneComponent::onTick( context );
        updateRegrow( context.getDeltaTime().count() );
        float3     viewPosition{};
        float3     viewForward{};
        const bool bCanUpdateView = _listCell.empty() == false && context.getManager().getViews().tryGetPose( viewPosition, viewForward );
        if ( bCanUpdateView )
            updateView( viewPosition );
    }

    bool FoliageComponent::followTerrainEdits( const GameObjectManager& manager )
    {
        if ( _bBuiltOnTerrain == SW_FALSE )
            return false;
        const float3            origin   = getWorldPosition();
        const TerrainComponent* pTerrain = TerrainComponent::findTerrainAt( manager, origin._x, origin._z );
        if ( pTerrain == nullptr )
            return false;
        const uint32 generation = pTerrain->getHeightfieldGeneration();
        const uint32 revision   = pTerrain->getSplatRevision();
        if ( generation != _seenTerrainGeneration || revision != _seenSplatRevision )
        {
            _seenTerrainGeneration  = generation;
            _seenSplatRevision      = revision;
            _terrainStabilityFrames = 0;
            return false;
        }
        const bool bStale = generation != _builtTerrainGeneration || revision != _builtSplatRevision;
        ++_terrainStabilityFrames;
        return bStale && kTerrainStabilityFrames <= _terrainStabilityFrames;
    }

    bool FoliageComponent::isBehindTerrainEdits() const
    {
        if ( isPlacementBuilding() )
            return true;
        if ( _bBuiltOnTerrain == SW_FALSE )
            return false;
        const TerrainComponent* pTerrain = findUnderlyingTerrain();
        return pTerrain != nullptr && ( pTerrain->getHeightfieldGeneration() != _builtTerrainGeneration || pTerrain->getSplatRevision() != _builtSplatRevision );
    }

    const TerrainComponent* FoliageComponent::findUnderlyingTerrain() const
    {
        const GameObjectManager* pManager = findManager();
        const float3             origin   = getWorldPosition();
        return pManager != nullptr ? TerrainComponent::findTerrainAt( *pManager, origin._x, origin._z ) : nullptr;
    }

    void FoliageComponent::refreshFromTerrainEdits()
    {
        if ( _bWaitingForMeshes == SW_TRUE )
            return; // 메시 도착 단계가 그때의 지형으로 짓는다
        const TerrainComponent* pTerrain    = findUnderlyingTerrain();
        const bool              bCanRefresh = pTerrain != nullptr && _pPrimitiveRegistry != nullptr && _listLayerMaterial.size() == _listLayer.size();
        if ( bCanRefresh == false )
        {
            startRebuild( true );
            return;
        }
        // 지형을 다시 읽으면 스플랫 세대가 0 으로 돌아간다. 영역이 바뀌면 후보 위치가 모두 바뀐다. 그때는 들고 있는 판정을 쓸 수 없다.
        const AABB2D region            = computeRegion();
        const bool   bSameSurface      = region == _builtRegion && pTerrain->getSplatRevision() >= _builtSplatRevision;
        const bool   bCandidatesUsable = bSameSurface && _pPlacementBuild != nullptr;
        AABB2D       dirtyArea{};
        const bool   bEdited = pTerrain->tryGetEditedArea( _builtTerrainGeneration, _builtSplatRevision, dirtyArea._min, dirtyArea._max );
        recordBuiltTerrain( pTerrain );
        _lastRebuiltBatchCount = 0;
        if ( bCandidatesUsable && bEdited == false )
            return;
        _builtRegion = region;
        launchPlacement( pTerrain, bCandidatesUsable ? &dirtyArea : nullptr, true );
    }

    void FoliageComponent::recordBuiltTerrain( const TerrainComponent* pTerrain )
    {
        _bBuiltOnTerrain        = pTerrain != nullptr ? SW_TRUE : SW_FALSE;
        _builtTerrainGeneration = pTerrain != nullptr ? pTerrain->getHeightfieldGeneration() : 0u;
        _builtSplatRevision     = pTerrain != nullptr ? pTerrain->getSplatRevision() : 0u;
        _seenTerrainGeneration  = _builtTerrainGeneration;
        _seenSplatRevision      = _builtSplatRevision;
    }

    bool FoliageComponent::tryComputeStreamingBounds( AABB& outBox ) const
    {
        const AABB2D region = computeRegion();
        if ( region._max._x <= region._min._x || region._max._y <= region._min._y )
            return false;
        const float32 height = getWorldPosition()._y;
        outBox               = AABB{
            float3{region._min._x, height, region._min._y},
            float3{region._max._x, height, region._max._y}
        };
        return true;
    }

    AABB2D FoliageComponent::computeRegion() const
    {
        const float3 origin = getWorldPosition();
        AABB2D       region;
        if ( _regionSize._x > 0.0f && _regionSize._y > 0.0f )
        {
            region._min = float2{ origin._x - 0.5f * _regionSize._x, origin._z - 0.5f * _regionSize._y };
            region._max = float2{ origin._x + 0.5f * _regionSize._x, origin._z + 0.5f * _regionSize._y };
            return region;
        }
        const TerrainComponent* pTerrain = findUnderlyingTerrain();
        if ( pTerrain != nullptr )
        {
            const TerrainHeightfield& field = pTerrain->getHeightfield();
            region._min                     = float2{ field.getOrigin()._x, field.getOrigin()._z };
            region._max                     = float2{ field.getOrigin()._x + field.getSize()._x, field.getOrigin()._z + field.getSize()._y };
        }
        return region;
    }

    bool FoliageComponent::tryComputeLayerPlacements( uint32 layerIndex, vector<PlacementInstance>& outListInstance ) const
    {
        outListInstance.clear();
        if ( layerIndex >= _listLayer.size() )
            return false;
        const FoliageLayer&     layer    = _listLayer[layerIndex];
        const TerrainComponent* pTerrain = findUnderlyingTerrain();

        const vector<float32>           listWeight    = FoliageComponentInternal::makeMeshWeights( layer );
        const vector<PlacedVolumeShape> listExclusion = collectExclusionShapes();
        if ( pTerrain != nullptr )
        {
            const TerrainPlacementSurface surface( pTerrain->getHeightfield() );
            PlacementScatter::scatter( layer._rule, computeRegion(), &surface, listExclusion, listWeight, outListInstance );
            return true;
        }
        // 지형이 없으면 오너 높이의 평면이다.
        const FlatPlacementSurface flat( getWorldPosition()._y );
        PlacementScatter::scatter( layer._rule, computeRegion(), &flat, listExclusion, listWeight, outListInstance );
        return true;
    }

    void FoliageComponent::releaseCells()
    {
        // 레지스트리에서 한 번에 빼고(배치마다 소멸자가 빼면 목록을 셀 수만큼 접는다) 놓는다. 이미 빠진 배치의 소멸자는 아무것도 하지 않는다.
        if ( _pPrimitiveRegistry != nullptr )
        {
            vector<PrimitiveBatch*> listBatch;
            listBatch.reserve( _listCell.size() );
            for ( Cell& cell : _listCell )
            {
                for ( const unique_ptr<MeshInstanceBatch>& pBatch : cell._listBatch )
                {
                    listBatch.push_back( pBatch.get() );
                }
            }
            _pPrimitiveRegistry->removeInstanceBatches( vector_reference<PrimitiveBatch* const>( listBatch.data(), listBatch.size() ) );
        }
        _listCell.clear();
        _instanceCount = 0;
    }

    bool FoliageComponent::requestLayerMeshes()
    {
        vector<vector<MeshHandle>> listLayerLoad( _listLayer.size() );
        bool                       bAllArrived{ true };
        for ( size_t layerIndex = 0; layerIndex < _listLayer.size(); ++layerIndex )
        {
            for ( const FoliageMesh& foliageMesh : _listLayer[layerIndex]._listMesh )
            {
                listLayerLoad[layerIndex].push_back( MeshCache::requestAssetPath( foliageMesh._meshID.path(), MeshCPUAccess::ReleaseAfterUpload ) );
                bAllArrived = bAllArrived && listLayerLoad[layerIndex].back().isLoading() == false;
            }
        }
        _listLayerMeshLoad = std::move( listLayerLoad );
        return bAllArrived;
    }

    bool FoliageComponent::updateMeshLoadCompletion( Component& component, GameSeconds /*deltaTime*/ )
    {
        // 이 함수를 거는 것은 폴리지 자신뿐이다(`startRebuild`).
        FoliageComponent& self = static_cast<FoliageComponent&>( component );
        for ( const vector<MeshHandle>& listLoad : self._listLayerMeshLoad )
        {
            for ( const MeshHandle& load : listLoad )
            {
                if ( load.isLoading() )
                    return true;
            }
        }
        self.startRebuild( true );
        return self._bWaitingForMeshes == SW_TRUE;
    }

    void FoliageComponent::rebuildFoliage()
    { startRebuild( false ); }

    void FoliageComponent::startRebuild( bool bBackground )
    {
        SW_PROFILE_SCOPE( "GT.Foliage.rebuild" );
        _pPlacementBuild.reset(); // 짓는 중이던 것은 기다려 버린다
        releaseCells();
        _listBuiltLayerShape.clear();
        _lastRebuiltBatchCount = 0;
        if ( _pPrimitiveRegistry == nullptr )
            return;
        for ( const FoliageLayer& layer : _listLayer )
        {
            _listBuiltLayerShape.push_back( FoliageComponentInternal::makeShapeKey( layer ) );
        }
        // 메시는 워커가 읽는다 — 게임 스레드가 디스크를 기다리지 않게 다 올 때까지 셀 없이 두고, 씬 프레임의 도착 단계가 다시 짓는다
        // (언리얼 폴리지 · HISM 도 메시가 스트리밍되기 전에는 그 인스턴스를 그리지 않는다). 셀의 바운드가 메시 반지름을 쓰므로 메시 없이 미리 짓지 않는다.
        _bWaitingForMeshes = requestLayerMeshes() ? SW_FALSE : SW_TRUE;
        if ( _bWaitingForMeshes == SW_TRUE )
        {
            _pPrimitiveRegistry->addAssetWaiter( this, &FoliageComponent::updateMeshLoadCompletion );
            return;
        }
        const TerrainComponent* pTerrain = findUnderlyingTerrain();
        recordBuiltTerrain( pTerrain );
        _builtRegion = computeRegion();

        // 레이어 머티리얼은 레이어마다 자기 인스턴스를 가진다(바람 반응과 페이드가 레이어 값이다). 구간 머티리얼도 레이어 안에서 자기 인스턴스다.
        _listLayerMaterial.clear();
        _listLayerMaterial.reserve( _listLayer.size() );
        for ( const FoliageLayer& layer : _listLayer )
        {
            LayerMaterials materials;
            materials._layer = FoliageComponentInternal::createLayerMaterial( layer._materialPath.path(), layer._tint ); // 필수 칸이라 빈 값은 읽기가 막는다
            materials._listMeshSection.resize( layer._listMesh.size() );
            materials._listMeshImpostor.resize( layer._listMesh.size() ); // 메시가 와야 임포스터 유무를 안다 — 칸은 `beginPrepareLayer` 가 채운다
            materials._listImpostorCard.resize( layer._listMesh.size() );
            materials._listBuiltImpostor.resize( layer._listMesh.size() );
            const size_t layerIndex = _listLayerMaterial.size();
            for ( size_t meshIndex = 0; meshIndex < layer._listMesh.size(); ++meshIndex )
            {
                for ( const MeshSectionMaterial& section : layer._listMesh[meshIndex]._listSection )
                {
                    materials._listMeshSection[meshIndex].push_back( FoliageComponentInternal::createLayerMaterial( section._materialPath, layer._tint ) );
                }
                // 카드 · 머티리얼은 `beginPrepareLayer` 가 같은 로드의 메시로 만든다 — 견줄 값도 같은 로드에서 읽는다.
                if ( meshIndex < _listLayerMeshLoad[layerIndex].size() )
                    materials._listBuiltImpostor[meshIndex] = FoliageComponentInternal::findLoadedImpostor( _listLayerMeshLoad[layerIndex][meshIndex] );
            }
            _listLayerMaterial.push_back( std::move( materials ) );
        }
        launchPlacement( pTerrain, nullptr, bBackground );
    }

    void FoliageComponent::launchPlacement( const TerrainComponent* pTerrain, const AABB2D* pDirtyArea, bool bBackground )
    {
        using Internal = FoliageComponentInternal;
        if ( _pPlacementBuild == nullptr )
            _pPlacementBuild = make_unique<PlacementBuild>();
        _pPlacementBuild->_stopwatch  = Stopwatch{};
        _pPlacementBuild->_pListReady = nullptr; // 앞 배치로 준비하던 셀은 버린다
        _pPlacementBuild->_listPrepared.clear();
        const bool bDefer = bBackground && FrameJob::isBackgroundAvailable();
        _pPlacementBuild->_job.launchBackground( [&]( PlacementBuild::Input& outInput, PlacementBuild::Output& inoutListLayer )
        {
            outInput._listLayer.clear();
            outInput._listLayer.reserve( _listLayer.size() );
            for ( const FoliageLayer& layer : _listLayer )
            {
                outInput._listLayer.push_back( PlacementBuild::LayerInput{ layer._rule, Internal::makeMeshWeights( layer ) } );
            }
            outInput._listExclusionShape = collectExclusionShapes();
            outInput._region             = _builtRegion;
            outInput._dirtyArea          = pDirtyArea != nullptr ? optional<AABB2D>{ *pDirtyArea } : optional<AABB2D>{};
            outInput._flatHeight         = getWorldPosition()._y;
            outInput._cellSize           = MathUtil::max( _cellSize, Internal::kMinCellSize );
            outInput._bRefresh           = _listCell.empty() == false;
            if ( bDefer == false )
            {
                // 그 자리에서 끝낸다. 지형을 고칠 스레드가 여기 있으므로 사본이 필요 없다.
                PlacementBuild::compute( outInput, pTerrain != nullptr ? &pTerrain->getHeightfield() : nullptr, inoutListLayer );
                if ( prepareCells( inoutListLayer, FrameTimeBudget{} ) ) // 예산이 없어 늘 다 만든다
                    applyPlacement( inoutListLayer );
                PlacementBuild::keepOnlyCandidates( outInput, inoutListLayer );
                return false;
            }
            if ( pTerrain != nullptr )
                outInput._heightfield = pTerrain->getHeightfield();
            return true;
        } );
    }

    bool FoliageComponent::isPlacementBuilding() const
    { return _pPlacementBuild != nullptr && ( _pPlacementBuild->_pListReady != nullptr || _pPlacementBuild->_job.getFrameJob()->isPending() ); }

    bool FoliageComponent::tryFinishPlacement()
    { return continuePlacement( FrameTimeBudget{} ); }

    bool FoliageComponent::continuePlacement( const FrameTimeBudget& budget )
    {
        if ( isPlacementBuilding() == false )
            return true;
        PlacementBuild& build = *_pPlacementBuild;
        if ( build._pListReady == nullptr )
        {
            if ( build._job.isDone() == false )
                return false;
            build._pListReady = build._job.finish(); // 넘긴 일이 있으므로(`isPlacementBuilding`) 비지 않는다
        }
        if ( prepareCells( *build._pListReady, budget ) == false )
            return false;
        applyPlacement( *build._pListReady );
        build._pListReady = nullptr;
        build._job.launchBackground( []( PlacementBuild::Input& inoutInput, PlacementBuild::Output& inoutListLayer )
        {
            PlacementBuild::keepOnlyCandidates( inoutInput, inoutListLayer );
            return false;
        } );
        return true;
    }

    void FoliageComponent::applyPlacement( const vector<PlacementLayer>& listLayer )
    {
        SW_PROFILE_SCOPE( "GT.Foliage.apply" );
        for ( uint32 layerIndex = 0; layerIndex < listLayer.size(); ++layerIndex )
        {
            if ( listLayer[layerIndex]._bCellOutOfRange )
            {
                SW_LOG_ERROR_ID( "FoliageComponent.FoliageCellOutOfRange", "Foliage layer '%#' is not built - an instance lies outside the int32 cell range", _listLayer[layerIndex]._name.c_str() );
                continue;
            }
            vector<Cell>& listAddedCell = _pPlacementBuild->_listPrepared[layerIndex]._listAddedCell;
            for ( Cell& cell : listAddedCell )
            {
                // 준비하는 사이 바뀔 수 있는 값은 걸 때 싣는다.
                for ( const unique_ptr<MeshInstanceBatch>& pBatch : cell._listBatch )
                {
                    pBatch->setOwnerComponent( this, _renderFlags );
                }
                if ( _listCutArea.empty() == false )
                    applyCuts( cell ); // 지형 편집 · 다시 읽기로 다시 만든 셀도 벤 자리는 벤 채다
                for ( const unique_ptr<MeshInstanceBatch>& pBatch : cell._listBatch )
                {
                    _pPrimitiveRegistry->addInstanceBatch( pBatch.get() );
                }
            }
            releaseLayerCells( layerIndex );
            for ( Cell& cell : listAddedCell )
            {
                _lastRebuiltBatchCount += static_cast<uint32>( cell._listBatch.size() );
                _listCell.push_back( std::move( cell ) );
            }
        }
        _pPlacementBuild->_listPrepared.clear();
        _instanceCount = 0;
        for ( const Cell& cell : _listCell )
        {
            _instanceCount += cell._instanceCount;
        }
        updateCutInstanceCount();
        const int64 elapsedMicros = _pPlacementBuild->_stopwatch.getElapsed().toMicroseconds();
        if ( _pPlacementBuild->_job.getInput()._bRefresh )
        {
            SW_LOG_INFO_ID( "FoliageComponent.FoliageRefreshedCellBatches", "Foliage: refreshed %# of %# cell batches after a terrain edit (%# instances, %# us)", _lastRebuiltBatchCount, static_cast<uint32>( _listCell.size() ),
                            _instanceCount, elapsedMicros );
            return;
        }
        SW_LOG_INFO_ID( "FoliageComponent.FoliageInstancesCellBatches", "Foliage: %# instances in %# cell batches across %# layers (%# us, %#)", _instanceCount, static_cast<uint32>( _listCell.size() ),
                        static_cast<uint32>( _listLayer.size() ), elapsedMicros, _bBuiltOnTerrain == SW_TRUE ? "on terrain" : "flat" );
    }

    bool FoliageComponent::hasStaleImpostor() const
    {
        using Internal = FoliageComponentInternal;
        if ( _bWaitingForMeshes == SW_TRUE )
            return false;
        const size_t layerCount = MathUtil::min( _listLayer.size(), MathUtil::min( _listLayerMaterial.size(), _listLayerMeshLoad.size() ) );
        for ( size_t layerIndex = 0; layerIndex < layerCount; ++layerIndex )
        {
            if ( _listLayer[layerIndex]._impostorStart <= 0.0f )
                continue;
            const vector<MeshHandle>&   listLoad  = _listLayerMeshLoad[layerIndex];
            const vector<MeshImpostor>& listBuilt = _listLayerMaterial[layerIndex]._listBuiltImpostor;
            for ( size_t meshIndex = 0; meshIndex < listLoad.size() && meshIndex < listBuilt.size(); ++meshIndex )
            {
                if ( Internal::isSameImpostor( Internal::findLoadedImpostor( listLoad[meshIndex] ), listBuilt[meshIndex] ) == false )
                    return true;
            }
        }
        return false;
    }

    vector<PlacedVolumeShape> FoliageComponent::collectExclusionShapes() const
    {
        vector<PlacedVolumeShape> listExclusion;
        const GameObjectManager*  pManager = findManager();
        if ( pManager != nullptr )
            MaskVolumeComponent::collectPlacedShapes( *pManager, MaskChannel::Placement, listExclusion );
        return listExclusion;
    }

    bool FoliageComponent::prepareCells( const vector<PlacementLayer>& listLayer, const FrameTimeBudget& budget )
    {
        SW_PROFILE_SCOPE( "GT.Foliage.prepareCells" );
        vector<PlacementBuild::PreparedLayer>& listPrepared = _pPlacementBuild->_listPrepared;
        bool                                   bAdvanced{ false }; // 셀을 하나는 만들었다
        for ( size_t layerIndex = listPrepared.empty() ? 0 : listPrepared.size() - 1; layerIndex < listLayer.size(); ++layerIndex )
        {
            const uint32 layerNumber = static_cast<uint32>( layerIndex );
            if ( layerIndex == listPrepared.size() )
                beginPrepareLayer( layerNumber );
            const PlacementLayer&          placement = listLayer[layerIndex];
            PlacementBuild::PreparedLayer& prepared  = listPrepared[layerIndex];
            for ( ; prepared._nextGroup < placement._listCell.size(); ++prepared._nextGroup )
            {
                if ( bAdvanced && budget.isExhausted() )
                    return false;
                const PlacementLayer::CellGroup& group     = placement._listCell[prepared._nextGroup];
                const uint32                     meshIndex = group._key._meshIndex;
                if ( meshIndex >= prepared._listMesh.size() || prepared._listMesh[meshIndex] == nullptr )
                    continue; // 얻지 못한 메시의 인스턴스는 그리지 않는다
                // 내용 해시가 같은 셀은 그대로 두고(레지스트리도 그대로), 다른 셀만 새 배치로 바꾼다.
                const auto iter       = prepared._mapKeyToCell.find( group._key );
                const bool bUnchanged = iter != prepared._mapKeyToCell.end() && _listCell[iter->second]._contentHash == group._contentHash;
                if ( bUnchanged )
                {
                    _listCell[iter->second]._bKeep = SW_TRUE;
                    continue;
                }
                prepared._listAddedCell.push_back( makeCell( layerNumber, group._key, group._contentHash, placement._listInstance, group._listInstanceIndex, prepared._listMesh[meshIndex],
                                                             prepared._listMeshRadius[meshIndex] ) );
                bAdvanced = true;
            }
        }
        return true;
    }

    void FoliageComponent::beginPrepareLayer( uint32 layerIndex )
    {
        using Internal                                = FoliageComponentInternal;
        PlacementBuild::PreparedLayer& prepared       = _pPlacementBuild->_listPrepared.emplace_back();
        vector<shared_ptr<Mesh>>&      listMesh       = prepared._listMesh;
        vector<float32>&               listMeshRadius = prepared._listMeshRadius;
        // 레이어 목록이 짓기 뒤에 바뀌었으면(편집 — 그때는 `onPropertyChanged` 가 다시 짓는다) 로드가 없다. 내장 도형만 얻고 나머지는 경고로 건너뛴다.
        const vector<MeshHandle> listNoLoad{};
        Internal::resolveLayerMeshes( _listLayer[layerIndex], layerIndex < _listLayerMeshLoad.size() ? _listLayerMeshLoad[layerIndex] : listNoLoad, listMesh, listMeshRadius );
        // 임포스터를 켠 레이어는 임포스터가 있는 메시마다 머티리얼 · 카드를 한 번 만든다(메시 LOD 사슬의 마지막 단계 — `MeshImpostor`).
        const FoliageLayer& layer = _listLayer[layerIndex];
        if ( layerIndex < _listLayerMaterial.size() && layer._impostorStart > 0.0f )
        {
            LayerMaterials& materials = _listLayerMaterial[layerIndex];
            for ( size_t meshIndex = 0; meshIndex < listMesh.size() && meshIndex < materials._listMeshImpostor.size(); ++meshIndex )
            {
                const Mesh* pMesh        = listMesh[meshIndex].get();
                const bool  bHasImpostor = pMesh != nullptr && pMesh->hasImpostor();
                if ( bHasImpostor == false || materials._listMeshImpostor[meshIndex] != nullptr )
                    continue;
                materials._listImpostorCard[meshIndex] = pMesh->getImpostor().createCard();
                if ( materials._listImpostorCard[meshIndex] != nullptr )
                    materials._listMeshImpostor[meshIndex] = Internal::createImpostorMaterial( layer, pMesh->getImpostor(), layer._listMesh[meshIndex]._meshID.path() );
            }
        }
        // 이 레이어의 지금 셀을 키로 찾는다. 셀 목록은 다 준비해 걸 때까지 그대로라 번호가 남는다.
        for ( uint32 cellIndex = 0; cellIndex < _listCell.size(); ++cellIndex )
        {
            Cell& cell = _listCell[cellIndex];
            if ( cell._layerIndex != layerIndex )
                continue;
            cell._bKeep = SW_FALSE;
            prepared._mapKeyToCell.emplace( cell._key, cellIndex );
        }
    }

    bool FoliageComponent::isTouchedByCut( const float3& root, float32 height, const float3& center, float32 radius )
    {
        const float32 offsetX = root._x - center._x;
        const float32 offsetZ = root._z - center._z;
        const bool    bNear   = offsetX * offsetX + offsetZ * offsetZ <= radius * radius;
        return bNear && center._y + radius >= root._y && center._y - radius <= root._y + height;
    }

    bool FoliageComponent::isCellReached( const Cell& cell, const float3& center, float32 radius )
    {
        return ( cell._center - center ).getLength() <= cell._radius + radius;
    }

    void FoliageComponent::applyCuts( Cell& cell ) const
    {
        const FoliageLayer& layer = _listLayer[cell._layerIndex];
        if ( layer._bAllowCut == false )
            return;
        const float3           origin = getWorldPosition();
        vector<const CutArea*> listNear;
        for ( const CutArea& area : _listCutArea )
        {
            if ( isCellReached( cell, origin + area._offset, area._radius ) )
                listNear.push_back( &area );
        }
        for ( uint32 entry = 0; entry < cell._instanceCount; ++entry )
        {
            const float4x4& world  = cell._listBatch.front()->getEntry( entry )._world;
            const float32   height = FoliageComponentInternal::computePlantHeight( layer, world );
            bool            bCut   = false;
            for ( const CutArea* pArea : listNear )
            {
                bCut = bCut || isTouchedByCut( world.getTranslation(), height, origin + pArea->_offset, pArea->_radius );
            }
            for ( const unique_ptr<MeshInstanceBatch>& pBatch : cell._listBatch )
            {
                pBatch->setEntryVisible( entry, bCut == false );
            }
        }
    }

    void FoliageComponent::updateCutInstanceCount()
    {
        _cutInstanceCount = 0;
        for ( const Cell& cell : _listCell )
        {
            for ( uint32 entry = 0; entry < cell._instanceCount && cell._listBatch.empty() == false; ++entry )
            {
                _cutInstanceCount += cell._listBatch.front()->isEntryVisible( entry ) ? 0u : 1u;
            }
        }
    }

    uint32 FoliageComponent::cut( const float3& center, float32 radius )
    {
        uint32 newlyCutCount = 0;
        for ( Cell& cell : _listCell )
        {
            const FoliageLayer& layer  = _listLayer[cell._layerIndex];
            const bool          bReach = layer._bAllowCut && isCellReached( cell, center, radius );
            if ( bReach == false )
                continue;
            for ( uint32 entry = 0; entry < cell._instanceCount; ++entry )
            {
                if ( cell._listBatch.front()->isEntryVisible( entry ) == false )
                    continue;
                const float4x4& world  = cell._listBatch.front()->getEntry( entry )._world;
                const float32   height = FoliageComponentInternal::computePlantHeight( layer, world );
                if ( isTouchedByCut( world.getTranslation(), height, center, radius ) == false )
                    continue;
                for ( const unique_ptr<MeshInstanceBatch>& pBatch : cell._listBatch )
                {
                    pBatch->setEntryVisible( entry, false );
                }
                ++newlyCutCount;
            }
        }
        // 새로 벤 것이 있는 자리만 적는다 — 같은 자리를 거듭 베어도 목록이 자라지 않는다.
        if ( newlyCutCount > 0 )
        {
            const float3 offset = center - getWorldPosition();
            // 새 구 안에 든 옛 자리는 지운다 — 새 자리가 더 오래 베어 두므로 잃는 것이 없고, 겹쳐 베기로 목록이 자라지 않는다.
            (void)VectorUtil::removeIf( _listCutArea, [&offset, radius]( const CutArea& area )
            { return ( area._offset - offset ).getLength() + area._radius <= radius; } );
            _listCutArea.push_back( CutArea{ offset, radius, Countdown{ _regrow } } );
        }
        _cutInstanceCount += newlyCutCount;
        return newlyCutCount;
    }

    void FoliageComponent::serializeState( StateIO& io )
    {
        io.reflected( *this ); // 거절된 읽기는 `StateReadMode::OrRevert` 가 읽기 전 벤 자리로 되돌린다
    }

    void FoliageComponent::onStateApplied( bool bRestored )
    {
        if ( bRestored == false )
            return; // 벤 자리는 지금 값 그대로다
        for ( Cell& cell : _listCell )
        {
            applyCuts( cell );
        }
        updateCutInstanceCount();
    }

    uint32 FoliageComponent::cutAll( GameObjectManager& manager, const float3& center, float32 radius )
    {
        uint32 cutCount = 0;
        for ( FoliageComponent* pFoliage : manager.getComponentRegistry().getAll<FoliageComponent>() )
        {
            if ( pFoliage->isActiveInHierarchy() )
                cutCount += pFoliage->cut( center, radius );
        }
        return cutCount;
    }

    void FoliageComponent::updateRegrow( float32 deltaTime )
    {
        if ( _regrow <= Duration::zero() || _listCutArea.empty() )
            return;
        size_t          keptCount = 0;
        vector<CutArea> listExpired;
        for ( CutArea& area : _listCutArea )
        {
            (void)area._remaining.update( GameSeconds{ deltaTime } );
            if ( area._remaining.isActive() )
                _listCutArea[keptCount++] = area;
            else
                listExpired.push_back( area );
        }
        if ( listExpired.empty() )
            return;
        _listCutArea.resize( keptCount );
        // 만료한 구가 닿는 셀만 다시 맞춘다.
        const float3 origin = getWorldPosition();
        for ( Cell& cell : _listCell )
        {
            const bool bReached = ContainerUtil::containsIf( listExpired, [&cell, &origin]( const CutArea& area )
            { return isCellReached( cell, origin + area._offset, area._radius ); } );
            if ( bReached )
                applyCuts( cell );
        }
        updateCutInstanceCount();
    }

    FoliageComponent::Cell FoliageComponent::makeCell( uint32 layerIndex, const CellKey& key, uint64 contentHash, const vector<PlacementInstance>& listInstance,
                                                       const vector<uint32>& listIndex, const shared_ptr<Mesh>& mesh, float32 meshRadius )
    {
        const uint32        meshIndex   = key._meshIndex;
        const FoliageLayer& layer       = _listLayer[layerIndex];
        const FoliageMesh&  foliageMesh = layer._listMesh[meshIndex];
        LayerMaterials&     materials   = _listLayerMaterial[layerIndex];
        const uint32        entryCount  = static_cast<uint32>( listIndex.size() );
        Cell                cell;
        cell._layerIndex    = layerIndex;
        cell._key           = key;
        cell._contentHash   = contentHash;
        cell._instanceCount = entryCount;
        // 구간 없는 메시는 레이어 머티리얼로 메시 전체를, 구간 있는 메시는 구간마다 자기 머티리얼로 그 구간만(검사는 `resolveLayerMeshes` 가 했다).
        if ( foliageMesh._listSection.empty() )
            cell._listBatch.push_back( sw::make_unique<MeshInstanceBatch>( mesh, materials._layer->getMaterial(), materials._layer->getInstance(), entryCount, ProcessorType::CPU ) );
        for ( size_t sectionIndex = 0; sectionIndex < foliageMesh._listSection.size(); ++sectionIndex )
        {
            const CachedMaterialInstance& material = *materials._listMeshSection[meshIndex][sectionIndex];
            cell._listBatch.push_back( sw::make_unique<MeshInstanceBatch>( mesh, material.getMaterial(), material.getInstance(), entryCount, ProcessorType::CPU ) );
            cell._listBatch.back()->setDrawSection( hashed_string( foliageMesh._listSection[sectionIndex]._sectionName.c_str() ) );
        }
        // 임포스터 배치는 마지막에 둔다 — 같은 항목(행렬 · 밝기 · 벤 자리)을 받고, 보이기는 셀 거리로 메시 배치와 바꾼다(`updateView`). 처음에는 메시를 그린다.
        const bool bImpostor = meshIndex < materials._listMeshImpostor.size() && materials._listMeshImpostor[meshIndex] != nullptr;
        if ( bImpostor )
        {
            const CachedMaterialInstance& impostor = *materials._listMeshImpostor[meshIndex];
            cell._listBatch.push_back( sw::make_unique<MeshInstanceBatch>( materials._listImpostorCard[meshIndex], impostor.getMaterial(), impostor.getInstance(), entryCount, ProcessorType::CPU ) );
            cell._listBatch.back()->setVisible( false );
            cell._bHasImpostor = SW_TRUE;
        }
        AABB    bounds = AABB::empty();
        float32 maxScale{ 0.0f };
        for ( uint32 entry = 0; entry < entryCount; ++entry )
        {
            const PlacementInstance& instance = listInstance[listIndex[entry]];
            const float4x4           world    = PlacementScatter::makeWorldMatrix( instance, float3::Zero );
            // 밝기 흔들기는 인스턴스 색 필드로 한다(머티리얼을 가르지 않는다).
            const float32             shade = 1.0f - layer._tintVariation * PlacementScatter::toUnit( instance._hash );
            const InstanceSpriteFrame sprite{
                float4{ 0.0f,  0.0f,  1.0f, 1.0f},
                float4{shade, shade, shade, 1.0f}
            };
            for ( const unique_ptr<MeshInstanceBatch>& pBatch : cell._listBatch )
            {
                pBatch->setWorld( entry, world );
                pBatch->setLocalBoundsRadius( entry, meshRadius );
                pBatch->setSprite( entry, sprite );
            }
            bounds   = bounds.unionWith( world.getTranslation() );
            maxScale = MathUtil::max( maxScale, instance._scale );
        }
        cell._center = bounds.getCenter();
        cell._radius = bounds.getExtents().getLength() + meshRadius * maxScale;
        return cell;
    }

    void FoliageComponent::releaseLayerCells( uint32 layerIndex )
    {
        if ( _pPrimitiveRegistry != nullptr )
        {
            vector<PrimitiveBatch*> listRemoved;
            for ( size_t cellIndex = 0; cellIndex < _listCell.size(); ++cellIndex )
            {
                if ( _listCell[cellIndex]._layerIndex != layerIndex || _listCell[cellIndex]._bKeep == SW_TRUE )
                    continue;
                for ( const unique_ptr<MeshInstanceBatch>& pBatch : _listCell[cellIndex]._listBatch )
                {
                    listRemoved.push_back( pBatch.get() );
                }
            }
            _pPrimitiveRegistry->removeInstanceBatches( vector_reference<PrimitiveBatch* const>( listRemoved.data(), listRemoved.size() ) );
        }
        size_t keptCount{ 0 };
        for ( size_t cellIndex = 0; cellIndex < _listCell.size(); ++cellIndex )
        {
            const bool bKeep = _listCell[cellIndex]._layerIndex != layerIndex || _listCell[cellIndex]._bKeep == SW_TRUE;
            if ( bKeep == false )
                continue;
            if ( keptCount != cellIndex )
                _listCell[keptCount] = std::move( _listCell[cellIndex] );
            ++keptCount;
        }
        _listCell.resize( keptCount );
    }

    void FoliageComponent::updateView( const float3& viewPosition, bool bKeepHysteresis )
    {
        using Internal = FoliageComponentInternal;
        // 메시 → 임포스터로 가는 쪽은 바로, 돌아오는 쪽은 메시 LOD 와 같은 여유를 두고 바꾼다 — 경계에 선 카메라가 셀을 프레임마다 바꾸지 않게.
        const float32 hysteresis = bKeepHysteresis ? MeshLODSettings::getLoaded( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>() )._refineHysteresis : 0.0f;
        for ( Cell& cell : _listCell )
        {
            const FoliageLayer& layer    = _listLayer[cell._layerIndex];
            const float32       distance = ( cell._center - viewPosition ).getLength() - cell._radius;
            const bool          bInRange = distance < layer._fadeEnd;
            if ( cell._bHasImpostor == SW_TRUE )
            {
                const float32 switchDistance = cell._bShowImpostor == SW_TRUE ? layer._impostorStart / ( 1.0f + hysteresis ) : layer._impostorStart;
                cell._bShowImpostor          = distance > switchDistance ? SW_TRUE : SW_FALSE;
            }
            const size_t meshBatchCount = cell._listBatch.size() - ( cell._bHasImpostor == SW_TRUE ? 1u : 0u );
            for ( size_t batchIndex = 0; batchIndex < cell._listBatch.size(); ++batchIndex )
            {
                const bool bImpostorBatch = batchIndex >= meshBatchCount;
                const bool bShowImpostor  = cell._bShowImpostor == SW_TRUE;
                cell._listBatch[batchIndex]->setVisible( bInRange && bImpostorBatch == bShowImpostor );
            }
        }
        const GameObjectManager* pManager = findManager();
        WindSettings             wind;
        if ( pManager != nullptr )
            (void)WindComponent::tryGetWind( *pManager, wind ); // 없으면 기본 바람
        for ( uint32 layerIndex = 0; layerIndex < _listLayerMaterial.size() && layerIndex < _listLayer.size(); ++layerIndex )
        {
            const Internal::ViewMaterialNames& names          = Internal::getViewMaterialNames();
            const FoliageLayer&                layer          = _listLayer[layerIndex];
            const auto                         applyLayerView = [&]( CachedMaterialInstance& material )
            {
                // 머티리얼 값은 VS 가 읽는다(foliage.hlsl). x 와 y 는 방향, z 는 세기 × 반응이다. 바람 시간 · 카메라 위치 · 휘게 하는 구는 모든 식생에 같은 값이라 전역 상수다(`SceneEnvironmentSubsystem::collectMaterialGlobals`) —
                // 여기 실으면 바람이 그대로여도 매 프레임 레이어 · 구간마다 사본을 다시 만든다.
                material.setVector( names._windParams, float4{ wind._direction._x, wind._direction._y, wind._strength * layer._windResponse, 0.0f } );
                // x = 흔들림 주파수, y = 돌풍 세기 × 반응, z = 돌풍 주파수, w = 흔들림이 다 차는 높이
                material.setVector( names._windWave, float4{ wind._swayFrequency, wind._gustStrength * layer._windResponse, wind._gustFrequency, layer._swayHeight } );
                // x 와 y = 페이드 시작 · 끝, z = 휘게 하는 세기
                material.setVector( names._fadeParams, float4{ layer._fadeStart, layer._fadeEnd, layer._bendStrength, 0.0f } );
            };
            // 구간 없는 메시의 머티리얼과 구간 머티리얼 모두 — 바람 · 페이드는 레이어 값이다.
            LayerMaterials& materials = _listLayerMaterial[layerIndex];
            applyLayerView( *materials._layer );
            for ( vector<unique_ptr<CachedMaterialInstance>>& listSectionMaterial : materials._listMeshSection )
            {
                for ( unique_ptr<CachedMaterialInstance>& pMaterial : listSectionMaterial )
                {
                    applyLayerView( *pMaterial );
                }
            }
            // 임포스터는 흔들리지 않는다(먼 거리). 페이드와 뿌리 그늘 높이(메시의 흔들림 높이 — 메시 LOD 와 같은 밝기)만 레이어 값이다.
            for ( unique_ptr<CachedMaterialInstance>& pImpostor : materials._listMeshImpostor )
            {
                if ( pImpostor != nullptr )
                    pImpostor->setVector( names._fadeParams, float4{ layer._fadeStart, layer._fadeEnd, layer._swayHeight, 0.0f } );
            }
        }
    }

    SW_COMPONENT_STATE_CODEC( FoliageComponent )
    SW_STATIC_REGISTRATION( NavGeometryContribution, FoliageComponent, "FoliageComponent", &TypeCastUtil::findStaticType<FoliageComponent>, &FoliageComponentInternal::contributeNavGeometry );
} // namespace sw
