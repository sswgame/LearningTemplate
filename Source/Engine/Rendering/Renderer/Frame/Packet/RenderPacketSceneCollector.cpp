#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/Packet/RenderPacketSceneCollector.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"

#include "Engine/Animation/Scene/AnimationSubsystem.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/2D/Render2DSettings.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/GPUUploadQueue.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderer.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderFramePacket.h"
#include "Engine/Rendering/Renderer/Frame/View/RenderView.h"
#include "Engine/Rendering/Renderer/Hair/StrandHairColliderUtil.h"
#include "Engine/Rendering/Renderer/Lighting/FrameShadowData.h"
#include "Engine/Rendering/Renderer/Lighting/GPULightBuffer.h"
#include "Engine/Rendering/Renderer/Lighting/SceneVoxelizeInput.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneBuilder.h"
#include "Engine/Rendering/Visual/Component/DirectionalLightComponent.h"
#include "Engine/Rendering/Visual/Component/LightComponent.h"
#include "Engine/Rendering/Visual/MeshLODSubsystem.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/World/UIWidgetComponentSubsystem.h"
#include "Engine/World/Environment/Fog/SmokeCloudComponent.h"
#include "Engine/World/Environment/Foliage/FoliageComponent.h"
#include "Engine/World/Environment/Mask/MaskVolumeComponent.h"
#include "Engine/World/Environment/SceneEnvironmentSubsystem.h"
#include "Engine/World/Environment/Terrain/TerrainComponent.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Scene/Scene.h"

namespace sw
{
    SW_GLOBAL_VARIABLE( float32, gv_lodCrossfadeSeconds, 0.25f, "GPU 인스턴스 LOD 단계 전환의 상보 디더 크로스페이드 시간(초) — 0 이하면 크로스페이드 없이 바로 바꾼다" );

    namespace
    {
        struct RenderPacketSceneCollectorInternal
        {
            /** @brief 켜진 @p TComponent 마다 그리기 값(`writeDrawData`)을 등록 순서로 @p outList 에 싣습니다(데칼 · 지역 안개 볼륨). */
            template <typename TComponent, typename TData>
            static void collectDrawData( const Scene& scene, vector<TData>& outList )
            {
                outList.clear();
                const GameObjectManager* pObjects = scene.getObjectManager();
                if ( pObjects == nullptr )
                    return;
                for ( const TComponent* pComponent : pObjects->getComponentRegistry().getAll<TComponent>() )
                {
                    if ( pComponent == nullptr || pComponent->isActiveInHierarchy() == false )
                        continue;
                    pComponent->writeDrawData( outList.emplace_back() );
                }
            }

            /** @brief 켜진 연막 구름이 든 구멍을 싣습니다. 여러 구름에 걸친 구멍은 겹쳐 실린다(셰이더가 최대값을 써 그림은 같다). */
            static void collectSmokeHoles( const Scene& scene, vector<SmokeHoleDrawData>& outList )
            {
                outList.clear();
                const GameObjectManager* pObjects = scene.getObjectManager();
                if ( pObjects == nullptr )
                    return;
                for ( const SmokeCloudComponent* pCloud : pObjects->getComponentRegistry().getAll<SmokeCloudComponent>() )
                {
                    if ( pCloud == nullptr || pCloud->isActiveInHierarchy() == false )
                        continue;
                    for ( const SmokeHole& hole : pCloud->getHoles() )
                    {
                        outList.push_back( SmokeHoleDrawData{ hole._start, hole._radius, hole._end, hole.computeStrength() } );
                    }
                }
            }

            /** @brief 시점 @p viewPosition 의 안개를 싣습니다. 시점이 물속이면 물의 안개가 컴포넌트의 값을 덮는다(환경 칸 `SceneEnvironmentSubsystem` 의 기본 원천). */
            static void collectFog( RenderFramePacket& packet, const Scene& scene, const float3& viewPosition )
            {
                const GameObjectManager* pObjects = scene.getObjectManager();
                const bool               bHasFog  = pObjects != nullptr && pObjects->getSubsystem<SceneEnvironmentSubsystem>().tryGetFog( viewPosition, packet._fog );
                packet._bHasFog                   = bHasFog ? SW_TRUE : SW_FALSE;
            }

