#include "pch.h"

#include "Engine/World/Environment/Water/WaterBodyComponent.h"

#include "Core/Delegate/Subscription.h"
#include "Core/Log/Logger.h"
#include "Core/Math/AABB.h"
#include "Core/Math/Color.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Registry/RegistrationUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Visual/MeshInstanceBatch.h"
#include "Engine/World/Environment/Fog/FogSettings.h"
#include "Engine/World/Environment/Mask/MaskVolumeComponent.h"
#include "Engine/World/Environment/SceneEnvironmentSubsystem.h"
#include "Engine/World/Environment/Terrain/TerrainComponent.h"
#include "Engine/World/Environment/Terrain/TerrainHeightfield.h"
#include "Engine/World/Environment/Water/BuoyancyComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSpatialGridSubsystem.h"
#include "Engine/World/Object/GameObject/Tick/FixedStepContext.h"
#include "Engine/World/Object/GameObject/Tick/FixedStepTickList.h"
#include "Engine/World/Object/GameObject/Tick/FrameJob.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Physics/Component/WheeledVehicleComponent.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/PhysicsSettings.h"
#include "Engine/World/Physics/PhysicsSubsystem.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

namespace sw
{
    namespace
    {
        struct WaterBodyComponentInternal
        {
            /** @brief 걸린 미리보기입니다(이미지에 하나 — 둘째는 거절). 함수 정적이라 등록자의 정적 초기화 순서와 무관하다. */
            static SW_DEFINE_SUBSCRIPTION_TARGET( getPreviewTarget, build::PresentInDev<IWaterSurfacePreview>, "WaterSurfacePreview" )

                /** @brief 틱마다 쓰는 머티리얼 값 이름입니다. 틱은 워커라 프레임마다 intern 하면 샤드 뮤텍스를 지난다. */
                struct MaterialNames
            {
                hashed_string _waterParams{ "_waterParams" };
                hashed_string _shallowColor{ "_shallowColor" };
                hashed_string _deepColor{ "_deepColor" };
                hashed_string _skyColor{ "_skyColor" };
                hashed_string _waveParams{ "_waveParams" };
                hashed_string _arrShore[WaterBodyComponent::kMaxShoreCircleCount]{ hashed_string( "_shore0" ), hashed_string( "_shore1" ),
                                                                                   hashed_string( "_shore2" ), hashed_string( "_shore3" ) };
            };

            static const MaterialNames& getMaterialNames()
            {
                static const MaterialNames s_names;
                return s_names;
            }

            static const hashed_string& getWaveName( uint32 waveIndex )
            {
                static const hashed_string s_arrName[WaterWaveMath::kMaxWaveCount] = { hashed_string( "_wave0" ), hashed_string( "_wave1" ), hashed_string( "_wave2" ),
                                                                                       hashed_string( "_wave3" ) };
                return s_arrName[waveIndex];
            }

            /** @brief 폰툰을 적지 않은 강체의 물 저항 계수(N·s/m³, 폰툰 단면적 π r² 에 곱한다). 사과(r 0.15 m)가 0.3 초쯤에 흐름을 따라잡는다. */
            static constexpr float32 kShapeDragPerArea = 255.0f;

            /** @brief 고정 스텝 하나에서 강체마다 다시 쓰는 목록입니다. */
            struct FloatingScratch
            {
                vector<PlacedVolumeShape> _listDryShape; ///< 물속을 끈 마스크 볼륨. 스텝에 한 번 모은다
                vector<BuoyancyPontoon>   _listPontoon;
            };

            /** @brief 다 잠겼고 밀어낸 물보다 무거운 바디인지 봅니다. 잠든 이런 바디는 바닥에 앉아 있어 힘이 필요 없다. */
            static bool isSubmergedAndHeavy( const WaterForceStep& step, const vector<BuoyancyPontoon>& listPontoon )
            {
                float32 waterMass = 0.0f;
                for ( const BuoyancyPontoon& pontoon : listPontoon )
                {
                    const float3 center = step._bodyPosition + float3::transform( pontoon._localPosition, step._bodyRotation );
                    float32      surfaceHeight{ 0.0f };
                    float3       flowVelocity{};
                    if ( WaterBodyComponent::findSurfaceAt( *step._pManager, center, surfaceHeight, flowVelocity ) == nullptr )
                        return false;
                    if ( surfaceHeight - center._y < pontoon._radius )
                        return false;
                    waterMass += pontoon.computeBuoyantForce( 1.0f, PhysicsMaterialDef::kWaterDensity, 1.0f );
                }
                return waterMass < step._pScene->getBodyMass( step._body );
            }

            /** @brief 부력 컴포넌트가 없는 강체 하나에 셰이프 모양의 부력 · 저항을 줍니다. */
            static void applyBodyBuoyancy( const GameObjectManager& manager, const RigidBodyComponent& rigid, const FixedStepContext& context, IPhysicsScene3D& scene,
                                           FloatingScratch& scratch )
            {
                PhysicsBodyHandle body{};
                float3            bodyPosition{};
                quaternion        bodyRotation{};
                const bool        bSkip = rigid.isActiveInHierarchy() == false || rigid.isPendingDestroy() || rigid.isTrigger();
                if ( bSkip || rigid.tryGetDynamicBodyPose( scene, body, bodyPosition, bodyRotation ) == false )
                    return;
                float32 surfaceHeight{ 0.0f };
                float3  flowVelocity{};
                if ( WaterBodyComponent::findSurfaceAt( manager, bodyPosition, surfaceHeight, flowVelocity ) == nullptr )
                    return;
                const GameObject& owner     = rigid.getOwner();
                const bool        bOwnFloat = owner.getComponent<BuoyancyComponent>() != nullptr || owner.getComponent<WheeledVehicleComponent>() != nullptr;
                const bool        bInFluid  = rigid.getPhysicsField()._fluidDensity > 0.0f && rigid.getPhysicsField()._immersion > 0.0f;
                if ( bOwnFloat || bInFluid )
                    return;
                for ( const PlacedVolumeShape& dryShape : scratch._listDryShape )
                {
                    if ( dryShape.contains( bodyPosition ) )
                        return;
                }
                float3     worldPosition{};
                quaternion worldRotation{};
                float3     worldScale{};
                if ( PhysicsComponent::readWorldPose( rigid, worldPosition, worldRotation, worldScale ) == false )
                    return;

                vector<BuoyancyPontoon>& listPontoon = scratch._listPontoon;
                listPontoon.clear();
                for ( const PhysicsShapeDesc3D& shape : rigid.getShapes() )
                {
                    BuoyancyPontoon arrPontoon[PhysicsShapeDesc3D::VolumeSamples::kMaxCount]{};
                    const uint32    count = BuoyancyPontoon::makeShapePontoons( PhysicsComponent::makeScaledShape( shape, worldScale ), arrPontoon );
                    listPontoon.insert( listPontoon.end(), arrPontoon, arrPontoon + count );
                }
                WaterForceStep step{ &scene, &manager, body, bodyPosition, bodyRotation };
                step._fixedDeltaTime = context.getFixedDeltaTime().count();
                if ( step.initialize( context.getPhysics(), rigid.getGravityFactor(), listPontoon.size() ) == false )
                    return;
                // 충격량은 잠든 바디를 깨운다. 뜨는 바디는 물결을 따라야 하니 깨우고, 가라앉은 바디는 재워 둔다.
                if ( scene.isBodySleeping( body ) && isSubmergedAndHeavy( step, listPontoon ) )
                    return;
                float32 radiusSquare = 0.0f;
                for ( const BuoyancyPontoon& pontoon : listPontoon )
                {
                    radiusSquare += pontoon._radius * pontoon._radius;
                }
                const float32 linearDrag = kShapeDragPerArea * MathUtil::kPi * radiusSquare / static_cast<float32>( listPontoon.size() );
                (void)step.applyPontoons( listPontoon.data(), listPontoon.size(), PhysicsMaterialDef::kWaterDensity, linearDrag ); // 잠긴 수는 컴포넌트의 감시 값만 쓴다
            }

