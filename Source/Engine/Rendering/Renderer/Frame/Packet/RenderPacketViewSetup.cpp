#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/Packet/RenderPacketViewSetup.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Platform/Window/FramePacer.h"
#include "Engine/Platform/Window/PlatformThermal.h"
#include "Engine/Rendering/Graphics/View/LODView.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderer.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderFramePacket.h"
#include "Engine/Rendering/Renderer/Frame/View/DynamicResolutionController.h"
#include "Engine/Rendering/Renderer/Frame/View/RealtimeReflectionCapture.h"
#include "Engine/Rendering/Renderer/Frame/View/RenderView.h"
#include "Engine/Rendering/Renderer/Frame/View/RenderViewCollector.h"
#include "Engine/Rendering/Renderer/Frame/View/RenderViewScheduler.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Scene/Scene.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    SW_GLOBAL_VARIABLE( bool, gv_autoRenderScale, false,
                        "자동 렌더 배율(사용자 설정 graphics.autoRenderScale) — 열 상태의 상한을 걸고, GPU 프레임 시간이 예산(프레임 상한의 주기, 없으면 _budget)을 깨면 주 시점 렌더 배율을 한 단계씩 내리고 여유가 오래 가면 올린다 (gv_renderScale 에 곱해진다, 값은 EngineConfig _render._autoRenderScale)" );

    RenderPacketViewSetup::RenderPacketViewSetup()
        : _renderViewScheduler{ nullptr }
        , _reflectionCapture{ nullptr }
        , _renderViewClock{ 0.0 }
        , _lastHiddenViewCount{ 0 }
        , _lastOverflowViewCount{ 0 }
        , _lastDrawnViewCount{ 0 }
        , _postProcessMaterials{}
        , _dynamicResolutionController{ nullptr }
        , _lastAutoRenderScale{ 1.0f }
        , _forcedAutoRenderScale{ 0.0f }
        , _forcedThermalStatus{ ThermalStatus::Unknown }
        , _thermalStatus{ ThermalStatus::Unknown }
        , _bAutoRenderScaleActive{ SW_FALSE }
        , _bMissingCameraReported{ SW_FALSE }
        , _bOriginShifted{ SW_FALSE }
        , _thermalQueryCountdown{ 0 }
        , _lastMainCameraID{ 0 }
        , _lastWorldOrigin{}
        , _lastGameOutputWidth{ 0 }
        , _lastGameOutputHeight{ 0 }
    {
    }

    RenderPacketViewSetup::~RenderPacketViewSetup() = default;

    void RenderPacketViewSetup::initialize()
    {
        if ( _renderViewScheduler == nullptr )
            _renderViewScheduler = make_unique<RenderViewScheduler>();
        if ( _reflectionCapture == nullptr )
            _reflectionCapture = make_unique<RealtimeReflectionCapture>();
    }

    void RenderPacketViewSetup::destroy()
    {
        _renderViewScheduler.reset();
        _reflectionCapture.reset();
        _postProcessMaterials.releaseAll();
    }

    void RenderPacketViewSetup::resolvePostProcessMaterials( RenderFramePacket& packet )
    {
        _postProcessMaterials.resolve( packet._mainView );
        for ( RenderViewRequest& request : packet._listView )
        {
            _postProcessMaterials.resolve( request._settings );
        }
        _postProcessMaterials.endFrame();
    }

    float32 RenderPacketViewSetup::updateDynamicResolution( const FrameRenderer* pFrameRenderer )
    {
        // 고정 값은 GPU 시간과 무관하게 단계를 만든다(언리얼 r.DynamicRes.TestScreenPercentage 자리 — 개발 도구가 건다). 조정기는 건드리지 않는다.
        if ( _forcedAutoRenderScale > 0.0f )
        {
            _lastAutoRenderScale = MathUtil::min( 1.0f, _forcedAutoRenderScale );
            return _lastAutoRenderScale;
        }
        _lastAutoRenderScale = updateDynamicResolutionScale( pFrameRenderer );
        return _lastAutoRenderScale;
    }

    float32 RenderPacketViewSetup::updateDynamicResolutionScale( const FrameRenderer* pFrameRenderer )
    {
        if ( gv_autoRenderScale == false )
        {
            if ( _bAutoRenderScaleActive )
            {
                _dynamicResolutionController->reset();
                _bAutoRenderScaleActive = SW_FALSE;
            }
            return 1.0f;
        }
        if ( _bAutoRenderScaleActive == false )
        {
            // 켤 때마다 엔진 설정의 지금 값(품질 단계 · 다시 읽기 반영)을 받는다. 값은 엔진 설정을 읽을 때 검사했다.
            if ( _dynamicResolutionController == nullptr )
                _dynamicResolutionController = make_unique<DynamicResolutionController>();
            if ( _dynamicResolutionController->configure( engine::EngineScopeUtil::getSubsystem<EngineConfig>()._render._autoRenderScale ) == false )
                return 1.0f; // 읽기가 검사했으니 오지 않는 길
            _bAutoRenderScaleActive = SW_TRUE;
        }
        // 열 제한은 GPU 시간보다 먼저 온다. 제한이 걸린 뒤 GPU 시간이 늘기를 기다리지 않고 예산과 상한을 바로 낮춘다.
        const ThermalStatus thermalBefore = _dynamicResolutionController->getThermalStatus();
        const ThermalStatus thermal       = pollThermalStatus();
        if ( thermal != thermalBefore )
        {
            _dynamicResolutionController->setThermalStatus( thermal );
            SW_LOG_INFO_ID( "RenderPacketBuilder.ThermalStatus", "Thermal status %# -> %# (auto render scale cap %#)", EnumNameCache::getEnumName( thermalBefore ), EnumNameCache::getEnumName( thermal ),
                            _dynamicResolutionController->getMaxScale() );
        }
        // 입력은 GPU 프레임 시간이다(벽시계는 vsync 에 묶여 여유가 서지 않는다). 시계가 없는 렌더러(테스트)는 표본이 없어 배율이 그대로다.
        if ( pFrameRenderer == nullptr )
            return _dynamicResolutionController->getScale();
        const GPUFrameTimer& clock = pFrameRenderer->getGPUFrameTimer();
        if ( _dynamicResolutionController->applyTimerState( clock.getState() ) == false )
        {
            SW_LOG_WARNING_ONCE_ID( "RenderPacketBuilder.AutoRenderScaleNoGPUTimestamps", "gv_autoRenderScale is on but the device has no GPU timestamps - only the thermal cap applies" );
            return _dynamicResolutionController->getScale();
        }
        _dynamicResolutionController->setFrameRateLimit( gv_frameRateLimit );
        const float32 before = _dynamicResolutionController->getScale();
        const float32 scale  = _dynamicResolutionController->update( clock.getLatest() );
        if ( scale != before )
            SW_LOG_INFO_ID( "RenderPacketBuilder.AutoRenderScale", "Auto render scale %# -> %#", before, scale );
        return scale;
    }

    ThermalStatus RenderPacketViewSetup::pollThermalStatus()
    {
        if ( _forcedThermalStatus != ThermalStatus::Unknown )
            return _forcedThermalStatus;
        if ( _thermalQueryCountdown == 0 )
        {
            _thermalStatus         = PlatformThermal::queryStatus();
            _thermalQueryCountdown = kThermalQueryFrameInterval;
        }
        --_thermalQueryCountdown;
        return _thermalStatus;
    }

    bool RenderPacketViewSetup::isMainViewCut( uint64 previousCameraID, uint64 cameraID, const double3& previousOrigin, const double3& origin )
    {
        return previousCameraID != cameraID || previousOrigin != origin;
    }

    uint32 RenderPacketViewSetup::computeMaxCameraViewCount( uint32 maxExtraViewCount, bool bCaptureView )
    {
        return bCaptureView && maxExtraViewCount > 1 ? maxExtraViewCount - 1 : maxExtraViewCount;
    }

    RenderPacketViewSetup::MainView RenderPacketViewSetup::populateMainView( RenderFramePacket& packet, const FrameViewports& views, const ViewCameraProviderDelegate& sceneViewCameraProvider,
                                                                             Scene& activeScene, const FrameRenderer* pFrameRenderer )
    {
        const bool bSceneMain = views.isSceneViewMain();
        MainView   mainView;
        // 고르지 못하면 아래 게임 카메라 조회가 nullptr 이고, 주 시점 없는 프레임으로 한 번 알린다(`_bMissingCameraReported`).
        activeScene.resolveActiveGameCamera();
        // 핫 리로드 · 씬 전환 · 씬 틱이 GameObject 를 파괴했을 수 있으므로 여기서 조회한다. 씬 뷰 카메라는 씬 뷰가 있을 때만 묻는다.
        CameraComponent* pSceneViewCamera = ( views._scene.isValid() && sceneViewCameraProvider.isBound() ) ? sceneViewCameraProvider() : nullptr;
        if ( pSceneViewCamera != nullptr && pSceneViewCamera->isActiveInHierarchy() == false )
            pSceneViewCamera = nullptr;
        CameraComponent* pCam = bSceneMain ? pSceneViewCamera : nullptr;
        if ( pCam == nullptr || pCam->isActiveInHierarchy() == false )
            pCam = activeScene.getActiveGameCamera();
        // 주 출력의 크기 — 게임 뷰 RT 면 그 크기, 백버퍼 경로면 스왑체인 크기다(`RenderPacketBuilder::populateScene` 이 풀어 두었다). 화면 사각형 뷰 · 주 시점 사각형의 비율이 이것을 본다.
        const uint32 outputWidth  = packet._viewportWidth;
        const uint32 outputHeight = packet._viewportHeight;
        _lastGameOutputWidth      = bSceneMain ? 0u : outputWidth;
        _lastGameOutputHeight     = bSceneMain ? 0u : outputHeight;
        // 화면에 나가는 뷰(주 시점 · 화면 사각형)가 같은 값을 쓴다. 주 시점이 없는 프레임에도 화면 사각형 뷰는 실리므로 카메라와 상관없이 프레임마다 한 번 갱신한다.
        const float32 autoRenderScale = updateDynamicResolution( pFrameRenderer );
        packet._bWantsGPUFrameTime    = _bAutoRenderScaleActive;
        if ( pCam != nullptr )
        {
            // 주 시점의 출력 설정(사각형 · 배율 · 끌 기능)과 컷 표시. 비율은 사각형의 것이다(분할 화면의 한 칸).
            packet._mainView     = RenderViewCollector::makeMainSettings( pCam, autoRenderScale );
            mainView._bCameraCut = packet._mainView._bCut == SW_TRUE || _lastMainCameraID != pCam->getComponentID();
            if ( isMainViewCut( _lastMainCameraID, pCam->getComponentID(), _lastWorldOrigin, activeScene.getWorldOrigin() ) )
                packet._mainView._bCut = SW_TRUE;
            _bOriginShifted          = _lastMainCameraID == pCam->getComponentID() && _lastWorldOrigin != activeScene.getWorldOrigin() ? SW_TRUE : SW_FALSE;
            _lastMainCameraID        = pCam->getComponentID();
            _lastWorldOrigin         = activeScene.getWorldOrigin();
            const float32 mainAspect = RenderViewCollector::computeAspect( *pCam, outputWidth, outputHeight );
            packet.setMainView( pCam->getViewProjectionMatrix( mainAspect ), pCam->getCameraPosition() );
            pCam->setDrawnAspect( mainAspect ); // 게임 쪽이 같은 비로 투영하게 적는다(대기 뷰 LOD)
            _bMissingCameraReported = SW_FALSE;
        }
        else if ( _bMissingCameraReported == false )
        {
            // 주 시점이 없는 패킷은 렌더러가 그리지 않는다(기본 카메라로 대신 그리지 않는다). 씬 데이터의 결함이므로 한 번 알린다.
            SW_LOG_ERROR_ID( "RenderPacketBuilder.ActiveSceneNoUsable", "Active scene '%#' has no usable camera - the main view is not drawn", activeScene.getName() );
            _bMissingCameraReported = SW_TRUE;
        }
        // 보기 모드는 뷰마다다 — 씬 뷰(호스트 타깃 뷰든 주 출력이든)는 씬 뷰 툴바의 모드, 게임 화면은 주 출력 모드(-gv_viewMode, 기본 Lit).
        const RenderViewMode sceneViewMode = pFrameRenderer != nullptr ? pFrameRenderer->getSceneViewMode() : RenderViewMode::Lit;
        packet._mainView._viewMode         = bSceneMain ? sceneViewMode : ( pFrameRenderer != nullptr ? pFrameRenderer->getViewMode() : RenderViewMode::Lit );

        mainView._pCamera          = pCam;
        mainView._pSceneViewCamera = pSceneViewCamera;
        mainView._outputWidth      = outputWidth;
        mainView._outputHeight     = outputHeight;
        mainView._autoRenderScale  = autoRenderScale;
        mainView._sceneViewMode    = sceneViewMode;
        return mainView;
    }

    bool RenderPacketViewSetup::updateSteppedLODViews( Scene& activeScene, vector<LODView>& inoutListView ) const
    {
        const GameObjectManager* const pObjects    = activeScene.getObjectManager();
        const bool                     bGameOutput = _lastGameOutputWidth > 0 && _lastGameOutputHeight > 0;
        if ( pObjects == nullptr || bGameOutput == false )
            return false;
        activeScene.resolveActiveGameCamera();
        CameraComponent* const pCamera = activeScene.getActiveGameCamera();
        if ( pCamera == nullptr )
            return false;
        VectorUtil::removeIf( inoutListView, []( const LODView& view )
        { return view._bHostDriven == SW_FALSE; } );
        RenderViewCollector::appendSteppedLODViews( *pObjects, *pCamera, _lastGameOutputWidth, _lastGameOutputHeight, inoutListView );
        return true;
    }

    void RenderPacketViewSetup::restartViewSchedule()
    {
        if ( _renderViewScheduler != nullptr )
            _renderViewScheduler->clear();
    }

    bool RenderPacketViewSetup::updateReflectionCapture( Scene& activeScene, const FrameRenderer* pFrameRenderer, RenderViewRequest& outRequest )
    {
        const bool bCanCapture = _reflectionCapture != nullptr && pFrameRenderer != nullptr;
        if ( bCanCapture == false || activeScene.getObjectManager() == nullptr )
            return false;
        const uint32 mipCount = engine::EngineScopeUtil::getSubsystem<EngineConfig>()._render._reflectionProbeFilterMipCount;
        return _reflectionCapture->update( *activeScene.getObjectManager(), *pFrameRenderer->getViewCaptureMailbox(), mipCount, outRequest );
    }

    void RenderPacketViewSetup::appendSceneComparisonViews( RenderFramePacket& packet, const FrameViewports& views, const MainView& mainView, uint32 maxCameraViewCount )
    {
        const bool bSceneMain = views.isSceneViewMain();
        if ( mainView._pSceneViewCamera == nullptr || views._scene.isValid() == false )
            return;
        // 씬 뷰가 카메라의 컷 표시를 이미 읽어 지웠다 — 같은 눈의 비교 뷰도 같은 프레임에 시간 누적을 버린다.
        const uint8  bSceneCut    = bSceneMain || packet._listView.empty() ? packet._mainView._bCut : packet._listView.back()._settings._bCut;
        const uint32 requestCount = MathUtil::min( views._previewViewCount, kMaxPreviewSceneView );
        for ( uint32 requestIndex = 0; requestIndex < requestCount; ++requestIndex )
        {
            const PreviewSceneView& request = views._arrPreviewView[requestIndex];
            if ( request._sceneKey.isActive() == false )
                continue;
            const size_t viewCount = packet._listView.size();
            if ( viewCount >= maxCameraViewCount )
            {
                SW_LOG_WARNING_ONCE_ID( "RenderPacketViewSetup.SceneComparisonNoSlot", "추가 뷰 자리(카메라 뷰 %#)를 다른 뷰가 다 쓰고 있어 씬 뷰의 두 모드 비교를 그리지 못합니다", maxCameraViewCount );
                return;
            }
            RenderViewCollector::appendViewportView( *mainView._pSceneViewCamera, request._target, request._settings._viewMode, maxCameraViewCount, packet._listView );
            if ( packet._listView.size() == viewCount )
                continue; // 타깃이 아직 없거나 카메라 배율이 맞지 않는다(그 자리가 오류를 남겼다)
            RenderViewRequest& view = packet._listView.back();
            view._viewID            = kSceneComparisonViewID - requestIndex;
            view._settings._bCut    = bSceneCut;
        }
    }

    bool RenderPacketViewSetup::collectExtraViews( RenderFramePacket& packet, const FrameViewports& views, Scene& activeScene, const MainView& mainView,
                                                   RealSeconds renderDeltaTime, const FrameRenderer* pFrameRenderer )
    {
        // 추가 뷰(캡처 카메라 · 화면 사각형) — 갱신 주기 · 보이는가 · 예산으로 이번 프레임에 그릴 것을 고른다. 쉬는 뷰도 실린다.
        _renderViewClock += static_cast<float64>( MathUtil::max( 0.0f, renderDeltaTime.count() ) );
        const uint32 maxExtraViewCount = RenderViewCollector::getMaxExtraViewCount();
        // 찍는 뷰가 있는지 먼저 물어 그 자리를 남긴다. 싣는 것은 아래 카메라 컷 판정 뒤다.
        RenderViewRequest captureRequest;
        const bool        bCaptureView       = updateReflectionCapture( activeScene, pFrameRenderer, captureRequest );
        const uint32      maxCameraViewCount = computeMaxCameraViewCount( maxExtraViewCount, bCaptureView );
        if ( _renderViewScheduler != nullptr && activeScene.getObjectManager() != nullptr )
        {
            // 주 시점 가림 타일 사본 — 렌더러가 몇 프레임 늦게 되읽은 것이다(가림 컬링이 꺼졌으면 nullptr).
            const shared_ptr<const OcclusionTileSnapshot> pOcclusion = pFrameRenderer != nullptr ? pFrameRenderer->getGPUCulling().getOcclusion().getSnapshot() : nullptr;
            const RenderViewCollector::CollectResult      result     = RenderViewCollector::collectExtraViews( *activeScene.getObjectManager(), mainView._pCamera, packet._viewProj, packet._cameraPosition, mainView._outputWidth, mainView._outputHeight,
                                                                                                               mainView._autoRenderScale, _renderViewClock, maxCameraViewCount, RenderViewCollector::getDefaultBudget(), *_renderViewScheduler, pOcclusion.get(),
                                                                                                               packet._listView );
            _lastHiddenViewCount                                     = result._hiddenCount;
            _lastOverflowViewCount                                   = result._overflowCount;
            _lastDrawnViewCount                                      = result._drawnCount;
        }
        // 씬 뷰 — 주 출력이면 게임 화면의 일부(화면 사각형 뷰)를 빼고, 게임 뷰와 함께면 자기 RT 에 그리는 추가 뷰로 싣는다.
        auto isScreenRectView = []( const RenderViewRequest& request )
        { return request._outputType == RenderViewOutputType::ScreenRect; };
        if ( views.isSceneViewMain() )
            VectorUtil::removeIf( packet._listView, isScreenRectView );
        else if ( mainView._pSceneViewCamera != nullptr && mainView._pSceneViewCamera != mainView._pCamera )
            RenderViewCollector::appendViewportView( *mainView._pSceneViewCamera, views._scene, mainView._sceneViewMode, maxCameraViewCount, packet._listView );
        appendSceneComparisonViews( packet, views, mainView, maxCameraViewCount );
        bool bExtraCameraCut = false;
        for ( const RenderViewRequest& request : packet._listView )
        {
            bExtraCameraCut = bExtraCameraCut || ( request._bRender == SW_TRUE && request._settings._bCut == SW_TRUE );
        }
        if ( _bOriginShifted != SW_FALSE )
        {
            for ( RenderViewRequest& request : packet._listView )
            {
                request._settings._bCut = SW_TRUE;
            }
            _bOriginShifted = SW_FALSE;
        }
        // 찍는 뷰는 늘 컷이라(면마다 다른 곳을 본다) 위의 카메라 컷 판정 뒤에 싣는다.
        if ( bCaptureView && packet._listView.size() < maxExtraViewCount )
        {
            packet._listView.push_back( std::move( captureRequest ) );
        }
        else if ( bCaptureView )
        {
            ++_lastOverflowViewCount;
            SW_LOG_WARNING_ONCE_ID( "RenderPacketViewSetup.ReflectionCaptureNoSlot", "추가 뷰 자리(_render._maxExtraViewCount %#)가 하나뿐이고 카메라 뷰가 쓰고 있어 실시간 반사 프로브를 갱신하지 못합니다", maxExtraViewCount );
        }
        // 뷰가 다 정해졌다 — 블렌더블을 머티리얼로 푼다(뷰마다 볼륨을 섞은 값이 다르다).
        resolvePostProcessMaterials( packet );
        return bExtraCameraCut;
    }
} // namespace sw