            /**
             * @brief 씬의 키라이트를 패킷의 주 광원(방향 · 세기 · 색 · 앰비언트)으로 싣고 고른 방향광 둘을 돌려줍니다. 주 패킷과 미리보기 패킷이 같은 규칙으로 부릅니다.
             * @details 주광은 씬이 갖고, 렌더 스레드는 패킷으로만 받는다(렌더 스레드에서 씬을 조회할 수 없다).
             */
            static RenderPacketSceneCollector::KeyLights writeKeyLight( RenderFramePacket& packet, Scene& scene )
            {
                // 그림자 행렬은 그림자 맵을 가져가는 빛(`DirectionalLightComponent::findShadowCasting`)에서 — 라이트 목록의 그림자 플래그와 같은 빛이다.
                RenderPacketSceneCollector::KeyLights lights;
                lights._pLight       = DirectionalLightComponent::findActive( scene.getObjectManager() );
                lights._pShadowLight = DirectionalLightComponent::findShadowCasting( scene.getObjectManager() );
                if ( lights._pLight != nullptr )
                {
                    const float3 dir          = lights._pLight->getLightDirection();
                    const float3 color        = lights._pLight->getLinearColor();
                    packet._lightDirIntensity = float4{ dir._x, dir._y, dir._z, lights._pLight->getIntensity() };
                    packet._lightColorAmbient = float4{ color._x, color._y, color._z, lights._pLight->getAmbient() };
                    packet._bHasLight         = SW_TRUE;
                }
                return lights;
            }
        };
    } // namespace

    RenderPacketSceneCollector::RenderPacketSceneCollector()
        : _gpuSceneBuilder{ nullptr }
        , _listLODView{}
        , _listCutScratch{}
        , _listShadowLight{}
        , _localShadowAtlas{}
        , _lightProbeElement{}
        , _lensFlareTable{}
        , _bGPUInstanceLODCapable{ SW_FALSE }
    {
    }

    RenderPacketSceneCollector::~RenderPacketSceneCollector() = default;

    void RenderPacketSceneCollector::initialize( IRHIDevice& device )
    {
        if ( _gpuSceneBuilder == nullptr )
            _gpuSceneBuilder = make_unique<GPUSceneBuilder>();
        // GT 쪽 GPUScene 이 배치를 만든다. 텍스처를 인덱스로 고를 수 있는 백엔드면 머티리얼이 달라도
        // 셰이더 타입 단위로 합친다(언리얼 GPUScene).
        const bool bMergeBatchesAcrossMaterials = device.supportsNativeBindlessSampling();
        // GPU 인스턴스 LOD 는 컬링 컴퓨트가 단계를 고르므로 GPU 컬링 능력이 있는 백엔드만이다(DX11 은 CPU 단계 선택이 남는다).
        _bGPUInstanceLODCapable = device.getCapabilities()._bGPUCulling != SW_FALSE;
        _gpuSceneBuilder->setMergeBatchesAcrossMaterials( bMergeBatchesAcrossMaterials );
    }

    void RenderPacketSceneCollector::shutdown()
    {
        _listVoxelUploadScene.clear(); // 복셀 장면이 메시를 쥔다 — 디바이스가 살아 있을 때 놓는다
        _gpuSceneBuilder->clear();
    }

    void RenderPacketSceneCollector::destroy()
    {
        _gpuSceneBuilder.reset();
    }

    bool RenderPacketSceneCollector::shouldMergeBatchesAcrossMaterials() const
    {
        return _gpuSceneBuilder != nullptr && _gpuSceneBuilder->shouldMergeBatchesAcrossMaterials();
    }