            static constexpr float32 kPlungeMinDrop    = 0.5f; ///< 발치를 밀어내는 낙수의 최소 높이(m)
            static constexpr float32 kPlungeHeightBand = 0.5f; ///< 발치 수면에서 이 높이(m) 안의 수면만 낙수를 받는다(위 강은 아니다)
            static constexpr float32 kPlungeSpeedRatio = 0.3f; ///< 낙하 속도 sqrt(2gh) 가운데 밀어내는 흐름이 되는 비
            static constexpr float32 kPlungeSink       = 0.5f; ///< 밀어내는 속력에 대한 아래로 누르는 속력의 비
            static constexpr float32 kRoughSpeed       = 2.0f; ///< 가파른 물이 이 속력(m/s)이면 다 거칠다

            /** @brief 떨어지는 구간의 발치 가까이면 @p sample 에 누르며 밀어내는 흐름과 거품을 더합니다. */
            static void addPlunge( const vector<float3>& listPoint, float32 width, float32 localX, float32 localZ, WaterBodyComponent::FlowSample& sample )
            {
                const float2  flow{ sample._velocity._x, sample._velocity._z };
                const float32 flowLength = flow.getLength();
                const float2  direction  = flowLength > MathUtil::kEpsilon ? flow * ( 1.0f / flowLength ) : float2{};
                for ( size_t segment = 0; segment + 1 < listPoint.size(); ++segment )
                {
                    const float3  delta = listPoint[segment + 1] - listPoint[segment];
                    const float32 drop  = MathUtil::abs( delta._y );
                    if ( drop <= kPlungeMinDrop || WaterBodyComponent::computeSteepness( delta ) < 1.0f )
                        continue;
                    const float3  foot     = listPoint[delta._y < 0.0f ? segment + 1 : segment];
                    const float32 distance = float2{ localX - foot._x, localZ - foot._z }.getLength();
                    const bool    bAtFoot  = distance < width && MathUtil::abs( sample._baseHeight - foot._y ) < kPlungeHeightBand;
                    if ( bAtFoot == false )
                        continue;
                    const float32 weight = 1.0f - distance / width;
                    const float32 push   = MathUtil::sqrt( 2.0f * PhysicsSubsystem::getConfiguredGravityMagnitude() * drop ) * kPlungeSpeedRatio * weight;
                    sample._velocity += float3{ direction._x * push, -push * kPlungeSink, direction._y * push };
                    sample._turbulence = MathUtil::max( sample._turbulence, weight );
                }
            }

            /** @brief 강 경로의 @p segment 번 구간의 수평 진행 방향(정규화)입니다. 길이 0 구간은 (0, 0) 입니다. */
            static float2 computeSegmentDirection( const vector<float3>& listPoint, size_t segment )
            {
                const float3  delta = listPoint[segment + 1] - listPoint[segment];
                const float2  axis{ delta._x, delta._z };
                const float32 length = axis.getLength();
                return length > MathUtil::kEpsilon ? axis * ( 1.0f / length ) : float2{};
            }

            /** @brief @p segment 앞의 길이 있는 구간입니다. 겹친 점이 만든 길이 0 구간은 건너뜁니다. */
            static optional<size_t> findPreviousSegment( const vector<float3>& listPoint, size_t segment )
            {
                for ( size_t index = segment; index > 0; --index )
                {
                    if ( computeSegmentDirection( listPoint, index - 1 ) != float2{} )
                        return index - 1;
                }
                return {};
            }

            /** @brief @p segment 뒤의 길이 있는 구간입니다. */
            static optional<size_t> findNextSegment( const vector<float3>& listPoint, size_t segment )
            {
                for ( size_t index = segment + 1; index + 1 < listPoint.size(); ++index )
                {
                    if ( computeSegmentDirection( listPoint, index ) != float2{} )
                        return index;
                }
                return {};
            }

            /** @brief 위치로 물을 찾는 색인 층입니다. 물 하나가 항목 하나이자 사용자 하나다 — 8 개보다 적으면 목록을 도는 편이 싸다(`TerrainComponent` 의 층과 같은 규칙). */
            static constexpr SpatialGridLayerDesc kSpatialLayer{ "WaterBody", WorldPlane::XZ, 8u };

            /** @brief 장애물 거리 @p ratio(0 = 면, 1 = 영향 끝)의 램프와 그 기울기입니다. 양 끝에서 1 · 2 차 미분이 이어진다(Bridson 2007). */
            static void computeFlowRamp( float32 ratio, float32& outRamp, float32& outSlope )
            {
                const float32 square = ratio * ratio;
                outRamp              = ratio * ( kRampLinear - square * ( kRampCubic - square * kRampFifth ) );
                outSlope             = kRampLinear * ( 1.0f - square ) * ( 1.0f - square );
            }
            static constexpr float32 kRampLinear = 15.0f / 8.0f;
            static constexpr float32 kRampCubic  = 10.0f / 8.0f;
            static constexpr float32 kRampFifth  = 3.0f / 8.0f;

            /** @brief 등록된 창구입니다. 개발 전용 소스가 없으면(배포) nullptr 입니다. */
            static const IWaterSurfacePreview* find()
            {
                return WaterBodyComponentInternal::getPreviewTarget().get();
            }
        };
    } // namespace

    Subscription IWaterSurfacePreview::subscribe( IWaterSurfacePreview* pPreview )
    {
        return RegistrationUtil::bindOrLogError( WaterBodyComponentInternal::getPreviewTarget(), pPreview, "Water surface preview" );
    }

    struct WaterBodyComponent::SurfaceBuild
    {
        /** @brief 워커가 읽는 물과 지형의 사본입니다. 짓기가 읽는 칸을 따로 적지 않게 물은 저작 칸을 통째로 옮긴다(`PropertySerializer::copyAuthoredProperties`). */
        struct PreviewInput
        {
            GameObject         _owner{}; ///< 어느 씬에도 들지 않는 오너
            WaterBodyComponent _water{ _owner };
            TerrainHeightfield _terrain{}; ///< 모양만 베낀 사본. 지형이 없으면 빈 채다
        };
        using PreviewJob = SnapshotFrameJob<PreviewInput, shared_ptr<Mesh>>;

        MeshHandle             _bakedLoad{};   ///< 구운 수면 읽기
        unique_ptr<PreviewJob> _pPreviewJob{}; ///< 프레임을 넘겨 짓는 미리보기
        shared_ptr<Mesh>       _builtMesh{};   ///< 그 자리에서 지은 미리보기

        bool isDone() const { return _bakedLoad.isLoading() == false && ( _pPreviewJob == nullptr || _pPreviewJob->isDone() ); }
        /** @brief 메시입니다. 못 읽었거나 지을 것이 없으면 nullptr 입니다(까닭은 캐시 · 메시가 남겼다). */
        shared_ptr<Mesh> takeMesh()
        {
            if ( _bakedLoad.isValid() )
                return _bakedLoad.get();
            const shared_ptr<Mesh>* const pMesh = _pPreviewJob != nullptr ? _pPreviewJob->finish() : &_builtMesh;
            return pMesh != nullptr ? *pMesh : nullptr;
        }

