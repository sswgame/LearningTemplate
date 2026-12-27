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
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Material/MaterialStandardProperty.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Visual/MeshInstanceBatch.h"
#include "Engine/Rendering/Visual/MeshLODSettings.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/World/Environment/EnvironmentMaterial.h"
#include "Engine/World/Environment/EnvironmentUtil.h"
#include "Engine/World/Environment/Mask/MaskVolumeComponent.h"
#include "Engine/World/Environment/Terrain/TerrainComponent.h"
#include "Engine/World/Navigation/NavMeshGeometry.h"
#include "Engine/World/Navigation/NavPath.h"
#include "Engine/World/Navigation/Scene/NavGeometryContributorRegistry.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/World/Physics/Field/WindComponent.h"

#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    namespace
    {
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
                vector<float32> weights;
                weights.reserve( layer._meshes.size() );
                for ( const FoliageMesh& mesh : layer._meshes )
                {
                    weights.push_back( mesh._weight );
                }
                return weights;
            }

            /**
             * @brief 레이어의 메시를 로드(@p loads — `requestLayerMeshes` 가 다 받았다)에서 얻어 메시마다 원점 반지름과 함께 채웁니다.
             *        얻지 못한 메시는 nullptr 로 두고(그 인스턴스는 건너뛴다) 경고한다. 구간 목록이 메시와 맞지 않는 메시도 nullptr 로 두고 오류다(`validateMeshSections`).
             */
            static void acquireLayerMeshes( const FoliageLayer& layer, const vector<MeshHandle>& loads, vector<shared_ptr<Mesh>>& outMeshes, vector<float32>& outRadii )
            {
                for ( size_t meshIndex = 0; meshIndex < layer._meshes.size(); ++meshIndex )
                {
                    const FoliageMesh& foliageMesh = layer._meshes[meshIndex];
                    const MeshHandle   load        = meshIndex < loads.size() ? loads[meshIndex] : MeshHandle{};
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
                    outRadii.push_back( mesh != nullptr ? computeOriginRadius( *mesh ) : 0.0f );
                    outMeshes.push_back( std::move( mesh ) );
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
            static unique_ptr<EnvironmentMaterial> createImpostorMaterial( const FoliageLayer& layer, const MeshImpostor& impostor, string_view meshPath )
            {
                unique_ptr<EnvironmentMaterial> pMaterial = sw::make_unique<EnvironmentMaterial>();
                (void)pMaterial->acquire( engine::getSubsystem<EngineDefaultAssets>()._impostorMaterial.get() );
                if ( pMaterial->getInstance() != nullptr )
                    impostor.applyMaterialParameters( *pMaterial->getInstance(), meshPath, layer._tint.toLinear() );
                return pMaterial;
            }

            /** @brief 배치 하나가 그리는 삼각형 수입니다(그릴 구간, 없으면 메시 LOD 0 전체 × 보이는 항목). 메시나 구간이 없으면 0 입니다. */
            static uint64 countBatchTriangles( const MeshInstanceBatch& batch, uint32 entryCount )
            {
                const Mesh* pMesh = batch.getRawMesh();
                if ( pMesh == nullptr || batch.isVisible() == false )
                    return 0;
                uint32 indexCount = pMesh->getIndexCount();
                if ( batch.getDrawSection().empty() == false )
                {
                    const optional<uint32> sectionIndex = pMesh->findSectionIndex( batch.getDrawSection() );
                    indexCount                          = sectionIndex.has_value() ? pMesh->getSections()[*sectionIndex]._indexCount : 0u;
                }
                uint64 visibleEntryCount = 0;
                for ( uint32 entry = 0; entry < entryCount; ++entry )
                {
                    visibleEntryCount += batch.isEntryVisible( entry ) ? 1u : 0u;
                }
                return static_cast<uint64>( indexCount / 3u ) * visibleEntryCount;
            }

            /** @brief 머티리얼 @p path 를 잡고 레이어 색(선형으로 푼 값)을 싣습니다(못 잡으면 씬 기본 머티리얼 — 경고는 안에서). */
            static unique_ptr<EnvironmentMaterial> createLayerMaterial( string_view path, const SRGBColor& tint )
            {
                unique_ptr<EnvironmentMaterial> pMaterial = sw::make_unique<EnvironmentMaterial>();
                (void)pMaterial->acquire( path );
                pMaterial->setVector( MaterialStandardPropertyInfo::makeName( MaterialStandardProperty::Tint ), tint.toLinear() );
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

            /**
             * @brief 인스턴스를 메시마다 셀마다 묶습니다. 메시를 얻지 못한 인스턴스는 뺀다.
             * @details 키 순서로 돌므로 새 셀을 등록하는 차례가 결정적이다. 셀 번호가 int32 를 넘는 자리면 오류다.
             */
            static expected<map<FoliageCellKey, vector<uint32>>> groupByCell( const vector<PlacementInstance>& instances, const vector<shared_ptr<Mesh>>& meshes, float32 cellSize )
            {
                map<FoliageCellKey, vector<uint32>> cellToInstance;
                for ( uint32 instanceIndex = 0; instanceIndex < instances.size(); ++instanceIndex )
                {
                    const PlacementInstance& instance            = instances[instanceIndex];
                    const bool               bMissingFoliageMesh = instance._entryIndex < 0 || static_cast<size_t>( instance._entryIndex ) >= meshes.size() || meshes[static_cast<size_t>( instance._entryIndex )] == nullptr;
                    if ( bMissingFoliageMesh )
                        continue;
                    const optional<int32> cellX = toCellIndex( MathUtil::floor( instance._planePosition._x / cellSize ) );
                    const optional<int32> cellZ = toCellIndex( MathUtil::floor( instance._planePosition._y / cellSize ) );
                    if ( cellX.has_value() == false || cellZ.has_value() == false )
                        return unexpected( Error{ ErrorType::InvalidArgument, "an instance lies outside the int32 cell range" } );
                    cellToInstance[FoliageCellKey{ static_cast<uint32>( instance._entryIndex ), *cellX, *cellZ }].push_back( instanceIndex );
                }
                return cellToInstance;
            }

            /** @brief 셀 하나의 인스턴스들(@p indices 순서)의 내용 해시입니다. 같으면 셀 배치를 다시 만들지 않는다. */
            static uint64 computeCellHash( const vector<PlacementInstance>& instances, const vector<uint32>& indices )
            {
                Hasher hasher;
                for ( const uint32 instanceIndex : indices )
                {
                    const PlacementInstance& instance = instances[instanceIndex];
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
                vector<PlacementInstance> instances;
                for ( uint32 layerIndex = 0; layerIndex < foliage.getLayerCount(); ++layerIndex )
                {
                    const FoliageLayer& layer = foliage.getLayer( layerIndex );
                    if ( layer._navBlockRadius <= 0.0f )
                        continue;
                    if ( foliage.computeLayerPlacements( layerIndex, instances ) == false )
                        continue;
                    const float3 halfExtents{ layer._navBlockRadius, layer._navBlockHeight * 0.5f, layer._navBlockRadius };
                    for ( const PlacementInstance& instance : instances )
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

    FoliageComponent::FoliageComponent( GameObject& owner )
        : SceneComponent{ owner }
        , _cellList{}
        , _layerMaterials{}
        , _layerCandidates{}
        , _builtLayerShapes{}
        , _layerMeshLoads{}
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
        releaseCells();
        _layerMaterials.clear();
        _layerCandidates.clear();
        _layerMeshLoads.clear();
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
        const TaskSubsystem*     pTaskManager   = engine::findSubsystem<TaskSubsystem>(); // 선택: 작업 시스템 없는 호스트(테스트)는 한 스레드다
        const GameObjectManager* pManager       = findManager();
        const bool               bOffMainThread = pTaskManager != nullptr && pTaskManager->isMainThread() == false;
        if ( bOffMainThread && pManager != nullptr )
        {
            pManager->deferPostTickOnComponent( *this, []( FoliageComponent& foliage )
            { foliage.rebuildFoliage(); } );
            return;
        }
        rebuildFoliage();
    }

    void FoliageComponent::onBeginPlay()
    {
        SceneComponent::onBeginPlay();
        // 로드 순서상 지형이 뒤에 생성되면 처음 계산은 평면 위에서 했다. 모두 생성된 지금 지형을 다시 찾는다. 레지스트리를 바꾸므로 틱 뒤에 한다.
        // 시작 때 한 번이라 틱 뒤 큐에 둔다 — 매 프레임 지형 따라가기는 씬 서브시스템(`FoliageTerrainFollowerSubsystem`)이 한다.
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr || _bBuiltOnTerrain == SW_TRUE )
            return;
        pManager->executeOrDeferPostTickOnComponent( *this, []( FoliageComponent& foliage )
        { foliage.rebuildFoliage(); } );
    }

    void FoliageComponent::onPropertyChanged( PropertyName propertyName )
    {
        SceneComponent::onPropertyChanged( propertyName );
        // 패스 · 레이어 값은 지금 셀에 바로 싣는다. 다시 짓기는 내용이 같은 셀을 그대로 둔다.
        for ( Cell& cell : _cellList )
        {
            for ( const unique_ptr<MeshInstanceBatch>& pBatch : cell._batches )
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
        if ( propertyName == SW_PROPERTY_NAME( FoliageComponent, _layers ) && tryApplyLayerValues() )
            return;
        rebuildFoliage();
    }

    bool FoliageComponent::tryApplyLayerValues()
    {
        if ( _builtLayerShapes.size() != _layers.size() )
            return false;
        for ( size_t layerIndex = 0; layerIndex < _layers.size(); ++layerIndex )
        {
            if ( FoliageComponentInternal::makeShapeKey( _layers[layerIndex] ) != _builtLayerShapes[layerIndex] )
                return false;
        }
        // 페이드 · 바람 반응 · 휘는 세기는 `updateView` 가 틱마다 레이어에서 읽는다. 색만 여기서 싣는다. 메시를 기다리는 중이면 다시 짓기가 새 값을 읽는다.
        const hashed_string tintName = MaterialStandardPropertyInfo::makeName( MaterialStandardProperty::Tint );
        for ( size_t layerIndex = 0; layerIndex < MathUtil::min( _layers.size(), _layerMaterials.size() ); ++layerIndex )
        {
            const float4    tint      = _layers[layerIndex]._tint.toLinear();
            LayerMaterials& materials = _layerMaterials[layerIndex];
            if ( materials._layer != nullptr )
                materials._layer->setVector( tintName, tint );
            for ( vector<unique_ptr<EnvironmentMaterial>>& sectionList : materials._meshSections )
            {
                for ( unique_ptr<EnvironmentMaterial>& pSection : sectionList )
                {
                    pSection->setVector( tintName, tint );
                }
            }
            for ( unique_ptr<EnvironmentMaterial>& pImpostor : materials._meshImpostors )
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
        // 배치는 영역에 상대적이라 그대로다 — 지은 셀과 영역만 옮긴다(셀 키 · 내용 해시는 다음 다시 계산 때 새 자리로 갈린다).
        for ( Cell& cell : _cellList )
        {
            cell._center += delta;
            for ( const unique_ptr<MeshInstanceBatch>& pBatch : cell._batches )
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
    }

    void FoliageComponent::markCellsDirty()
    {
        for ( Cell& cell : _cellList )
        {
            for ( const unique_ptr<MeshInstanceBatch>& pBatch : cell._batches )
            {
                pBatch->markAllEntriesDirty();
            }
        }
    }

    expected<void> FoliageComponent::validateMeshSections( const FoliageMesh& foliageMesh, const Mesh& mesh )
    {
        const vector<MeshSection>& meshSections = mesh.getSections();
        utf8                       counts[constant::buffer::kMax64]{};
        if ( foliageMesh._sections.empty() )
        {
            if ( meshSections.empty() )
                return {};
            formatTruncated( counts, constant::buffer::kMax64, "%# sections", static_cast<uint32>( meshSections.size() ) );
            return unexpected( Error{ ErrorType::InvalidArgument, "the mesh has sections - list each one with its material (_sections)", counts } );
        }
        if ( meshSections.empty() )
            return unexpected( Error{ ErrorType::InvalidArgument, "section materials are listed but the mesh has no sections - use the layer material" } );
        for ( size_t index = 0; index < foliageMesh._sections.size(); ++index )
        {
            const MeshSectionMaterial& section = foliageMesh._sections[index];
            if ( section._sectionName.empty() || section._materialPath.empty() )
            {
                formatTruncated( counts, constant::buffer::kMax64, "section %#", static_cast<uint32>( index ) );
                return unexpected( Error{ ErrorType::InvalidArgument, "a section needs both a name and a material", counts } );
            }
            for ( size_t earlier = 0; earlier < index; ++earlier )
            {
                if ( foliageMesh._sections[earlier]._sectionName == section._sectionName )
                    return unexpected( Error{ ErrorType::AlreadyExists, "a section is listed twice", section._sectionName.c_str() } );
            }
            if ( mesh.findSectionIndex( hashed_string( section._sectionName.c_str() ) ).has_value() == false )
                return unexpected( Error{ ErrorType::NotFound, "the mesh has no section of that name", section._sectionName.c_str() } );
        }
        // 이름이 모두 메시에 있고 겹치지 않으니 수가 같으면 모든 구간을 적은 것이다.
        if ( foliageMesh._sections.size() != meshSections.size() )
        {
            formatTruncated( counts, constant::buffer::kMax64, "%# of %# sections", static_cast<uint32>( foliageMesh._sections.size() ), static_cast<uint32>( meshSections.size() ) );
            return unexpected( Error{ ErrorType::InvalidArgument, "not every mesh section is listed - list every section", counts } );
        }
        return {};
    }

    uint32 FoliageComponent::getBatchCount() const
    {
        uint32 count{ 0 };
        for ( const Cell& cell : _cellList )
        {
            count += static_cast<uint32>( cell._batches.size() );
        }
        return count;
    }

    void FoliageComponent::onTick( TickContext& context )
    {
        SceneComponent::onTick( context );
        updateRegrow( context.getDeltaTime().count() );
        float3     viewPosition{};
        const bool bCanUpdateView = _cellList.empty() == false && EnvironmentUtil::findViewPosition( context.getManager(), viewPosition );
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
        const Stopwatch         stopwatch;
        const TerrainComponent* pTerrain = findUnderlyingTerrain();
        // 지형을 다시 읽으면 스플랫 세대가 0 으로 돌아간다. 영역이 바뀌면 후보 위치가 모두 바뀐다. 그때는 들고 있는 판정을 쓸 수 없다.
        const bool bCandidatesUsable = pTerrain != nullptr && _pPrimitiveRegistry != nullptr && _layerCandidates.size() == _layers.size() &&
                                       _layerMaterials.size() == _layers.size() && computeRegion() == _builtRegion &&
                                       pTerrain->getSplatRevision() >= _builtSplatRevision;
        if ( bCandidatesUsable == false )
        {
            rebuildFoliage();
            return;
        }
        AABB2D     dirtyArea{};
        const bool bEdited      = pTerrain->findEditedArea( _builtTerrainGeneration, _builtSplatRevision, dirtyArea._min, dirtyArea._max );
        _builtTerrainGeneration = pTerrain->getHeightfieldGeneration();
        _builtSplatRevision     = pTerrain->getSplatRevision();
        _seenTerrainGeneration  = _builtTerrainGeneration;
        _seenSplatRevision      = _builtSplatRevision;
        _lastRebuiltBatchCount  = 0;
        if ( bEdited == false )
            return;
        vector<vector<PlacementInstance>> layerInstances;
        computeAllLayerInstances( pTerrain, &dirtyArea, layerInstances );
        for ( uint32 layerIndex = 0; layerIndex < _layers.size(); ++layerIndex )
        {
            applyLayerInstances( layerIndex, layerInstances[layerIndex] );
        }
        SW_LOG_INFO_ID( "FoliageComponent.FoliageRefreshedCellBatches", "Foliage: refreshed %# of %# cell batches after a terrain edit (%# instances, %# us)", _lastRebuiltBatchCount, static_cast<uint32>( _cellList.size() ),
                        _instanceCount, stopwatch.getElapsed().toMicroseconds() );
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

    bool FoliageComponent::computeLayerPlacements( uint32 layerIndex, vector<PlacementInstance>& outInstances ) const
    {
        outInstances.clear();
        if ( layerIndex >= _layers.size() )
            return false;
        const FoliageLayer&     layer    = _layers[layerIndex];
        const TerrainComponent* pTerrain = findUnderlyingTerrain();

        const vector<float32>           weights    = FoliageComponentInternal::makeMeshWeights( layer );
        const vector<PlacedVolumeShape> exclusions = collectExclusionShapes();
        if ( pTerrain != nullptr )
        {
            const TerrainPlacementSurface surface( pTerrain->getHeightfield() );
            PlacementScatter::scatter( layer._rule, computeRegion(), &surface, exclusions, weights, outInstances );
            return true;
        }
        // 지형이 없으면 오너 높이의 평면이다.
        const FlatPlacementSurface flat( getWorldPosition()._y );
        PlacementScatter::scatter( layer._rule, computeRegion(), &flat, exclusions, weights, outInstances );
        return true;
    }

    void FoliageComponent::releaseCells()
    {
        // 레지스트리에서 한 번에 빼고(배치마다 소멸자가 빼면 목록을 셀 수만큼 접는다) 놓는다. 이미 빠진 배치의 소멸자는 아무것도 하지 않는다.
        if ( _pPrimitiveRegistry != nullptr )
        {
            vector<PrimitiveBatch*> batches;
            batches.reserve( _cellList.size() );
            for ( Cell& cell : _cellList )
            {
                for ( const unique_ptr<MeshInstanceBatch>& pBatch : cell._batches )
                {
                    batches.push_back( pBatch.get() );
                }
            }
            _pPrimitiveRegistry->removeInstanceBatches( vector_reference<PrimitiveBatch* const>( batches.data(), batches.size() ) );
        }
        _cellList.clear();
        _instanceCount = 0;
    }

    bool FoliageComponent::requestLayerMeshes()
    {
        vector<vector<MeshHandle>> layerLoads( _layers.size() );
        bool                       bAllArrived{ true };
        for ( size_t layerIndex = 0; layerIndex < _layers.size(); ++layerIndex )
        {
            for ( const FoliageMesh& foliageMesh : _layers[layerIndex]._meshes )
            {
                layerLoads[layerIndex].push_back( MeshCache::requestAssetPath( foliageMesh._meshID.path(), MeshCPUAccess::ReleaseAfterUpload ) );
                bAllArrived = bAllArrived && layerLoads[layerIndex].back().isLoading() == false;
            }
        }
        _layerMeshLoads = std::move( layerLoads );
        return bAllArrived;
    }

    bool FoliageComponent::updateMeshLoadCompletion( Component& component, GameSeconds /*deltaTime*/ )
    {
        // 이 함수를 거는 것은 폴리지 자신뿐이다(`rebuildFoliage`).
        FoliageComponent& self = static_cast<FoliageComponent&>( component );
        for ( const vector<MeshHandle>& loads : self._layerMeshLoads )
        {
            for ( const MeshHandle& load : loads )
            {
                if ( load.isLoading() )
                    return true;
            }
        }
        self.rebuildFoliage();
        return self._bWaitingForMeshes == SW_TRUE;
    }

    void FoliageComponent::rebuildFoliage()
    {
        SW_PROFILE_SCOPE( "GT.Foliage.rebuild" );
        releaseCells();
        _layerCandidates.clear();
        _builtLayerShapes.clear();
        _lastRebuiltBatchCount = 0;
        if ( _pPrimitiveRegistry == nullptr )
            return;
        for ( const FoliageLayer& layer : _layers )
        {
            _builtLayerShapes.push_back( FoliageComponentInternal::makeShapeKey( layer ) );
        }
        // 메시는 워커가 읽는다 — 게임 스레드가 디스크를 기다리지 않게 다 올 때까지 셀 없이 두고, 씬 프레임의 도착 단계가 다시 짓는다
        // (언리얼 폴리지 · HISM 도 메시가 스트리밍되기 전에는 그 인스턴스를 그리지 않는다). 셀의 바운드가 메시 반지름을 쓰므로 메시 없이 미리 짓지 않는다.
        _bWaitingForMeshes = requestLayerMeshes() ? SW_FALSE : SW_TRUE;
        if ( _bWaitingForMeshes == SW_TRUE )
        {
            _pPrimitiveRegistry->addAssetWaiter( this, &FoliageComponent::updateMeshLoadCompletion );
            return;
        }
        const Stopwatch         stopwatch;
        const TerrainComponent* pTerrain = findUnderlyingTerrain();
        _bBuiltOnTerrain                 = pTerrain != nullptr ? SW_TRUE : SW_FALSE;
        _builtTerrainGeneration          = pTerrain != nullptr ? pTerrain->getHeightfieldGeneration() : 0u;
        _builtSplatRevision              = pTerrain != nullptr ? pTerrain->getSplatRevision() : 0u;
        _seenTerrainGeneration           = _builtTerrainGeneration;
        _seenSplatRevision               = _builtSplatRevision;
        _builtRegion                     = computeRegion();
        if ( pTerrain != nullptr )
            _layerCandidates.resize( _layers.size() );

        // 레이어 머티리얼은 레이어마다 자기 인스턴스를 가진다(바람 반응과 페이드가 레이어 값이다). 구간 머티리얼도 레이어 안에서 자기 인스턴스다.
        _layerMaterials.clear();
        _layerMaterials.reserve( _layers.size() );
        for ( const FoliageLayer& layer : _layers )
        {
            LayerMaterials materials;
            materials._layer = FoliageComponentInternal::createLayerMaterial( layer._materialPath.path(), layer._tint ); // 필수 칸이라 빈 값은 읽기가 막는다
            materials._meshSections.resize( layer._meshes.size() );
            materials._meshImpostors.resize( layer._meshes.size() ); // 메시가 와야 임포스터 유무를 안다 — 칸은 `applyLayerInstances` 가 채운다
            materials._impostorCards.resize( layer._meshes.size() );
            materials._builtImpostors.resize( layer._meshes.size() );
            const size_t layerIndex = _layerMaterials.size();
            for ( size_t meshIndex = 0; meshIndex < layer._meshes.size(); ++meshIndex )
            {
                for ( const MeshSectionMaterial& section : layer._meshes[meshIndex]._sections )
                {
                    materials._meshSections[meshIndex].push_back( FoliageComponentInternal::createLayerMaterial( section._materialPath, layer._tint ) );
                }
                // 카드 · 머티리얼은 `applyLayerInstances` 가 같은 로드의 메시로 만든다 — 견줄 값도 같은 로드에서 읽는다.
                if ( meshIndex < _layerMeshLoads[layerIndex].size() )
                    materials._builtImpostors[meshIndex] = FoliageComponentInternal::findLoadedImpostor( _layerMeshLoads[layerIndex][meshIndex] );
            }
            _layerMaterials.push_back( std::move( materials ) );
        }
        vector<vector<PlacementInstance>> layerInstances;
        computeAllLayerInstances( pTerrain, nullptr, layerInstances );
        for ( uint32 layerIndex = 0; layerIndex < _layers.size(); ++layerIndex )
        {
            applyLayerInstances( layerIndex, layerInstances[layerIndex] );
        }
        SW_LOG_INFO_ID( "FoliageComponent.FoliageInstancesCellBatches", "Foliage: %# instances in %# cell batches across %# layers (%# us, %#)", _instanceCount, static_cast<uint32>( _cellList.size() ),
                        static_cast<uint32>( _layers.size() ), stopwatch.getElapsed().toMicroseconds(), _bBuiltOnTerrain == SW_TRUE ? "on terrain" : "flat" );
    }

    bool FoliageComponent::hasStaleImpostor() const
    {
        using Internal = FoliageComponentInternal;
        if ( _bWaitingForMeshes == SW_TRUE )
            return false;
        const size_t layerCount = MathUtil::min( _layers.size(), MathUtil::min( _layerMaterials.size(), _layerMeshLoads.size() ) );
        for ( size_t layerIndex = 0; layerIndex < layerCount; ++layerIndex )
        {
            if ( _layers[layerIndex]._impostorStart <= 0.0f )
                continue;
            const vector<MeshHandle>&   loads     = _layerMeshLoads[layerIndex];
            const vector<MeshImpostor>& builtList = _layerMaterials[layerIndex]._builtImpostors;
            for ( size_t meshIndex = 0; meshIndex < loads.size() && meshIndex < builtList.size(); ++meshIndex )
            {
                if ( Internal::isSameImpostor( Internal::findLoadedImpostor( loads[meshIndex] ), builtList[meshIndex] ) == false )
                    return true;
            }
        }
        return false;
    }

    vector<PlacedVolumeShape> FoliageComponent::collectExclusionShapes() const
    {
        vector<PlacedVolumeShape> exclusions;
        const GameObjectManager*  pManager = findManager();
        if ( pManager != nullptr )
            MaskVolumeComponent::collectPlacedShapes( *pManager, MaskChannel::Placement, exclusions );
        return exclusions;
    }

    void FoliageComponent::computeAllLayerInstances( const TerrainComponent* pTerrain, const AABB2D* pDirtyArea, vector<vector<PlacementInstance>>& outLayerInstances )
    {
        // 레이어 계산(후보 뽑기 · 정리)은 읽기 전용 입력(규칙 · 영역 · 높이맵 · 제외 영역)과 그 레이어의 후보 목록만 쓴다 - 레이어끼리 독립이라 워커에 나눈다.
        // 적용(셀 · 배치 · 레지스트리)은 부르는 쪽이 게임 스레드에서 차례로 한다. 레이어 다섯이면 한 번 짓기가 0.8 초 → 가장 큰 레이어 하나의 시간이 된다.
        const uint32 layerCount = static_cast<uint32>( _layers.size() );
        outLayerInstances.clear();
        outLayerInstances.resize( layerCount );
        const vector<PlacedVolumeShape> exclusions = collectExclusionShapes();
        // 평면 경로(지형 없음)는 레이어마다 오너 트랜스폼 · 씬을 읽어(늦게 갱신하는 캐시일 수 있다) 차례로 돈다 - 가볍다.
        if ( pTerrain == nullptr )
        {
            for ( uint32 layerIndex = 0; layerIndex < layerCount; ++layerIndex )
            {
                computeLayerInstances( layerIndex, nullptr, pDirtyArea, exclusions, nullptr, outLayerInstances[layerIndex] );
            }
            return;
        }
        // 포크-조인이다 — 스테이지를 만들고 레이어마다 태스크를 내어 기다리는 대신 병렬 for 하나로 낸다(부르는 스레드도 함께 돈다, 언리얼 ParallelFor).
        // 레이어 안의 후보 판정도 병렬 for 라 겹쳐 돈다(`PlacementRule::sampleCandidates`). 작업 시스템이 없으면(테스트) 이 스레드에서 차례로 돈다.
        // 결과 칸은 `parallelFor` 가 레이어마다 건넨다. 이 레이어의 후보 목록은 부르는 스레드에서 집은 포인터로 받는다(워커가 바깥 목록에 쓰기 접근을 하지 않게),
        // 오너는 const 로 받는다(워커는 멤버를 읽기만 한다 — 경합 감지기는 비-const 접근을 쓰기로 센다).
        const FoliageComponent* const          pSelf          = this;
        vector<PlacementCandidate>* const      candidateArray = _layerCandidates.data();
        const vector<PlacedVolumeShape>* const pExclusion     = &exclusions;
        engine::parallelFor( span<vector<PlacementInstance>>( outLayerInstances ), ParallelSchedule::byCost(),
                             [pSelf, pTerrain, pDirtyArea, pExclusion, candidateArray]( uint32 layerIndex, vector<PlacementInstance>& outInstances )
        { pSelf->computeLayerInstances( layerIndex, pTerrain, pDirtyArea, *pExclusion, &candidateArray[layerIndex], outInstances ); } );
    }

    void FoliageComponent::computeLayerInstances( uint32 layerIndex, const TerrainComponent* pTerrain, const AABB2D* pDirtyArea, const vector<PlacedVolumeShape>& exclusions,
                                                  vector<PlacementCandidate>* pCandidates, vector<PlacementInstance>& outInstances ) const
    {
        if ( pTerrain == nullptr )
        {
            (void)computeLayerPlacements( layerIndex, outInstances ); // 부르는 쪽이 레이어 번호를 범위 안에서 돈다
            return;
        }
        const FoliageLayer&   layer       = _layers[layerIndex];
        const vector<float32> meshWeights = FoliageComponentInternal::makeMeshWeights( layer );
        // 들고 있는 판정이 이 규칙 · 영역의 것이 아니면(후보 수가 다르다) 처음부터 판정한다.
        const TerrainPlacementSurface surface( pTerrain->getHeightfield() );
        vector<PlacementCandidate>&   candidateList = *pCandidates; // 지형 위면 부르는 쪽이 이 레이어의 목록을 넘긴다
        const bool                    bResampled    = pDirtyArea != nullptr &&
                                                      PlacementScatter::resampleCandidates( layer._rule, _builtRegion, &surface, exclusions, *pDirtyArea, candidateList );
        if ( bResampled == false )
            PlacementScatter::sampleCandidates( layer._rule, _builtRegion, &surface, exclusions, candidateList );
        PlacementScatter::resolveCandidates( layer._rule, _builtRegion, candidateList, meshWeights, outInstances );
    }

    void FoliageComponent::applyLayerInstances( uint32 layerIndex, const vector<PlacementInstance>& instances )
    {
        using Internal = FoliageComponentInternal;

        vector<shared_ptr<Mesh>> meshes;
        vector<float32>          meshRadii;
        // 레이어 목록이 짓기 뒤에 바뀌었으면(편집 — 그때는 `onPropertyChanged` 가 다시 짓는다) 로드가 없다. 내장 도형만 얻고 나머지는 경고로 건너뛴다.
        const vector<MeshHandle> noLoads{};
        Internal::acquireLayerMeshes( _layers[layerIndex], layerIndex < _layerMeshLoads.size() ? _layerMeshLoads[layerIndex] : noLoads, meshes, meshRadii );
        // 임포스터를 켠 레이어는 임포스터가 있는 메시마다 머티리얼 · 카드를 한 번 만든다(메시 LOD 사슬의 마지막 단계 — `MeshImpostor`).
        const FoliageLayer& layer = _layers[layerIndex];
        if ( layerIndex < _layerMaterials.size() && layer._impostorStart > 0.0f )
        {
            LayerMaterials& materials = _layerMaterials[layerIndex];
            for ( size_t meshIndex = 0; meshIndex < meshes.size() && meshIndex < materials._meshImpostors.size(); ++meshIndex )
            {
                const Mesh* pMesh        = meshes[meshIndex].get();
                const bool  bHasImpostor = pMesh != nullptr && pMesh->hasImpostor();
                if ( bHasImpostor == false || materials._meshImpostors[meshIndex] != nullptr )
                    continue;
                materials._impostorCards[meshIndex] = pMesh->getImpostor().createCard();
                if ( materials._impostorCards[meshIndex] != nullptr )
                    materials._meshImpostors[meshIndex] = Internal::createImpostorMaterial( layer, pMesh->getImpostor(), layer._meshes[meshIndex]._meshID.path() );
            }
        }
        const expected<map<FoliageCellKey, vector<uint32>>> cells = Internal::groupByCell( instances, meshes, MathUtil::max( _cellSize, FoliageComponentInternal::kMinCellSize ) );
        if ( cells.has_value() == false )
        {
            SW_LOG_ERROR_ID( "FoliageComponent.FoliageCellOutOfRange", "Foliage layer '%#' is not built - %#", layer._name.c_str(), cells.error() );
            return;
        }
        const map<FoliageCellKey, vector<uint32>>& cellToInstance = *cells;

        // 이 레이어의 지금 셀을 키로 찾는다. 내용 해시가 같은 셀은 그대로 두고(레지스트리도 그대로), 다른 셀만 새 배치로 바꾼다.
        map<FoliageCellKey, uint32> keyToCell;
        for ( uint32 cellIndex = 0; cellIndex < _cellList.size(); ++cellIndex )
        {
            if ( _cellList[cellIndex]._layerIndex == layerIndex )
                keyToCell.emplace( _cellList[cellIndex]._key, cellIndex );
        }
        vector<uint8> keeps( _cellList.size(), SW_FALSE );

        vector<Cell> addedCells;
        for ( const auto& [key, indices] : cellToInstance )
        {
            const uint64 contentHash = Internal::computeCellHash( instances, indices );
            const auto   iter        = keyToCell.find( key );
            const bool   bUnchanged  = iter != keyToCell.end() && _cellList[iter->second]._contentHash == contentHash;
            if ( bUnchanged )
            {
                keeps[iter->second] = SW_TRUE;
                continue;
            }
            addedCells.push_back( makeCell( layerIndex, key, contentHash, instances, indices, meshes[key._meshIndex], meshRadii[key._meshIndex] ) );
        }

        releaseLayerCells( layerIndex, keeps );
        for ( Cell& cell : addedCells )
        {
            _lastRebuiltBatchCount += static_cast<uint32>( cell._batches.size() );
            _cellList.push_back( std::move( cell ) );
        }
        _instanceCount = 0;
        for ( const Cell& cell : _cellList )
        {
            _instanceCount += cell._instanceCount;
        }
        countCutInstances();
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
        const FoliageLayer& layer = _layers[cell._layerIndex];
        if ( layer._bAllowCut == false )
            return;
        const float3           origin = getWorldPosition();
        vector<const CutArea*> nearList;
        for ( const CutArea& area : _cutAreas )
        {
            if ( isCellReached( cell, origin + area._offset, area._radius ) )
                nearList.push_back( &area );
        }
        for ( uint32 entry = 0; entry < cell._instanceCount; ++entry )
        {
            const float4x4& world  = cell._batches.front()->getEntry( entry )._world;
            const float32   height = FoliageComponentInternal::computePlantHeight( layer, world );
            bool            bCut   = false;
            for ( const CutArea* pArea : nearList )
            {
                bCut = bCut || isTouchedByCut( world.getTranslation(), height, origin + pArea->_offset, pArea->_radius );
            }
            for ( const unique_ptr<MeshInstanceBatch>& pBatch : cell._batches )
            {
                pBatch->setEntryVisible( entry, bCut == false );
            }
        }
    }

    void FoliageComponent::countCutInstances()
    {
        _cutInstanceCount = 0;
        for ( const Cell& cell : _cellList )
        {
            for ( uint32 entry = 0; entry < cell._instanceCount && cell._batches.empty() == false; ++entry )
            {
                _cutInstanceCount += cell._batches.front()->isEntryVisible( entry ) ? 0u : 1u;
            }
        }
    }

    uint32 FoliageComponent::cut( const float3& center, float32 radius )
    {
        uint32 newlyCutCount = 0;
        for ( Cell& cell : _cellList )
        {
            const FoliageLayer& layer  = _layers[cell._layerIndex];
            const bool          bReach = layer._bAllowCut && isCellReached( cell, center, radius );
            if ( bReach == false )
                continue;
            for ( uint32 entry = 0; entry < cell._instanceCount; ++entry )
            {
                if ( cell._batches.front()->isEntryVisible( entry ) == false )
                    continue;
                const float4x4& world  = cell._batches.front()->getEntry( entry )._world;
                const float32   height = FoliageComponentInternal::computePlantHeight( layer, world );
                if ( isTouchedByCut( world.getTranslation(), height, center, radius ) == false )
                    continue;
                for ( const unique_ptr<MeshInstanceBatch>& pBatch : cell._batches )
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
            (void)VectorUtil::removeIf( _cutAreas, [&offset, radius]( const CutArea& area )
            { return ( area._offset - offset ).getLength() + area._radius <= radius; } );
            _cutAreas.push_back( CutArea{ offset, radius, Countdown{ _regrow } } );
        }
        _cutInstanceCount += newlyCutCount;
        return newlyCutCount;
    }

    void FoliageComponent::serializeState( StateIO& io )
    {
        io.reflected( *this ); // 거절된 읽기는 `SW_DECLARE_STATE_IO_OR_REVERT` 가 읽기 전 벤 자리로 되돌린다
    }

    void FoliageComponent::onStateApplied( bool bRestored )
    {
        if ( bRestored == false )
            return; // 벤 자리는 지금 값 그대로다
        for ( Cell& cell : _cellList )
        {
            applyCuts( cell );
        }
        countCutInstances();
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
        if ( _regrow <= Duration::zero() || _cutAreas.empty() )
            return;
        size_t          keptCount = 0;
        vector<CutArea> expiredList;
        for ( CutArea& area : _cutAreas )
        {
            (void)area._remaining.update( GameSeconds{ deltaTime } );
            if ( area._remaining.isActive() )
                _cutAreas[keptCount++] = area;
            else
                expiredList.push_back( area );
        }
        if ( expiredList.empty() )
            return;
        _cutAreas.resize( keptCount );
        // 만료한 구가 닿는 셀만 다시 맞춘다.
        const float3 origin = getWorldPosition();
        for ( Cell& cell : _cellList )
        {
            const bool bReached = ContainerUtil::containsIf( expiredList, [&cell, &origin]( const CutArea& area )
            { return isCellReached( cell, origin + area._offset, area._radius ); } );
            if ( bReached )
                applyCuts( cell );
        }
        countCutInstances();
    }

    FoliageComponent::Cell FoliageComponent::makeCell( uint32 layerIndex, const FoliageCellKey& key, uint64 contentHash, const vector<PlacementInstance>& instances,
                                                       const vector<uint32>& indices, const shared_ptr<Mesh>& mesh, float32 meshRadius )
    {
        const uint32        meshIndex   = key._meshIndex;
        const FoliageLayer& layer       = _layers[layerIndex];
        const FoliageMesh&  foliageMesh = layer._meshes[meshIndex];
        LayerMaterials&     materials   = _layerMaterials[layerIndex];
        const uint32        entryCount  = static_cast<uint32>( indices.size() );
        Cell                cell;
        cell._layerIndex    = layerIndex;
        cell._key           = key;
        cell._contentHash   = contentHash;
        cell._instanceCount = entryCount;
        // 구간 없는 메시는 레이어 머티리얼로 메시 전체를, 구간 있는 메시는 구간마다 자기 머티리얼로 그 구간만(검사는 `acquireLayerMeshes` 가 했다).
        if ( foliageMesh._sections.empty() )
            cell._batches.push_back( sw::make_unique<MeshInstanceBatch>( mesh, materials._layer->getMaterial(), materials._layer->getInstance(), entryCount, ProcessorType::CPU ) );
        for ( size_t sectionIndex = 0; sectionIndex < foliageMesh._sections.size(); ++sectionIndex )
        {
            const EnvironmentMaterial& material = *materials._meshSections[meshIndex][sectionIndex];
            cell._batches.push_back( sw::make_unique<MeshInstanceBatch>( mesh, material.getMaterial(), material.getInstance(), entryCount, ProcessorType::CPU ) );
            cell._batches.back()->setDrawSection( hashed_string( foliageMesh._sections[sectionIndex]._sectionName.c_str() ) );
        }
        // 임포스터 배치는 마지막에 둔다 — 같은 항목(행렬 · 밝기 · 벤 자리)을 받고, 보이기는 셀 거리로 메시 배치와 바꾼다(`updateView`). 처음에는 메시를 그린다.
        const bool bImpostor = meshIndex < materials._meshImpostors.size() && materials._meshImpostors[meshIndex] != nullptr;
        if ( bImpostor )
        {
            const EnvironmentMaterial& impostor = *materials._meshImpostors[meshIndex];
            cell._batches.push_back( sw::make_unique<MeshInstanceBatch>( materials._impostorCards[meshIndex], impostor.getMaterial(), impostor.getInstance(), entryCount, ProcessorType::CPU ) );
            cell._batches.back()->setVisible( false );
            cell._bHasImpostor = SW_TRUE;
        }
        for ( const unique_ptr<MeshInstanceBatch>& pBatch : cell._batches )
        {
            pBatch->setOwnerComponent( this, _renderFlags );
        }
        AABB    bounds = AABB::empty();
        float32 maxScale{ 0.0f };
        for ( uint32 entry = 0; entry < entryCount; ++entry )
        {
            const PlacementInstance& instance = instances[indices[entry]];
            const float4x4           world    = PlacementScatter::makeWorldMatrix( instance, float3::Zero );
            // 밝기 흔들기는 인스턴스 색 필드로 한다(머티리얼을 가르지 않는다).
            const float32             shade = 1.0f - layer._tintVariation * PlacementScatter::toUnit( instance._hash );
            const InstanceSpriteFrame sprite{
                float4{ 0.0f,  0.0f,  1.0f, 1.0f},
                float4{shade, shade, shade, 1.0f}
            };
            for ( const unique_ptr<MeshInstanceBatch>& pBatch : cell._batches )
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
        if ( _cutAreas.empty() == false )
            applyCuts( cell ); // 지형 편집 · 다시 읽기로 다시 만든 셀도 벤 자리는 벤 채다
        for ( const unique_ptr<MeshInstanceBatch>& pBatch : cell._batches )
        {
            _pPrimitiveRegistry->addInstanceBatch( pBatch.get() );
        }
        return cell;
    }

    void FoliageComponent::releaseLayerCells( uint32 layerIndex, const vector<uint8>& keeps )
    {
        if ( _pPrimitiveRegistry != nullptr )
        {
            vector<PrimitiveBatch*> removedList;
            for ( size_t cellIndex = 0; cellIndex < _cellList.size(); ++cellIndex )
            {
                if ( _cellList[cellIndex]._layerIndex != layerIndex || keeps[cellIndex] == SW_TRUE )
                    continue;
                for ( const unique_ptr<MeshInstanceBatch>& pBatch : _cellList[cellIndex]._batches )
                {
                    removedList.push_back( pBatch.get() );
                }
            }
            _pPrimitiveRegistry->removeInstanceBatches( vector_reference<PrimitiveBatch* const>( removedList.data(), removedList.size() ) );
        }
        size_t keptCount{ 0 };
        for ( size_t cellIndex = 0; cellIndex < _cellList.size(); ++cellIndex )
        {
            const bool bKeep = _cellList[cellIndex]._layerIndex != layerIndex || keeps[cellIndex] == SW_TRUE;
            if ( bKeep == false )
                continue;
            if ( keptCount != cellIndex )
                _cellList[keptCount] = std::move( _cellList[cellIndex] );
            ++keptCount;
        }
        _cellList.resize( keptCount );
    }

    void FoliageComponent::updateView( const float3& viewPosition, bool bKeepHysteresis )
    {
        using Internal = FoliageComponentInternal;
        // 메시 → 임포스터로 가는 쪽은 바로, 돌아오는 쪽은 메시 LOD 와 같은 여유를 두고 바꾼다 — 경계에 선 카메라가 셀을 프레임마다 바꾸지 않게.
        const float32 hysteresis = bKeepHysteresis ? MeshLODSettings::getLoaded( engine::getSubsystem<EngineDefaultAssetsSubsystem>() )._refineHysteresis : 0.0f;
        for ( Cell& cell : _cellList )
        {
            const FoliageLayer& layer    = _layers[cell._layerIndex];
            const float32       distance = ( cell._center - viewPosition ).getLength() - cell._radius;
            const bool          bInRange = distance < layer._fadeEnd;
            if ( cell._bHasImpostor == SW_TRUE )
            {
                const float32 switchDistance = cell._bShowImpostor == SW_TRUE ? layer._impostorStart / ( 1.0f + hysteresis ) : layer._impostorStart;
                cell._bShowImpostor          = distance > switchDistance ? SW_TRUE : SW_FALSE;
            }
            const size_t meshBatchCount = cell._batches.size() - ( cell._bHasImpostor == SW_TRUE ? 1u : 0u );
            for ( size_t batchIndex = 0; batchIndex < cell._batches.size(); ++batchIndex )
            {
                const bool bImpostorBatch = batchIndex >= meshBatchCount;
                const bool bShowImpostor  = cell._bShowImpostor == SW_TRUE;
                cell._batches[batchIndex]->setVisible( bInRange && bImpostorBatch == bShowImpostor );
            }
        }
        const GameObjectManager* pManager = findManager();
        WindSettings             wind;
        if ( pManager != nullptr )
            (void)WindComponent::findWind( *pManager, wind ); // 없으면 기본 바람
        for ( uint32 layerIndex = 0; layerIndex < _layerMaterials.size() && layerIndex < _layers.size(); ++layerIndex )
        {
            const Internal::ViewMaterialNames& names          = Internal::getViewMaterialNames();
            const FoliageLayer&                layer          = _layers[layerIndex];
            const auto                         applyLayerView = [&]( EnvironmentMaterial& material )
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
            LayerMaterials& materials = _layerMaterials[layerIndex];
            applyLayerView( *materials._layer );
            for ( vector<unique_ptr<EnvironmentMaterial>>& sectionMaterials : materials._meshSections )
            {
                for ( unique_ptr<EnvironmentMaterial>& pMaterial : sectionMaterials )
                {
                    applyLayerView( *pMaterial );
                }
            }
            // 임포스터는 흔들리지 않는다(먼 거리). 페이드와 뿌리 그늘 높이(메시의 흔들림 높이 — 메시 LOD 와 같은 밝기)만 레이어 값이다.
            for ( unique_ptr<EnvironmentMaterial>& pImpostor : materials._meshImpostors )
            {
                if ( pImpostor != nullptr )
                    pImpostor->setVector( names._fadeParams, float4{ layer._fadeStart, layer._fadeEnd, layer._swayHeight, 0.0f } );
            }
        }
    }

    uint32 FoliageComponent::getVisibleImpostorBatchCount() const
    {
        uint32 count{ 0 };
        for ( const Cell& cell : _cellList )
        {
            count += ( cell._bHasImpostor == SW_TRUE && cell._batches.back()->isVisible() ) ? 1u : 0u;
        }
        return count;
    }

    uint64 FoliageComponent::getVisibleTriangleCount() const
    {
        uint64 count{ 0 };
        for ( const Cell& cell : _cellList )
        {
            for ( const unique_ptr<MeshInstanceBatch>& pBatch : cell._batches )
            {
                count += FoliageComponentInternal::countBatchTriangles( *pBatch, cell._instanceCount );
            }
        }
        return count;
    }

    SW_NAV_GEOMETRY_CONTRIBUTOR( FoliageComponent, &FoliageComponentInternal::contributeNavGeometry )
} // namespace sw