    RenderPacketSceneCollector::KeyLights RenderPacketSceneCollector::collectLights( RenderFramePacket& packet, Scene& activeScene )
    {
        // 주광은 씬이 갖고, 렌더 스레드는 패킷으로만 받는다. executePacket 은 _pScene 을
        // null 로 두므로 렌더 스레드에서 씬을 조회할 수 없다.
        const KeyLights lights = RenderPacketSceneCollectorInternal::writeKeyLight( packet, activeScene );

        // 하늘도 씬이 갖는다. 없으면 스카이 패스가 그리지 않는다(배경은 SceneColor 클리어 색).
        GameObjectManager*         pActiveObjects = activeScene.getObjectManager();
        SceneEnvironmentSubsystem* pEnvironment   = pActiveObjects != nullptr ? &pActiveObjects->getSubsystem<SceneEnvironmentSubsystem>() : nullptr;
        packet._bHasSky                           = ( pEnvironment != nullptr && pEnvironment->tryGetSky( packet._sky ) ) ? SW_TRUE : SW_FALSE;
        // 볼륨 구름의 품질 — 끈 품질 단계 · 플랫폼이면 평면 구름으로 싣는다(렌더 스레드는 설정을 읽지 않는다).
        packet._sky._clouds.applyQuality( engine::EngineScopeUtil::getSubsystem<EngineConfig>()._render._skyClouds );
        // 스카이 라이트 — 하늘을 거칠기 단계마다 거른 환경광이다. 하늘이 바뀐 프레임에만 다시 거르고(`SkyLightCache`), 하늘이 없으면 없다(그 씬의 환경광은 앰비언트 색이다).
        const SkyLightData* const pSkyLight = _skyLight.update( packet._bHasSky != SW_FALSE ? &packet._sky : nullptr, engine::EngineScopeUtil::getSubsystem<EngineConfig>()._render._skyLight );

        // 씬의 모든 라이트다. 방향광 · 점광 · 스폿이 한 목록으로 간다. 위의 키라이트는 앰비언트의 출처이고, 목록이 비면
        // 그 씬은 환경광만 받는다(키라이트로 대신 비추지 않는다). 그림자를 켠 점광 · 스폿은 번호 · 정체를 따로 받아 아래에서 아틀라스 칸을 준다.
        GPULightBuffer::collectSceneLights( &activeScene, packet._listLight, &_listShadowLight, &_lightProbeElement, &packet._listLightCookie, &packet._listRealtimeProbe, pSkyLight );
        packet._pLightProbe = _lightProbeElement.getElements();
        packet._skyLight    = _lightProbeElement.getSkyLight();
        collectLensFlares( packet, activeScene );
        packet._pendingAssetCount = _lightProbeElement.countLoadingProfiles() + _lensFlareTable.countLoading();
        RenderPacketSceneCollectorInternal::collectDrawData<DecalComponent>( activeScene, packet._listDecal );
        // 겹친 데칼은 차례가 큰 것이 위다(언리얼 Sort Order). 같은 차례는 등록 순서(안정 정렬).
        VectorUtil::sort<SortStability::Stable>( packet._listDecal, []( const DecalDrawData& left, const DecalDrawData& right )
        { return left._sortOrder < right._sortOrder; } );
        // 지역 안개 볼륨은 등록 순서다. 상한 · 화면 거르기는 렌더 스레드가 한다(`FrameFog::uploadLocalVolumes`).
        RenderPacketSceneCollectorInternal::collectDrawData<LocalFogVolumeComponent>( activeScene, packet._listLocalFogVolume );
        RenderPacketSceneCollectorInternal::collectSmokeHoles( activeScene, packet._listSmokeHole );
        StrandHairColliderUtil::collectDrawData( activeScene, packet._listStrandHair );
        // 마스크 볼륨 — 라이트 버퍼 꼬리로 가서 효과의 픽셀이 읽는다(water.hlsl 등).
        if ( pActiveObjects != nullptr )
            MaskVolumeComponent::collectGPUElements( *pActiveObjects, packet._listMaskVolume );
        else
            packet._listMaskVolume.clear();
        // 항적 원천 — 물 수면 가까이에 있는 것만 싣는다(수면 질의는 게임 스레드의 것이다).
        if ( pActiveObjects != nullptr )
            WaterWakeComponent::collectDrawData( *pActiveObjects, packet._listWaterWake );
        else
            packet._listWaterWake.clear();
        // 표면 변형 층도 씬이 갖는다 — 없으면 빈 값이라 셰이더가 정점을 옮기지 않는다.
        if ( pEnvironment == nullptr || pEnvironment->tryGetSurfaceDeform( packet._surfaceDeform ) == false )
            packet._surfaceDeform = SurfaceDeformBinding{};
        // 비 가림 맵 — 컴포넌트가 없는 씬도 강수가 읽으므로 기본값을 싣고, 품질이 크기를 정한다(0 이면 없다). 읽는 것이 없는 프레임은 렌더러가 그리지 않는다.
        if ( pEnvironment == nullptr || pEnvironment->tryGetRainOcclusion( packet._rainOcclusion ) == false )
            packet._rainOcclusion = RainOcclusionSettings{};
        packet._rainOcclusion._resolution = engine::EngineScopeUtil::getSubsystem<EngineConfig>()._render._rainOcclusionResolution;
        packet._materialGlobals           = pEnvironment != nullptr ? pEnvironment->collectMaterialGlobals() : MaterialGlobals{};
        packet._environmentIdentity       = pEnvironment != nullptr ? pEnvironment->getIdentity() : IdentityToken{};
        return lights;
    }