        /** @brief 미리보기 수면 메시를 짓습니다. 지을 것이 없으면 nullptr 입니다. */
        static shared_ptr<Mesh> makePreviewMesh( const WaterBodyComponent& water, const TerrainHeightfield* pTerrain )
        {
            const IWaterSurfacePreview* const pPreview = WaterBodyComponentInternal::find();
            MeshAssetData                     data;
            if ( pPreview == nullptr || pPreview->buildSurface( water, water._surfaceOrigin, pTerrain, data ) == false )
                return nullptr;
            shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
            if ( mesh->setGeometryWithTangents( std::move( data._listVertex ), std::move( data._listIndex ) ) == false )
                return nullptr; // 까닭은 메시가 남겼다
            MeshCache::initRHIOnWorker( *mesh );
            return mesh;
        }
        static void runPreview( const PreviewInput& input, shared_ptr<Mesh>& outMesh ) { outMesh = makePreviewMesh( input._water, input._terrain.isValid() ? &input._terrain : nullptr ); }
    };

    WaterBodyComponent::WaterBodyComponent( GameObject& owner )
        : SceneComponent{ owner }
        , _material{}
        , _batch{}
        , _pSurfaceBuild{}
        , _pPrimitiveRegistry{ nullptr }
        , _surfaceOrigin{}
        , _drawCenter{}
        , _waveAmplitudeScale{ 1.0f }
        , _boundsWaveScale{ 1.0f }
        , _surfaceBoundsRadius{ 0.0f }
        , _arrShoreCircle{}
        , _spatialEntry{}
        , _bOriginDirty{ false }
        , _bBuiltOnTerrain{ SW_FALSE }
        , _bRebuildQueued{ SW_FALSE }
        , _bSurfaceStale{ SW_FALSE }
        , _bRiverPathDriven{ SW_FALSE }
        , _bUnderwaterFog{ SW_TRUE }
        , _bReportedBakeMissing{ SW_FALSE }
    {
    }

    WaterBodyComponent::~WaterBodyComponent() = default;

    void WaterBodyComponent::onRegister( GameObjectManager& manager )
    {
        SceneComponent::onRegister( manager );
        _pPrimitiveRegistry             = &manager.getPrimitiveRegistry();
        SceneSpatialGridSubsystem& grid = manager.getSubsystem<SceneSpatialGridSubsystem>();
        _spatialEntry                   = grid.add( WaterBodyComponentInternal::kSpatialLayer, *this, *this, computeSurfaceRadius() );
        grid.addLayerReader( WaterBodyComponentInternal::kSpatialLayer );
        // 부력 컴포넌트(Joint 단계)와 같은 자리다 — 바디의 이번 스텝 명령(Body 단계) 뒤에 충격량을 더한다.
        (void)manager.getFixedStepTickList().add<&WaterBodyComponent::applyFloatingBodies>( *this, FixedStepGroup::PreStep, TickPhase::Normal, FixedStepScope::EveryClockGroup );
        if ( isPostLoadPending() == false ) // 로드한 수면은 `onPostLoad` 가 한 번 짓는다(같은 배치의 지형이 등록된 뒤)
            rebuildSurface();
    }

    void WaterBodyComponent::onUnregister( GameObjectManager& manager )
    {
        (void)manager.getFixedStepTickList().remove( *this );
        if ( _pPrimitiveRegistry != nullptr )
            _pPrimitiveRegistry->removeAssetWaiter( this );
        _pSurfaceBuild.reset(); // 짓는 중이면 기다린다(미리보기만. 구운 수면 읽기는 핸들을 놓는다)
        _batch.reset();         // 소멸자가 레지스트리에서 뺀다
        _material.release();
        _bSurfaceStale                  = false;
        _pPrimitiveRegistry             = nullptr;
        SceneSpatialGridSubsystem& grid = manager.getSubsystem<SceneSpatialGridSubsystem>();
        grid.remove( _spatialEntry );
        grid.removeLayerReader( WaterBodyComponentInternal::kSpatialLayer );
        SceneComponent::onUnregister( manager );
    }

    void WaterBodyComponent::applyFloatingBodies( const FixedStepContext& context )
    {
        const GameObjectManager* pManager = findManager();
        IPhysicsScene3D*         pScene   = context.getPhysics().findScene3D();
        if ( pManager == nullptr || pScene == nullptr )
            return;
        for ( const WaterBodyComponent* pWater : pManager->getComponentRegistry().getAll<WaterBodyComponent>() )
        {
            const bool bDead = pWater == nullptr || pWater->isPendingDestroy();
            if ( bDead || pWater->isActiveInHierarchy() == false )
                continue;
            if ( pWater != this )
                return;
            break;
        }
        WaterBodyComponentInternal::FloatingScratch scratch;
        MaskVolumeComponent::collectPlacedShapes( *pManager, MaskChannel::Underwater, scratch._listDryShape );
        for ( const RigidBodyComponent* pRigid : pManager->getComponentRegistry().getAll<RigidBodyComponent>() )
        {
            if ( pRigid != nullptr && context.getClockGroup().contains( pRigid->getOwner().getTimeClock() ) )
                WaterBodyComponentInternal::applyBodyBuoyancy( *pManager, *pRigid, context, *pScene, scratch );
        }
    }

    void WaterBodyComponent::onPostLoad()
    {
        SceneComponent::onPostLoad();
        // 틱 밖이어도 늘 틱 뒤에 한 번 짓는다(`queueRebuild` 는 틱 밖이면 바로 짓는다) — 같은 배치의 지형(높이장)과 강 경로 어댑터(`setRiverPathFromSource`)가 뒤따를 수 있다.
        // 그사이 들어온 다시 만들기 요청은 줄 선 이 한 번에 합쳐진다.
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr )
        {
            rebuildSurface();
            return;
        }
        if ( _bRebuildQueued )
            return;
        _bRebuildQueued = true;
        pManager->deferPostTickOnComponent( *this, []( WaterBodyComponent& water )
        { water.rebuildSurface(); } );
    }

    void WaterBodyComponent::onBeginPlay()
    {
        SceneComponent::onBeginPlay();
        GameObjectManager* pManager = findMutableManager();
        // 지형 없이 지었는데 지금은 이 자리에 지형이 있을 때만 다시 짓는다(지형이 뒤에 생긴 로드 순서). 열린 물은 다시 짓지 않는다.
        // 바다 격자는 지형 깊이를 굽지 않는다.
        const bool bDepthResolved    = _bBuiltOnTerrain || _shape == WaterBodyShape::Ocean;
        const bool bNothingToRebuild = pManager == nullptr || bDepthResolved;
        if ( bNothingToRebuild || TerrainComponent::findTerrainAt( *pManager, _surfaceOrigin._x, _surfaceOrigin._z ) == nullptr )
            return;
        queueRebuild( *pManager );
    }

    void WaterBodyComponent::onPropertyChanged( PropertyName propertyName )
    {
        SceneComponent::onPropertyChanged( propertyName );
        // 켜고 끄기는 수면을 바꾸지 않는다. 다시 만들지 않고 빌더가 다시 확인하게만 한다.
        if ( propertyName == getActivePropertyName() )
        {
            if ( _batch != nullptr )
                _batch->markAllEntriesDirty();
            return;
        }
        // 색 · 파도 · 물속 안개 · 표면 종류는 수면 메시를 바꾸지 않는다(파도는 정점 셰이더가 민다). 목록에 없는 칸은 다시 짓는다.
        const bool bShading    = propertyName == SW_PROPERTY_NAME( WaterBodyComponent, _shallowColor ) || propertyName == SW_PROPERTY_NAME( WaterBodyComponent, _deepColor ) ||
                                 propertyName == SW_PROPERTY_NAME( WaterBodyComponent, _skyColor ) || propertyName == SW_PROPERTY_NAME( WaterBodyComponent, _deepDepth ) ||
                                 propertyName == SW_PROPERTY_NAME( WaterBodyComponent, _foamWidth ) || propertyName == SW_PROPERTY_NAME( WaterBodyComponent, _rippleStrength );
        const bool bUnderwater = propertyName == SW_PROPERTY_NAME( WaterBodyComponent, _fogColor ) || propertyName == SW_PROPERTY_NAME( WaterBodyComponent, _fogDensity ) ||
                                 propertyName == SW_PROPERTY_NAME( WaterBodyComponent, _bUnderwaterFog ) || propertyName == SW_PROPERTY_NAME( WaterBodyComponent, _surfaceType );
        const bool bAppearance = bShading || bUnderwater;
        if ( bAppearance || propertyName == SW_PROPERTY_NAME( WaterBodyComponent, _listWave ) )
        {
            if ( _batch != nullptr )
                _batch->setLocalBoundsRadius( 0, computeBoundsRadius() ); // 파도 진폭이 바운드에 든다
            writeMaterialValues();
            return;
        }
        rebuildSurface();
    }

    void WaterBodyComponent::onOwnerActiveInHierarchyChanged()
    {
        SceneComponent::onOwnerActiveInHierarchyChanged();
        if ( _batch != nullptr )
            _batch->markAllEntriesDirty();
    }

    void WaterBodyComponent::onWorldOriginShifted( const float3& delta )
    {
        _surfaceOrigin += delta;
        _drawCenter += delta;
        for ( uint32 index = 0; index < _shoreCircleCount; ++index )
        {
            _arrShoreCircle[index]._x += delta._x;
            _arrShoreCircle[index]._y += delta._z; // y 칸이 월드 z 다
        }
        if ( _shoreCircleCount > 0 )
            writeMaterialValues();
        if ( _batch != nullptr )
            _batch->setWorld( 0, float4x4::makeTranslation( _drawCenter ) );
        if ( getWorldPosition() == _surfaceOrigin )
            _bOriginDirty.store( false, std::memory_order_relaxed ); // 원점만 옮았다 — 수면 메시는 그대로다
    }

    void WaterBodyComponent::onWorldTransformUpdated()
    {
        SceneComponent::onWorldTransformUpdated();
        // 원점이 실제로 옮겨 갔을 때만 다시 만든다 — 로드 직후 첫 월드 갱신은 같은 자리를 알린다.
        const bool bSurfaceRequested = _batch != nullptr || _pSurfaceBuild != nullptr;
        if ( bSurfaceRequested && getWorldPosition() != _surfaceOrigin )
            _bOriginDirty.store( true, std::memory_order_relaxed );
    }

    void WaterBodyComponent::onTick( TickContext& context )
    {
        SceneComponent::onTick( context );
        if ( SceneEnvironmentSubsystem::isEnvironmentTimeFrozen() == false ) // 결정적 사진은 바람 · 파도 시간을 0 에 멈춘다
            _waveTime += context.getDeltaTime().count();
        // 다시 만들기는 배치를 레지스트리에서 빼고 넣는 구조 변경이다. 틱 안이라 `queueRebuild` 가 틱 뒤로 미룬다.
        if ( _bOriginDirty.exchange( false, std::memory_order_relaxed ) )
        {
            const GameObjectManager* pManager = findManager();
            if ( pManager != nullptr )
                queueRebuild( *pManager );
        }
        // 날씨가 진폭 배율을 바꿨으면 바운드만 고친다(메시는 그대로 — 정점 셰이더가 파도를 민다).
        if ( _batch != nullptr && _boundsWaveScale != _waveAmplitudeScale )
        {
            _boundsWaveScale = _waveAmplitudeScale;
            _batch->setLocalBoundsRadius( 0, computeBoundsRadius() );
        }
        writeMaterialValues();
    }

    void WaterBodyComponent::setWaveAmplitudeScale( float32 scale )
    {
        _waveAmplitudeScale = MathUtil::max( scale, 0.0f );
    }

    void WaterBodyComponent::setWaveTime( float32 time )
    {
        _waveTime = time;
        writeMaterialValues();
    }

    void WaterBodyComponent::setFlow( float32 speed, float32 direction )
    {
        _flowSpeed     = speed;
        _flowDirection = Radians::fromRadians( direction );
        writeMaterialValues(); // 틱이 멈춘 동안(일시 정지 · 에디터)에도 화면이 질의(부력)와 같은 흐름을 그린다
    }

    float2 WaterBodyComponent::deflectFlow( const float2& localPosition, const float2& velocity ) const
    {
        float2 redirected = velocity;
        for ( const WaterFlowObstacle& obstacle : _listFlowObstacle )
        {
            const float2  axis      = obstacle._end - obstacle._start;
            const float2  closest   = obstacle._start + axis * float2::getClosestRatioOnSegment( localPosition, obstacle._start, obstacle._end );
            const float2  offset    = localPosition - closest;
            const float32 distance  = offset.getLength();
            const float32 clearance = distance - obstacle._radius;
            if ( clearance <= 0.0f )
                return float2{};
            const float32 influence = 0.5f * axis.getLength() + obstacle._radius;
            if ( clearance >= influence )
                continue;
            // 흐름 함수의 0 선이 지나는 점에서 물이 갈린다 — 보통 가운데, 한쪽 끝이 물 밖이면(둑에 붙은 벽) 그 끝이라 물이 모두 열린 쪽으로 돈다.
            const bool    bStartInWater = containsPosition( _surfaceOrigin._x + obstacle._start._x, _surfaceOrigin._z + obstacle._start._y );
            const bool    bEndInWater   = containsPosition( _surfaceOrigin._x + obstacle._end._x, _surfaceOrigin._z + obstacle._end._y );
            const float32 splitRatio    = bStartInWater == bEndInWater ? 0.5f : ( bStartInWater ? 1.0f : 0.0f );
            const float2  fromSplit     = localPosition - ( obstacle._start + axis * splitRatio );
            const float32 stream        = redirected._x * fromSplit._y - redirected._y * fromSplit._x;
            float32       ramp{ 0.0f };
            float32       slope{ 0.0f };
            WaterBodyComponentInternal::computeFlowRamp( clearance / influence, ramp, slope );
            const float32 turn = stream * slope / ( influence * distance );
            redirected         = redirected * ramp + float2{ offset._y, -offset._x } * turn;
        }
        return redirected;
    }

    void WaterBodyComponent::setShoreCircle( const vector<float4>& listCircle )
    {
        if ( listCircle.size() > kMaxShoreCircleCount )
        {
            SW_LOG_ERROR_ID( "Water.ShoreCircleLimit", "'%#' 는 물가 원을 %# 개까지 그립니다(%# 개를 받음)", getOwnerName().c_str(), kMaxShoreCircleCount,
                             static_cast<uint32>( listCircle.size() ) );
        }
        _shoreCircleCount = static_cast<uint32>( MathUtil::min( listCircle.size(), static_cast<size_t>( kMaxShoreCircleCount ) ) );
        for ( uint32 index = 0; index < kMaxShoreCircleCount; ++index )
        {
            _arrShoreCircle[index] = index < _shoreCircleCount ? listCircle[index] : float4{};
        }
        writeMaterialValues();
    }

    void WaterBodyComponent::setRiverPath( const vector<float3>& listPoint, float32 width )
    {
        _listRiverPoint = listPoint;
        _riverWidth     = width;
    }

    void WaterBodyComponent::setRiverPathFromSource( const vector<float3>& listLocalPoint )
    {
        _listRiverPoint   = listLocalPoint;
        _bRiverPathDriven = true;
        // 수면 다시 만들기는 배치를 레지스트리에서 빼고 넣는 구조 변경이다 — 틱 중이면 틱 뒤로 미룬다(onTick 의 원점 갱신과 같은 길).
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr )
        {
            rebuildSurface();
            return;
        }
        queueRebuild( *pManager );
    }

    void WaterBodyComponent::clearRiverPathSource()
    {
        _bRiverPathDriven = false;
    }

    void WaterBodyComponent::getWaveVectors( float4 ( &outArrWave )[WaterWaveMath::kMaxWaveCount] ) const
    {
        for ( uint32 waveIndex = 0; waveIndex < WaterWaveMath::kMaxWaveCount; ++waveIndex )
        {
            outArrWave[waveIndex] = waveIndex < _listWave.size() ? _listWave[waveIndex].toVector() : float4{ 0.0f, 1.0f, 0.0f, 0.0f };
            outArrWave[waveIndex]._z *= _waveAmplitudeScale; // 진폭 칸 — 화면과 질의가 같은 배율을 본다
        }
    }

    bool WaterBodyComponent::tryComputeStreamingBounds( AABB& outBox ) const
    {
        const float3 origin = getWorldPosition();
        if ( _shape == WaterBodyShape::Ocean )
            return false; // 덮는 상자가 없다 — 피벗 셀(보통 늘 올라 있는 씬 조각)을 따른다
        if ( _shape != WaterBodyShape::River )
        {
            outBox = AABB::fromCenterHalfSize( origin, float3::fromHorizontal( _size * 0.5f ) );
            return true;
        }
        if ( _listRiverPoint.empty() )
            return false;
        const float3 half{ 0.5f * _riverWidth, 0.0f, 0.5f * _riverWidth };
        outBox = AABB::empty();
        for ( const float3& point : _listRiverPoint )
        {
            outBox = outBox.unionWith( AABB::fromCenterHalfSize( origin + point, half ) );
        }
        return true;
    }

    float32 WaterBodyComponent::computeBoundsRadius() const
    {
        float32 boundsRadius = _surfaceBoundsRadius;
        for ( const GerstnerWave& wave : _listWave )
        {
            boundsRadius += wave._amplitude * _waveAmplitudeScale * 2.0f;
        }
        return boundsRadius;
    }

    void WaterBodyComponent::writeMaterialValues()
    {
        using Internal = WaterBodyComponentInternal;
        if ( _material.getInstance() == nullptr )
            return;
        float4 arrWave[WaterWaveMath::kMaxWaveCount];
        getWaveVectors( arrWave );
        for ( uint32 waveIndex = 0; waveIndex < WaterWaveMath::kMaxWaveCount; ++waveIndex )
        {
            _material.setVector( Internal::getWaveName( waveIndex ), arrWave[waveIndex] );
        }
        // x = 파도 시간, y = 깊은 물 깊이, z = 거품 폭, w = 잔물결 세기
        const Internal::MaterialNames& names = Internal::getMaterialNames();
        _material.setVector( names._waterParams, float4{ _waveTime, _deepDepth, _foamWidth, _rippleStrength } );
        // 물 머티리얼의 색 칸은 Vector4 라 패킹이 풀지 않는다. 적은 색을 여기서 선형으로 푼다.
        _material.setVector( names._shallowColor, _shallowColor.toLinear() );
        _material.setVector( names._deepColor, _deepColor.toLinear() );
        _material.setVector( names._skyColor, _skyColor.toLinear() );
        // 파도 분산의 중력이다. CPU 수면 질의(WaterWaveMath)와 같은, 설정된 물리 중력 하나를 쓴다.
        // 그리는 흐름은 질의(부력)와 같은 값이다. 강은 방향이 정점 색에 있어 속력(y)만, 호수는 속도(zw)를 싣는다.
        const bool    bRiver       = _shape == WaterBodyShape::River;
        const float3  lakeVelocity = bRiver ? float3{} : computeLakeFlowVelocity();
        const float32 riverSpeed   = bRiver ? _flowSpeed : 0.0f;
        _material.setVector( names._waveParams, float4{ PhysicsSubsystem::getConfiguredGravityMagnitude(), riverSpeed, lakeVelocity._x, lakeVelocity._z } );
        for ( uint32 index = 0; index < kMaxShoreCircleCount; ++index )
        {
            _material.setVector( names._arrShore[index], _arrShoreCircle[index] );
        }
    }

    void WaterBodyComponent::queueRebuild( const GameObjectManager& manager )
    {
        // 사건(원점 이동 · 강 경로 · 지형이 뒤에 생김)마다 한 번이고 매 프레임 일이 아니다 — 서비스로 돌 것이 없어 틱 뒤 큐에 둔다(언리얼도 수면 재생성은 속성 변경 때 한 번).
        if ( _bRebuildQueued )
            return;
        _bRebuildQueued = true;
        manager.executeOrDeferPostTickOnComponent( *this, []( WaterBodyComponent& water )
        { water.rebuildSurface(); } );
    }

    void WaterBodyComponent::rebuildSurface()
    {
        _bRebuildQueued = false;
        SW_PROFILE_SCOPE( "GT.Water.rebuildSurface" );
        // 질의도 이 원점을 쓴다. 물은 움직이지 않는 것으로 보고, 옮기면 다시 만든다(트랜스폼 변경은 onWorldTransformUpdated 가 알린다).
        _surfaceOrigin              = getWorldPosition();
        _drawCenter                 = _surfaceOrigin;
        GameObjectManager* pManager = findMutableManager();
        if ( pManager != nullptr && _spatialEntry.isValid() ) // 모양 · 크기 · 강 경로가 바뀌면 이 길로 다시 짓는다
            pManager->getSubsystem<SceneSpatialGridSubsystem>().setExtent( _spatialEntry, computeSurfaceRadius() );
        if ( _pPrimitiveRegistry == nullptr )
            return;

        _surfaceBoundsRadius = computeSurfaceRadius();
        if ( _material.getInstance() == nullptr )
            (void)_material.acquire( _materialPath.path() ); // 필수 칸이 비었으면 읽기가 이미 오류를 남겼다. 못 잡으면 씬 기본 머티리얼로 그린다(경고는 안에서)
        writeMaterialValues();
        // 넘긴 것이 있으면 기다리지도 버리지도 않는다. 그것을 한 번 건 다음 지금 모양으로 다시 넘긴다(계속 움직이는 물도 수면이 이어진다).
        if ( _pSurfaceBuild != nullptr )
        {
            _bSurfaceStale = true;
            return;
        }
        if ( requestSurfaceMesh() )
            _pPrimitiveRegistry->addAssetWaiter( this, &WaterBodyComponent::updateSurfaceBuild );
    }

    bool WaterBodyComponent::requestSurfaceMesh()
    {
        _bSurfaceStale = false;
        startSurfaceBuild();
        if ( _pSurfaceBuild == nullptr )
        {
            _batch.reset();
            return false;
        }
        return _pSurfaceBuild->isDone() == false || finishSurfaceBuild();
    }

    bool WaterBodyComponent::updateSurfaceBuild( Component& component, GameSeconds /*deltaTime*/ )
    {
        // 이 함수를 거는 것은 물 자신뿐이다(`rebuildSurface`).
        WaterBodyComponent& self      = static_cast<WaterBodyComponent&>( component );
        const bool          bBuilding = self._pSurfaceBuild != nullptr && self._pSurfaceBuild->isDone() == false;
        return bBuilding || self.finishSurfaceBuild();
    }

    bool WaterBodyComponent::finishSurfaceBuild()
    {
        if ( _pSurfaceBuild == nullptr )
            return false;
        SW_PROFILE_SCOPE( "GT.Water.applySurface" );
        shared_ptr<Mesh> mesh = _pSurfaceBuild->takeMesh();
        _pSurfaceBuild.reset();
        _batch.reset();
        if ( mesh != nullptr )
        {
            _boundsWaveScale = _waveAmplitudeScale;
            _batch           = sw::make_unique<MeshInstanceBatch>( std::move( mesh ), _material.getMaterial(), _material.getInstance(), 1u, ProcessorType::CPU );
            if ( _bakedSurface.empty() == false )
                _batch->setDrawSection( _bakedSection ); // 씬의 물이 파일 하나를 나눠 쓴다
            _batch->setOwnerComponent( this, _renderFlags );
            _batch->setWorld( 0, float4x4::makeTranslation( _drawCenter ) ); // 짓는 사이 원점이 옮겨졌을 수 있다(`onWorldOriginShifted`)
            _batch->setLocalBoundsRadius( 0, computeBoundsRadius() );
            _pPrimitiveRegistry->addInstanceBatch( _batch.get() );
        }
        return _bSurfaceStale && requestSurfaceMesh();
    }

    void WaterBodyComponent::startSurfaceBuild()
    {
        // 구운 깊이는 쿠킹 때의 지형이다 — 지형이 뒤에 서도 다시 짓지 않는다(`onBeginPlay`).
        if ( _bakedSurface.empty() == false )
        {
            _bBuiltOnTerrain           = true;
            _pSurfaceBuild             = make_unique<SurfaceBuild>();
            _pSurfaceBuild->_bakedLoad = MeshCache::request( _bakedSurface.path(), MeshCPUAccess::ReleaseAfterUpload ); // 못 읽으면 캐시가 경로마다 한 번 경고한다
            return;
        }
        if ( WaterBodyComponentInternal::find() == nullptr )
        {
            if ( _bReportedBakeMissing == false )
            {
                _bReportedBakeMissing = true;
                SW_LOG_ERROR_ID( "WaterBodyComponent.NotBaked", "The water on '%#' has no baked surface and this configuration cannot build one - cook the scene", getOwnerName().c_str() );
            }
            return;
        }
        const TerrainHeightfield* const pField = findTerrainUnderSurface();
        _bBuiltOnTerrain                       = pField != nullptr;
        if ( FrameJob::isBackgroundAvailable() )
        {
            launchPreviewBuild();
            return;
        }
        _pSurfaceBuild             = make_unique<SurfaceBuild>();
        _pSurfaceBuild->_builtMesh = SurfaceBuild::makePreviewMesh( *this, pField );
    }

    const TerrainHeightfield* WaterBodyComponent::findTerrainUnderSurface() const
    {
        if ( _shape == WaterBodyShape::Ocean )
            return nullptr; // 바다 격자는 지형 깊이를 굽지 않는다. 쓰지 않는 높이장 사본을 게임 스레드에서 뜨지 않는다
        const GameObjectManager* const pManager = findManager();
        const TerrainComponent* const  pTerrain = pManager != nullptr ? TerrainComponent::findTerrainAt( *pManager, _surfaceOrigin._x, _surfaceOrigin._z ) : nullptr;
        return pTerrain != nullptr ? &pTerrain->getHeightfield() : nullptr;
    }

    void WaterBodyComponent::launchPreviewBuild()
    {
        const TerrainHeightfield* const pField = findTerrainUnderSurface();
        _pSurfaceBuild                         = make_unique<SurfaceBuild>();
        _pSurfaceBuild->_pPreviewJob           = make_unique<SurfaceBuild::PreviewJob>( "WaterSurfaceBuild", &SurfaceBuild::runPreview );
        _pSurfaceBuild->_pPreviewJob->launchBackground( [this, pField]( SurfaceBuild::PreviewInput& inoutInput, shared_ptr<Mesh>& /*outMesh*/ )
        {
            if ( PropertySerializer::copyAuthoredProperties( *StaticType(), ObjectAddress{ this }, MutableObjectAddress{ &inoutInput._water } ) == false )
                SW_LOG_ERROR_ID( "WaterBodyComponent.SurfaceCopyFailed", "'%#' 의 물 설정 칸을 수면 짓기의 사본에 옮기지 못했다", getOwnerName().c_str() );
            inoutInput._water._surfaceOrigin = _surfaceOrigin; // 저작 칸이 아니다. 장애물이 물 밖에 닿는지 볼 때 읽는다(`deflectFlow`)
            if ( pField != nullptr )
                inoutInput._terrain.copyShape( *pField );
            return true;
        } );
    }

    float32 WaterBodyComponent::computeSurfaceRadius() const
    {
        if ( _shape != WaterBodyShape::River )
            return 0.5f * MathUtil::sqrt( _size._x * _size._x + _size._y * _size._y );
        // 띠의 중심은 점 사이 선분 위라 원점에서 가장 먼 중심은 점 하나다.
        float32 radius{ 0.0f };
        for ( const float3& point : _listRiverPoint )
        {
            radius = MathUtil::max( radius, point.getLength() + 0.5f * _riverWidth );
        }
        return radius;
    }

    bool WaterBodyComponent::tryGetRiverFlow( float32 localX, float32 localZ, FlowSample& outSample ) const
    {
        if ( _shape != WaterBodyShape::River )
            return false;
        const float32 halfWidth    = 0.5f * _riverWidth;
        float32       bestDistance = MathUtil::kMaxFloat;
        float32       bestRatio    = 0.0f;
        size_t        bestSegment  = 0;
        for ( size_t segment = 0; segment + 1 < _listRiverPoint.size(); ++segment )
        {
            const float3  start = _listRiverPoint[segment];
            const float3  end   = _listRiverPoint[segment + 1];
            const float2  axis{ end._x - start._x, end._z - start._z };
            const float32 lengthSquare = axis.getLengthSquared();
            if ( axis.getLength() <= MathUtil::kEpsilon )
                continue; // 겹친 점 — 방향이 없는 구간은 이웃 구간이 그 자리를 맡는다
            const float32 rawRatio = ( ( localX - start._x ) * axis._x + ( localZ - start._z ) * axis._y ) / lengthSquare;
            const float32 ratio    = MathUtil::saturate( rawRatio );
            const float32 closestX = start._x + axis._x * ratio;
            const float32 closestZ = start._z + axis._y * ratio;
            const float32 distance = float2{ localX - closestX, localZ - closestZ }.getLength();
            if ( distance < bestDistance )
            {
                bestDistance          = distance;
                bestRatio             = rawRatio;
                bestSegment           = segment;
                outSample._baseHeight = start._y + ( end._y - start._y ) * ratio;
            }
        }
        if ( bestDistance > halfWidth )
            return false;
        // 띠는 양 끝에서 평평하게 끝난다(그리는 수면과 같다). 끝 너머까지 물이면 폭포 위 강이 아래 웅덩이를 덮어, 웅덩이의 물체가 위 수면으로 솟고 떨어질 물체는 허공에 뜬다.
        const optional<size_t> previous     = WaterBodyComponentInternal::findPreviousSegment( _listRiverPoint, bestSegment );
        const optional<size_t> next         = WaterBodyComponentInternal::findNextSegment( _listRiverPoint, bestSegment );
        const bool             bBeforeStart = previous.has_value() == false && bestRatio < 0.0f;
        const bool             bPastEnd     = next.has_value() == false && bestRatio > 1.0f;
        if ( bBeforeStart || bPastEnd )
            return false;

        float2 direction = WaterBodyComponentInternal::computeSegmentDirection( _listRiverPoint, bestSegment );
        // 최근접점이 꺾인 점이면 두 구간의 평균 방향이다. 굽이 바깥쪽은 두 구간의 거리가 같아, 앞 구간만 쓰면 상류 방향이 남아 뜬 물체가 강 밖으로 밀려난다.
        const bool bAtEndJoint   = bestRatio >= 1.0f && next.has_value();
        const bool bAtStartJoint = bestRatio <= 0.0f && previous.has_value();
        if ( bAtEndJoint || bAtStartJoint )
        {
            const size_t  other  = bAtEndJoint ? *next : *previous;
            const float2  sum    = direction + WaterBodyComponentInternal::computeSegmentDirection( _listRiverPoint, other );
            const float32 length = sum.getLength();
            if ( length > MathUtil::kEpsilon ) // 되꺾이는 경로는 평균이 없어 한쪽 방향을 둔다
                direction = sum * ( 1.0f / length );
        }
        // 비탈은 수평 성분을 줄이고 그만큼 아래로 흐른다(속력은 비탈 방향).
        const float3  delta     = _listRiverPoint[bestSegment + 1] - _listRiverPoint[bestSegment];
        const float32 steepness = computeSteepness( delta );
        const float32 speed     = computeRapidSpeed( steepness );
        const float32 slope     = delta._y / float2{ delta._x, delta._z }.getLength();
        const float32 level     = speed / MathUtil::sqrt( 1.0f + slope * slope );
        outSample._velocity     = float3{ direction._x * level, slope * level, direction._y * level };
        outSample._turbulence   = computeRapidTurbulence( steepness, speed );
        WaterBodyComponentInternal::addPlunge( _listRiverPoint, _riverWidth, localX, localZ, outSample );
        return true;
    }

    float3 WaterBodyComponent::computeLakeFlowVelocity() const
    {
        return float3{ MathUtil::cos( _flowDirection.radians() ), 0.0f, MathUtil::sin( _flowDirection.radians() ) } * _flowSpeed;
    }

    bool WaterBodyComponent::tryGetBaseHeight( float32 worldX, float32 worldZ, float32& outBaseHeight ) const
    {
        if ( _shape == WaterBodyShape::River )
        {
            FlowSample sample{};
            if ( tryGetRiverFlow( worldX - _surfaceOrigin._x, worldZ - _surfaceOrigin._z, sample ) == false )
                return false;
            outBaseHeight = _surfaceOrigin._y + sample._baseHeight;
            return true;
        }
        if ( _shape == WaterBodyShape::Ocean )
        {
            outBaseHeight = _surfaceOrigin._y;
            return true;
        }
        const bool bInside = MathUtil::abs( worldX - _surfaceOrigin._x ) <= 0.5f * _size._x && MathUtil::abs( worldZ - _surfaceOrigin._z ) <= 0.5f * _size._y;
        outBaseHeight      = _surfaceOrigin._y;
        return bInside;
    }

    bool WaterBodyComponent::containsPosition( float32 worldX, float32 worldZ ) const
    {
        float32 baseHeight{ 0.0f };
        return tryGetBaseHeight( worldX, worldZ, baseHeight );
    }

    bool WaterBodyComponent::tryComputeSurfaceHeight( float32 worldX, float32 worldZ, float32& outHeight, float32 time ) const
    {
        float32 baseHeight{ 0.0f };
        if ( tryGetBaseHeight( worldX, worldZ, baseHeight ) == false )
            return false;
        outHeight = baseHeight + computeWaveHeight( worldX, worldZ, time );
        return true;
    }

    float32 WaterBodyComponent::computeWaveHeight( float32 worldX, float32 worldZ, float32 time ) const
    {
        float4 arrWave[WaterWaveMath::kMaxWaveCount];
        getWaveVectors( arrWave );
        return WaterWaveMath::computeSurfaceHeight( float2{ worldX, worldZ }, time < 0.0f ? _waveTime : time, PhysicsSubsystem::getConfiguredGravityMagnitude(), arrWave );
    }

    bool WaterBodyComponent::tryComputeFlowVelocity( float32 worldX, float32 worldZ, float3& outVelocity ) const
    {
        FlowSample sample{};
        if ( tryGetFlow( worldX, worldZ, sample ) == false )
            return false;
        outVelocity = sample._velocity;
        return true;
    }

    optional<float32> WaterBodyComponent::computeTurbulence( float32 worldX, float32 worldZ ) const
    {
        FlowSample sample{};
        if ( tryGetFlow( worldX, worldZ, sample ) == false )
            return nullopt;
        return sample._turbulence;
    }

    bool WaterBodyComponent::tryGetFlow( float32 worldX, float32 worldZ, FlowSample& outSample ) const
    {
        const float2 local{ worldX - _surfaceOrigin._x, worldZ - _surfaceOrigin._z };
        if ( _shape == WaterBodyShape::River )
        {
            if ( tryGetRiverFlow( local._x, local._y, outSample ) == false )
                return false;
            outSample._baseHeight += _surfaceOrigin._y;
        }
        else
        {
            if ( tryGetBaseHeight( worldX, worldZ, outSample._baseHeight ) == false )
                return false;
            outSample._velocity   = computeLakeFlowVelocity();
            outSample._turbulence = 0.0f;
        }
        const float2 flow      = deflectFlow( local, float2{ outSample._velocity._x, outSample._velocity._z } );
        outSample._velocity._x = flow._x;
        outSample._velocity._z = flow._y;
        return true;
    }

    float32 WaterBodyComponent::computeSteepness( const float3& delta )
    {
        const float32 rise = MathUtil::abs( delta._y );
        const float32 run  = float2{ delta._x, delta._z }.getLength();
        return rise <= MathUtil::kEpsilon ? 0.0f : MathUtil::saturate( rise / MathUtil::max( run, MathUtil::kEpsilon ) );
    }

    float32 WaterBodyComponent::computeRapidSpeed( float32 steepness ) const
    {
        return _flowSpeed * ( 1.0f + ( _rapidSpeedScale - 1.0f ) * MathUtil::sqrt( steepness ) );
    }

    float32 WaterBodyComponent::computeRapidTurbulence( float32 steepness, float32 speed )
    {
        return MathUtil::saturate( MathUtil::sqrt( steepness ) * speed / WaterBodyComponentInternal::kRoughSpeed );
    }

    bool WaterBodyComponent::isUnderwater( const float3& worldPosition, float32& outDepth ) const
    {
        float32 surfaceHeight{ 0.0f };
        if ( tryComputeSurfaceHeight( worldPosition._x, worldPosition._z, surfaceHeight ) == false )
            return false;
        outDepth = surfaceHeight - worldPosition._y;
        if ( outDepth <= 0.0f )
            return false;
        // 마스크 볼륨(배 선체 안)이 물속을 끈 자리는 물 밖이다 — 물속 안개 · 젖음 · 발밑 표면 · 수영 구역이 모두 이 질의를 지난다.
        const GameObjectManager* pManager = findManager();
        return pManager == nullptr || EnumUtil::hasFlag( MaskVolumeComponent::findChannelsAt( *pManager, worldPosition ), MaskChannel::Underwater ) == false;
    }

    const WaterBodyComponent* WaterBodyComponent::findUnderwaterAt( const GameObjectManager& manager, const float3& worldPosition, float32& outDepth )
    {
        float32                         surfaceHeight{ 0.0f };
        float3                          flowVelocity{};
        const WaterBodyComponent* const pWater = findSurfaceAt( manager, worldPosition, surfaceHeight, flowVelocity );
        if ( pWater == nullptr )
            return nullptr;
        outDepth = surfaceHeight - worldPosition._y;
        if ( outDepth <= 0.0f || EnumUtil::hasFlag( MaskVolumeComponent::findChannelsAt( manager, worldPosition ), MaskChannel::Underwater ) )
            return nullptr;
        return pWater;
    }

    bool WaterBodyComponent::tryGetUnderwaterFog( const GameObjectManager& manager, const float3& viewPosition, FogSettings& outSettings )
    {
        const WaterBodyComponent* pWater = manager.getSubsystem<SceneSpatialGridSubsystem>().findFirstAt<WaterBodyComponent>(
            WaterBodyComponentInternal::kSpatialLayer, viewPosition._x, viewPosition._z, manager.getComponentRegistry().getAll<WaterBodyComponent>(), [&viewPosition]( const WaterBodyComponent& water )
        {
            float32 depth{ 0.0f };
            return water._shape != WaterBodyShape::Ocean && water._bUnderwaterFog && water.isUnderwater( viewPosition, depth );
        } );
        if ( pWater == nullptr )
        {
            float32                   depth{ 0.0f };
            const WaterBodyComponent* pOcean    = findOcean( manager );
            const bool                bOceanFog = pOcean != nullptr && pOcean->_bUnderwaterFog;
            if ( bOceanFog && pOcean->isUnderwater( viewPosition, depth ) )
                pWater = pOcean;
        }
        if ( pWater == nullptr )
            return false;
        outSettings                = FogSettings{};
        outSettings._color         = pWater->_fogColor.toLinearRGB();
        outSettings._density       = pWater->_fogDensity;
        outSettings._heightFalloff = 0.0f;
        outSettings._bUnderwater   = true;
        return true;
    }

    WaterBodyComponent* WaterBodyComponent::findWaterAt( const GameObjectManager& manager, float32 worldX, float32 worldZ )
    {
        WaterBodyComponent* const pWater = manager.getSubsystem<SceneSpatialGridSubsystem>().findFirstAt<WaterBodyComponent>(
            WaterBodyComponentInternal::kSpatialLayer, worldX, worldZ, manager.getComponentRegistry().getAll<WaterBodyComponent>(),
            [worldX, worldZ]( const WaterBodyComponent& water )
        { return water._shape != WaterBodyShape::Ocean && water.containsPosition( worldX, worldZ ); } );
        return pWater != nullptr ? pWater : findOcean( manager );
    }

    WaterBodyComponent* WaterBodyComponent::findOcean( const GameObjectManager& manager )
    {
        for ( WaterBodyComponent* pWater : manager.getComponentRegistry().getAll<WaterBodyComponent>() )
        {
            const bool bLive = pWater != nullptr && pWater->isPendingDestroy() == false && pWater->isActiveInHierarchy();
            if ( bLive && pWater->_shape == WaterBodyShape::Ocean )
                return pWater;
        }
        return nullptr;
    }

    uint32 WaterBodyComponent::computeOceanLevelCount( float32 halfExtent, float32 cellSize )
    {
        uint32  levelCount = 1;
        float32 reach      = static_cast<float32>( kOceanInnerHalfCells ) * cellSize;
        while ( reach < halfExtent && levelCount < kOceanMaxLevelCount )
        {
            reach *= 2.0f;
            ++levelCount;
        }
        return levelCount;
    }

    float3 WaterBodyComponent::computeOceanCenter( const float3& viewPosition ) const
    {
        const uint32  levelCount = computeOceanLevelCount( 0.5f * MathUtil::max( _size._x, _size._y ), _cellSize );
        const float32 step       = _cellSize * static_cast<float32>( 1u << ( levelCount - 1 ) );
        return float3{ MathUtil::floor( viewPosition._x / step ) * step, _surfaceOrigin._y, MathUtil::floor( viewPosition._z / step ) * step };
    }

    void WaterBodyComponent::followView( const GameObjectManager& manager, const float3& viewPosition )
    {
        WaterBodyComponent* const pOcean = findOcean( manager );
        if ( pOcean == nullptr || pOcean->_batch == nullptr )
            return;
        const float3 center = pOcean->computeOceanCenter( viewPosition );
        if ( center == pOcean->_drawCenter )
            return;
        pOcean->_drawCenter = center;
        pOcean->_batch->setWorld( 0, float4x4::makeTranslation( center ) );
    }

    const WaterBodyComponent* WaterBodyComponent::findSurfaceAt( const GameObjectManager& manager, const float3& point, float32& outHeight, float3& outFlowVelocity )
    {
        const WaterBodyComponent* pWater = nullptr;
        // 겹친 물(폭포 위 강 · 아래 웅덩이)은 점 위에 있는 수면 가운데 가장 낮은 것, 모두 아래면 가장 높은 것이다.
        // shortcut: 물에는 바닥이 없어 위 강 밑의 허공은 위 강으로 본다. 그런 지형이 생기면 물에 깊이 칸을 둔다.
        const auto consider = [&point, &pWater, &outHeight, &outFlowVelocity]( const WaterBodyComponent& water )
        {
            FlowSample sample{};
            if ( water.tryGetFlow( point._x, point._z, sample ) == false )
                return;
            const float32 height = sample._baseHeight + water.computeWaveHeight( point._x, point._z, -1.0f );
            if ( pWater != nullptr )
            {
                const bool bAbove  = height >= point._y;
                const bool bCloser = bAbove ? height < outHeight : height > outHeight;
                const bool bBetter = bAbove == ( outHeight >= point._y ) ? bCloser : bAbove;
                if ( bBetter == false )
                    return;
            }
            pWater          = &water;
            outHeight       = height;
            outFlowVelocity = sample._velocity;
        };
        (void)manager.getSubsystem<SceneSpatialGridSubsystem>().findFirstAt<WaterBodyComponent>(
            WaterBodyComponentInternal::kSpatialLayer, point._x, point._z, manager.getComponentRegistry().getAll<WaterBodyComponent>(), [&consider]( const WaterBodyComponent& water )
        {
            if ( water._shape != WaterBodyShape::Ocean )
                consider( water );
            return false; // 덮는 물을 모두 본다
        } );
        const WaterBodyComponent* const pOcean = pWater == nullptr ? findOcean( manager ) : nullptr;
        if ( pOcean != nullptr )
            consider( *pOcean );
        return pWater;
    }
} // namespace sw