    void RenderPacketSceneCollector::collectLensFlares( RenderFramePacket& packet, const Scene& activeScene )
    {
        packet._listLensFlare.clear();
        _lensFlareTable.begin();
        const GameObjectManager* pObjects = activeScene.getObjectManager();
        if ( pObjects == nullptr )
            return;
        const ComponentRegistry& registry = pObjects->getComponentRegistry();
        // 플레어를 그리는 종류는 처리 표가 정한다(2D 빛은 화면 평면에 있어 렌즈를 지나지 않고, 면광원은 플레어 모양이 아직 없다).
        for ( const LightType type : EnumRange<LightType>{} )
        {
            if ( LightTypeTable::hasFeature( type, LightFeatureFlags::LensFlare ) == false )
                continue;
            for ( const LightComponent* pLight : registry.getAll<LightComponent>( LightComponent::getRegistryIndex( type ) ) )
            {
                const bool bInactive = pLight == nullptr || pLight->isActiveInHierarchy() == false;
                if ( bInactive || pLight->getLensFlarePath().empty() )
                    continue;
                // 렌더 스레드는 이번 프레임의 판을 스냅숏으로 쥔다(다시 읽기가 그리는 도중의 내용을 바꾸지 않는다).
                shared_ptr<const LensFlareAsset> pAsset = _lensFlareTable.findOrRequest( pLight->getLensFlarePath() );
                if ( pAsset == nullptr )
                    continue;
                GPULight element{};
                pLight->writeGPULight( element );
                const float3     color = pLight->getLinearColor() * pLight->getIntensity();
                LensFlareRequest request;
                request._position     = pLight->getLightPosition();
                request._direction    = float3{ element._directionType._x, element._directionType._y, element._directionType._z };
                request._color        = color;
                request._bDirectional = type == LightType::Directional ? SW_TRUE : SW_FALSE;
                request._pAsset       = std::move( pAsset );
                packet._listLensFlare.push_back( std::move( request ) );
            }
        }
        _lensFlareTable.finish();
    }

    void RenderPacketSceneCollector::applyMainCamera( RenderFramePacket& packet, Scene& activeScene, CameraComponent& camera )
    {
        RenderPacketSceneCollectorInternal::collectFog( packet, activeScene, camera.getCameraPosition() );
        // 투명 정렬의 깊이 — 직교 카메라는 시선 축(같은 Z 의 스프라이트가 카메라를 따라 앞뒤가 바뀌지 않게), 원근은 거리(*.render2d.xml).
        _gpuSceneBuilder->setTransparentSortAxis( engine::EngineScopeUtil::getSubsystem<Render2DSettings>().computeTransparentSortAxis( camera.isOrthographic(), camera.getCameraForward() ) );
    }

    void RenderPacketSceneCollector::populateShadows( RenderFramePacket& packet, const KeyLights& lights )
    {
        FrameShadowData::populateFrame( lights.getShadowCaster(), packet._bHasViewProj == SW_TRUE ? &packet._viewProj : nullptr, packet._settings._shadowMapResolution,
                                        engine::EngineScopeUtil::getSubsystem<EngineConfig>()._render, _listShadowLight, _localShadowAtlas, packet._listLight, packet._shadow );
    }

    void RenderPacketSceneCollector::populateViewShadows( RenderFramePacket& packet, const KeyLights& lights ) const
    {
        const RenderSettings& renderConfig = engine::EngineScopeUtil::getSubsystem<EngineConfig>()._render;
        for ( RenderViewRequest& view : packet._listView )
        {
            if ( view._bRender == SW_TRUE )
                view._shadow = FrameShadowData::makeViewShadowFor( lights.getShadowCaster(), view._viewProj, renderConfig, packet._shadow );
        }
    }

    void RenderPacketSceneCollector::setLODViews( GameObjectManager& objects, const vector<LODView>& listView )
    {
        objects.getSubsystem<AnimationSubsystem>().setLODViews( listView );
        objects.getSubsystem<MeshLODSubsystem>().setViews( listView );
    }

    void RenderPacketSceneCollector::updateLODViews( const RenderFramePacket& packet, Scene& activeScene, bool bViewCut )
    {
        // 애니메이션 LOD · 메시 LOD 의 뷰 — 주 시점과 이번 프레임에 그리는 추가 뷰(CCTV · 분할 화면). 다음 프레임 판정이 이것으로 가시성 · 화면 크기를 본다.
        // 갱신 주기로 쉬는 추가 뷰는 넣지 않는다 — 그 뷰에만 보이는 캐릭터는 그 뷰가 그리는 프레임에만 포즈를 만든다.
        GameObjectManager* pObjects = activeScene.getObjectManager();
        if ( pObjects == nullptr )
            return;
        _listLODView.clear();
        if ( packet._bHasViewProj == SW_TRUE )
            _listLODView.push_back( LODView::make( packet._viewProj, packet._cameraPosition ) );
        for ( const RenderViewRequest& view : packet._listView )
        {
            if ( view._bRender == SW_FALSE )
                continue;
            LODView& lodView     = _listLODView.emplace_back( LODView::make( view._viewProj, view._position ) );
            lodView._bHostDriven = view._bHostDriven;
        }
        setLODViews( *pObjects, _listLODView );
        if ( bViewCut == false || packet._bHasViewProj == SW_FALSE )
        {
            // 새로 읽은 지형은 여기서 첫 LOD 를 고르고, 백그라운드로 다 지은 청크를 스냅샷 앞에서 등록한다(틱하지 않는 편집 모드 · 미리보기 씬도 그렇다).
            pObjects->forEachActiveRegistered<TerrainComponent>( _listCutScratch, []( TerrainComponent& terrain )
            { terrain.chooseInitialLODs(); } );
            return;
        }
        // 컷 · 순간 이동한 프레임은 LOD 이력을 지우고 스냅샷 앞에서 최종 단계를 고른다(언리얼 `bCameraCut` 이 LOD 이력을 버리는 자리).
        // GPU 인스턴스 LOD · HZB · TAA 는 뷰의 `_bCut` 이, 텍스처 스트리밍 바퀴는 메시 LOD 의 컷 번호가 맡는다.
        pObjects->flushSceneTransforms();
        pObjects->getSubsystem<MeshLODSubsystem>().selectForViewCut();
        // 지형 · 식생은 틱이 카메라 갱신 앞에서 옛 시점으로 골랐다. 지형은 새로 지을 메시를 워커에 넘기고 다 될 때까지 앞 LOD 를 그린다(결정적 실행은 이 프레임에 짓는다).
        pObjects->forEachActiveRegistered<TerrainComponent>( _listCutScratch, [&packet]( TerrainComponent& terrain )
        { terrain.requestLODs( packet._cameraPosition, false ); } );
        pObjects->forEachActiveRegistered<FoliageComponent>( _listCutScratch, [&packet]( FoliageComponent& foliage )
        { foliage.updateView( packet._cameraPosition, false ); } );
    }

    void RenderPacketSceneCollector::populateGPUSceneSnapshot( RenderFramePacket& packet, Scene* pActiveScene, GPUUploadQueue* pUploadQueue )
    {
        _gpuSceneBuilder->setGPUInstanceLODEnabled( _bGPUInstanceLODCapable != SW_FALSE );
        _gpuSceneBuilder->setGPUInstanceLODCrossfadeSeconds( Duration::fromSeconds( static_cast<float32>( gv_lodCrossfadeSeconds ) ) );
        populateSnapshot( packet, pActiveScene, pUploadQueue );
    }

    void RenderPacketSceneCollector::fillSceneView( RenderFramePacket& outPacket, Scene& scene, const RenderSceneViewDesc& view, GPUUploadQueue* pUploadQueue )
    {
        outPacket._bValid             = SW_TRUE;
        outPacket._outputRenderTarget = view._outputRenderTarget;
        outPacket._viewportWidth      = view._width;
        outPacket._viewportHeight     = view._height;
        outPacket._mainView           = view._settings;
        outPacket.setMainView( view._viewProj, view._cameraPosition );
        // 주 화면과 같은 단계다(`RenderPacketBuilder::populateScene`). 안개는 카메라 컴포넌트가 아니라 시점 위치로 고른다.
        const KeyLights lights = collectLights( outPacket, scene );
        RenderPacketSceneCollectorInternal::collectFog( outPacket, scene, outPacket._cameraPosition );
        populateShadows( outPacket, lights );
        updateLODViews( outPacket, scene, false ); // 화면 밖 캡처는 게임 화면의 LOD 이력을 건드리지 않는다
        _gpuSceneBuilder->setGPUInstanceLODEnabled( false );
        populateSnapshot( outPacket, &scene, pUploadQueue );
    }

    void RenderPacketSceneCollector::populateSnapshot( RenderFramePacket& packet, Scene* pScene, GPUUploadQueue* pUploadQueue )
    {
        _gpuSceneBuilder->populateFromScene( pScene, packet._cameraPosition );
        // 추가 뷰(CCTV · PiP)는 자기 눈으로 투명을 정렬한다 — 주 카메라 순서로 그리면 반대편을 보는 뷰에서 앞뒤가 뒤집힌다.
        _gpuSceneBuilder->computeViewTransparentOrders( packet._listView );

        // 그릴 것이 정해졌으니 스냅샷을 내보내기 전에 GPU 쪽을 만들어 둔다. 렌더 스레드는 그리기만
        // 하면 된다(새 메시가 등장한 프레임에 RT 가 정점 버퍼 생성을 떠안지 않게).
        if ( pUploadQueue != nullptr )
        {
            _gpuSceneBuilder->requestGPUUploads( *pUploadQueue );
            requestVoxelMeshUploads( packet, *pUploadQueue );
            pUploadQueue->flush();
        }

        SW_PROFILE_SCOPE( "GT.Packet.export" );
        _gpuSceneBuilder->exportCPUSnapshot( packet._gpuScene );
        packet._gpuScene._bMeshesCreatedBeforeHandoff = ( pUploadQueue != nullptr && pUploadQueue->shouldCreateMeshes() ) ? SW_TRUE : SW_FALSE;
    }

    void RenderPacketSceneCollector::requestVoxelMeshUploads( const RenderFramePacket& packet, GPUUploadQueue& queue )
    {
        // 실시간 프로브의 복셀은 렌더 프록시의 GPU 정점으로 칠한다 — 화면 배치에 없는 가리개도 같은 큐가 넘기기 전에 만든다(만드는 쪽은 하나다). 장면이 바뀐 프레임에만 훑는다.
        _listVoxelUploadScene.resize( packet._listRealtimeProbe.size() );
        for ( size_t index = 0; index < packet._listRealtimeProbe.size(); ++index )
        {
            const shared_ptr<const SceneVoxelizeInput>& pVoxelScene = packet._listRealtimeProbe[index]._pVoxelScene;
            if ( pVoxelScene == _listVoxelUploadScene[index] )
                continue;
            const auto requestSource = [&queue]( const SceneVoxelizeInput::VoxelSource& source )
            {
                if ( source.hasMesh() && source._mesh->isDynamic() == false )
                    queue.requestMesh( source._mesh );
            };
            // 정적 층을 나눠 든 장면(움직이는 것만 바뀐 프레임)은 움직이는 목록만 본다.
            const bool bStaticSame       = _listVoxelUploadScene[index] != nullptr && _listVoxelUploadScene[index]->_pListStaticSource == pVoxelScene->_pListStaticSource;
            _listVoxelUploadScene[index] = pVoxelScene;
            if ( bStaticSame == false )
            {
                for ( const SceneVoxelizeInput::VoxelSource& source : pVoxelScene->getStaticSources() )
                {
                    requestSource( source );
                }
            }
            for ( const SceneVoxelizeInput::VoxelMovingSource& moving : pVoxelScene->_listMovingSource )
            {
                requestSource( moving._source );
            }
        }
    }

    void RenderPacketSceneCollector::resolveMarkerInstanceSlots( RenderFramePacket& packet, const UISubsystem* pUISystem, const Scene* pActiveScene ) const
    {
        const bool bNoMarkerScene = packet._canvas._listMarker.empty() || pUISystem == nullptr || pActiveScene == nullptr;
        if ( bNoMarkerScene || _gpuSceneBuilder == nullptr )
            return;
        // 기록이 다른 관리자(미리보기 씬)의 것이면 프리미티브 번호가 이 스냅샷의 것이 아니다 — 월드 점을 쓴다.
        if ( engine::EngineScopeUtil::getSubsystem<UIWidgetComponentSubsystem>().getMarkers().getGPUMarkerManager() != pActiveScene->getObjectManager() )
            return;
        for ( CanvasMarkerRecord& record : packet._canvas._listMarker )
        {
            if ( record._bActive != 0 && record._primitiveIndex != constant::InvalidIndex::kUint32 )
                record._instanceSlot = _gpuSceneBuilder->findOpaqueInstanceSlot( record._primitiveIndex );
        }
    }
} // namespace sw
