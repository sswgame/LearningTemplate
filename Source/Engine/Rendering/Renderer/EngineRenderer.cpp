#include "pch.h"

#include "Engine/Rendering/Renderer/EngineRenderer.h"

#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringBuilder.h"
#include "Core/Subsystem/DelegateSubsystem.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Base/Subsystem/EngineSubsystemHost.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/Subsystem/QuitRequestSubsystem.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Platform/Window/GenericWindow.h"
#include "Engine/Platform/Window/MainWindowSubsystem.h"
#include "Engine/Rendering/Graphics/Diagnostics/RenderDiagnostics.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHI.h"
#include "Engine/Rendering/Graphics/RHI/RHIBackendRegistrySubsystem.h"
#include "Engine/Rendering/Graphics/RHI/RHICapabilities.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIRenderResource.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCacheSubsystem.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/Rendering/Graphics/View/FrameSkipSubsystem.h"
#include "Engine/Rendering/Graphics/View/ScreenshotRequestQueueSubsystem.h"
#include "Engine/Rendering/Renderer/Capture/CaptureReadiness.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderer.h"
#include "Engine/Rendering/Renderer/Frame/FrameRendererSubsystem.h"
#include "Engine/Rendering/Renderer/Frame/OffscreenSceneRenderers.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderFramePacket.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderFrameSettings.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderPacketBuilder.h"
#include "Engine/Rendering/Renderer/RHISubsystem.h"
#include "Engine/Rendering/Renderer/RenderThread.h"
#include "Engine/Rendering/Renderer/RenderThreadSubsystem.h"
#include "Engine/Rendering/Renderer/SceneRHISubsystem.h"
#include "Engine/System/Config/ConfigSubsystem.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/Text/FontSubsystem.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

namespace sw
{
    EngineRenderer::EngineRenderer( SubsystemCollection& startupScope, RHISubsystem& rhiSubsystem, FrameRendererSubsystem& frameRendererSubsystem, RenderThreadSubsystem& renderThreadSubsystem )
        : _startupScope{ startupScope }
        , _rhiSubsystem{ rhiSubsystem }
        , _frameRendererSubsystem{ frameRendererSubsystem }
        , _renderThreadSubsystem{ renderThreadSubsystem }
        , _pRHI{ nullptr }
        , _pRenderThread{ nullptr }
        , _pFrameRenderer{ nullptr }
        , _pPacketBuilder{ nullptr }
        , _pSceneManager{ nullptr }
        , _pUISubsystem{ nullptr }
        , _pFontSubsystem{ nullptr }
        , _deviceLostPolicy{ RHIDeviceLostPolicy::None }
        , _deviceLostPolicyOverride{ RHIDeviceLostPolicy::None }
        , _deviceRecreateCount{}
        , _failedBackendChangeCount{}
        , _bDeviceLostHandled{ SW_FALSE }
        , _bDisplayOutputApplied{ SW_FALSE }
        , _bForcedHDROutput{ SW_FALSE }
        , _displayMonitorGeneration{ 0 }
        , _displayRequest{}
        , _appliedDisplayOutput{}
    {
    }

    EngineRendererSubsystem::EngineRendererSubsystem( SubsystemCollection& startupScope, RHISubsystem& rhiSubsystem, FrameRendererSubsystem& frameRendererSubsystem, RenderThreadSubsystem& renderThreadSubsystem )
        : _renderer{ startupScope, rhiSubsystem, frameRendererSubsystem, renderThreadSubsystem }
    {
    }

    SubsystemHostMask EngineRendererSubsystem::getSubsystemHost() const
    {
        return kSubsystemHost;
    }

    void EngineRenderer::onStartupFinished()
    {
        _pRHI           = _rhiSubsystem.findRHI();
        _pRenderThread  = _renderThreadSubsystem.findRenderThread();
        _pFrameRenderer = &_frameRendererSubsystem.getFrameRenderer();
        _pPacketBuilder = &_frameRendererSubsystem.getPacketBuilder();
        _pSceneManager  = ISubsystemLocator::findSubsystemFrom<SceneSubsystem>( &_startupScope );
        _pUISubsystem   = ISubsystemLocator::findSubsystemFrom<UISubsystem>( &_startupScope );
        _pFontSubsystem = ISubsystemLocator::findSubsystemFrom<FontSubsystem>( &_startupScope );
        // 렌더 스레드가 앞 패킷을 그리며 엔진 설정(`_render`)을 읽는다 — 설정을 제자리에서 덮는 길(품질 옵션 · 파일 다시 읽기)은 받은 패킷을 끝낸 뒤에 덮는다.
        if ( ConfigSubsystem* const pConfigManager = engine::EngineScopeUtil::findSubsystem<ConfigSubsystem>() )
            pConfigManager->setWriteFence( SW_DELEGATE_METHOD( ConfigWriteFenceDelegate, &EngineRenderer::flushSubmittedPackets, this ) );
        // 장치 분실 정책은 짐작하지 않는다 — 값이 없으면 기동을 오류로 끝낸다(폴백 없음).
        _deviceLostPolicy = engine::EngineScopeUtil::getSubsystem<EngineConfig>()._deviceLostPolicy;
        if ( _deviceLostPolicy == RHIDeviceLostPolicy::None )
        {
            SW_LOG_ERROR_ID( "Render.DeviceLostPolicyMissing", "EngineConfig _deviceLostPolicy is not set - add it to Config/Engine/EngineConfig.json (Quit or Recreate)" );
            engine::EngineScopeUtil::getSubsystem<QuitRequestSubsystem>().request( ProcessExitCode::InitializationFailed );
        }
        // 스왑체인은 주 창 크기를 따른다 — RHI 가 섰으면 주 창도 있다(RHI 가 만들어 넘긴 창이거나 호스트가 먼저 넘긴 창).
        const MainWindowSubsystem* const pWindowHost = engine::EngineScopeUtil::findSubsystem<MainWindowSubsystem>();
        GenericWindow* const             pMainWindow = _pRHI != nullptr && pWindowHost != nullptr ? pWindowHost->findWindow() : nullptr;
        if ( pMainWindow != nullptr )
        {
            pMainWindow->registerResizeCallback( SW_DELEGATE_METHOD( WindowResizeDelegate, &EngineRenderer::onMainWindowResize, this ) );
            pMainWindow->registerLifecycleCallback( SW_DELEGATE_METHOD( WindowLifecycleDelegate, &EngineRenderer::onMainWindowLifecycle, this ) );
        }
    }

    void EngineRenderer::onShutdownBegin()
    {
        if ( ConfigSubsystem* const pConfigManager = engine::EngineScopeUtil::findSubsystem<ConfigSubsystem>() )
            pConfigManager->setWriteFence( {} ); // 렌더 스레드보다 먼저 뗀다 — 뗀 뒤의 덮기는 기다릴 렌더 스레드가 없다
        // 창(MainWindow 단계가 파괴)과 RHI 보다 먼저 뗀다. 건 것은 RHI 가 선 때뿐이다(`onStartupFinished`).
        if ( GenericWindow* const pMainWindow = _pRHI != nullptr ? MainWindowSubsystem::findMainWindow() : nullptr )
        {
            pMainWindow->unregisterLifecycleCallback();
            pMainWindow->unregisterResizeCallback();
        }
    }

    RHI* EngineRenderer::findRHI() const
    {
        return _rhiSubsystem.findRHI();
    }

    const IRHIDevice* EngineRenderer::findDevice() const
    {
        return _pRHI != nullptr ? &_pRHI->getDevice() : nullptr;
    }

    RHIInitResult EngineRenderer::getRHIInitResult() const
    {
        return _rhiSubsystem.getInitResult();
    }

    void EngineRenderer::flushSubmittedPackets()
    {
        const ScopedMemoryTag memoryScope{ EngineRendererSubsystem::kSubsystemMemoryTag }; // 설정 덮기 · 자동화도 부른다
        if ( _pRenderThread != nullptr )
            _pRenderThread->pollPackets();
    }

    void EngineRenderer::waitRenderThreadIdle( const RHIWaitIdleReason reason )
    {
        if ( _pRenderThread != nullptr )
            _pRenderThread->waitIdle( reason );
    }

    void EngineRenderer::resetViewTargets()
    {
        if ( _pRenderThread == nullptr )
            return; // 렌더 스레드가 없으면 그린 적이 없다 — 버릴 기록이 없다
        // 받은 패킷(앞 단계의 프레임)을 먼저 끝낸다 — 버린 뒤에 그것이 그려지면 새 뷰 대상에 앞 단계의 기록이 남는다.
        _pRenderThread->pollPackets();
        // 추가 뷰 갱신 주기도 처음부터 — 이 프레임의 패킷이 모든 뷰를 그리라고 싣는다(버린 뷰가 앞 단계에서 흐른 시간에 따라 늦게 다시 그려지지 않게).
        if ( _pPacketBuilder != nullptr )
            _pPacketBuilder->getViewSetup().restartViewSchedule();
        RenderThread* const pRenderThread = _pRenderThread;
        _pRenderThread->enqueueCommand( SW_DELEGATE_LAMBDA( RenderCommandDelegate, [pRenderThread]( IRHIDevice& )
        {
            if ( FrameRenderer* const pFrameRenderer = pRenderThread->getFrameRenderer() )
                pFrameRenderer->resetViewTargets();
            if ( OffscreenSceneRenderers* const pOffscreenRenderers = pRenderThread->getOffscreenRenderers() )
                pOffscreenRenderers->resetViewTargets();
        } ) );
    }

    void EngineRenderer::resetGameInstanceState( const GameInstanceBoundary boundary )
    {
        if ( boundary != GameInstanceBoundary::Ended )
            return;
        _deviceRecreateCount.reset();
        _failedBackendChangeCount.reset();
        if ( _pFrameRenderer == nullptr )
            return;
        flushSubmittedPackets(); // 받은 패킷(앞 인스턴스의 프레임)을 먼저 끝낸다 — 그 프레임이 비운 카운터에 더하지 않게
        _pFrameRenderer->resetGameInstanceCounters();
        // 시나리오 단계의 실행 인자는 재시작 전에 이미 걸렸다(`AutomationSessionSubsystem::startStage`) — 지금 뜬 값이 새 인스턴스의 값이다.
        if ( _pRenderThread == nullptr )
            return;
        RenderDiagnostics::publish(); // 사본이 앞 프레임의 값이라 지금 뜬 변수를 다시 내보낸다(`RenderFrameSettings::capture` 와 같다)
        if ( RenderDiagnostics::get()._psoVariantDelayFrames == 0 )
            return;
        RenderThread* const pRenderThread = _pRenderThread;
        _pRenderThread->enqueueCommand( SW_DELEGATE_LAMBDA( RenderCommandDelegate, [pRenderThread]( IRHIDevice& )
        {
            if ( FrameRenderer* const pFrameRenderer = pRenderThread->getFrameRenderer() )
                pFrameRenderer->releaseMaterialPSOVariants();
        } ) );
    }

    const utf8* EngineRenderer::findGameInstanceStateName() const
    {
        if ( _deviceRecreateCount.get() != 0 || _failedBackendChangeCount.get() != 0 )
            return "device recreate or backend change counters";
        if ( _pFrameRenderer != nullptr && _pFrameRenderer->getWatchValues()._psoBaseFallbackBatchesTotal.get() != 0 )
            return "PSO base fallback batch counter";
        return nullptr;
    }

    void EngineRenderer::setScenarioCaptureEnabled( const bool bEnabled )
    {
        if ( _pRenderThread != nullptr )
            _pRenderThread->setScenarioCaptureEnabled( bEnabled );
    }

    void EngineRenderer::setPresentInterval( const uint32 interval )
    {
        if ( _pRenderThread != nullptr )
            _pRenderThread->setPresentInterval( interval );
    }

    uint32 EngineRenderer::countPendingCaptureJobs( const GameObjectManager* pManager ) const
    {
        return CaptureReadiness::countPendingJobs( pManager );
    }

    void EngineRenderer::overrideDeviceLostPolicy( const RHIDeviceLostPolicy policy )
    {
        SW_ASSERT( policy != RHIDeviceLostPolicy::None );
        SW_LOG_INFO_ID( "Render.DeviceLostPolicyOverride", "Device-lost policy overridden to %# (EngineConfig _deviceLostPolicy is ignored)", static_cast<int32>( policy ) );
        _deviceLostPolicyOverride = policy;
    }

    optional<RHIDeviceLostPolicy> EngineRenderer::decideDeviceLostResponse( const IRHIDevice& device, const RHIBackend backend, const RHIDeviceLostPolicy policy )
    {
        if ( device.isDeviceLost() == false )
            return {};
        // 다시 만드는 길(모듈 내리기 → 장치 → 모듈 세우기)은 호스트의 게임 호스트 루프 하나다(`GameHostLoop::applyPendingDeviceChange`, 개발 · 배포 공통).
        if ( policy == RHIDeviceLostPolicy::Recreate && RHI::canRecreateAfterDeviceLost( backend ) )
            return RHIDeviceLostPolicy::Recreate;
        return RHIDeviceLostPolicy::Quit; // `None` 이면 기동이 이미 InitializationFailed 로 끝내기를 요청했다(`onStartupFinished`) — 처음 요청의 코드가 이긴다
    }

    bool EngineRenderer::rebindSceneAfterDeviceRecreate( string* pOutTiming )
    {
        if ( _pRHI == nullptr || _pRHI->hasDevice() == false )
            return false;

        // 새 디바이스가 섰다. 레지스트리 전체에 "다시 올려라" 를 알린다. 어떤 캐시를 빠뜨렸는지
        // 기억할 필요가 없는 것이 이 구조의 요점이다(언리얼 FRenderResource::InitRHI 와 같은 자리).
        const Stopwatch rebindWatch;
        // 머티리얼을 다시 올리면 텍스처를 요청한다 — 캐시가 새 디바이스를 먼저 알아야 한다(SceneRHI 단계는 아래 `restartStopped` 에서야 다시 선다).
        SceneRHISubsystem::linkAssetCaches( &_pRHI->getDevice() );
        const uint32 failedResourceCount = RHIRenderResource::initAllForDevice( &_pRHI->getDevice() );
        const uint64 initMicroseconds    = rebindWatch.getElapsed().toMicroseconds();
        // 새 장치가 거절한 리소스가 있으면 그 자리가 빈 그림으로 돈다. 단계는 그대로 다시 세워 종료가 같은 길을 밟게 하고, 결과는 실패로 돌려 게임 호스트 루프가 끝내게 한다.
        if ( failedResourceCount != 0 )
            SW_LOG_ERROR_ID( "Engine.BackendChangeResourcesFailed", "Backend change: %# render resources could not be re-created on the new device", failedResourceCount );

        // 내렸던 단계를 기동과 같은 본문으로 다시 세운다: 렌더러(업로드 큐 · 배치 합치기 설정을 새 디바이스로) → 렌더 스레드 → 라이브 셰이더 →
        // 씬의 디바이스. 본문은 이미 있는 객체를 다시 쓰므로 렌더 스레드에 걸린 훅과 그것을 가리키는 포인터가 그대로다.
        const bool bRestarted = _startupScope.restartStopped();
        if ( pOutTiming != nullptr )
        {
            StringBuilder<constant::buffer::kMax256> outTimingBuilder;
            outTimingBuilder.appendFormat( "re-init resources %#ms, restart stages %#ms", initMicroseconds / constant::time::kMicrosecondsPerMillisecond,
                                           ( rebindWatch.getElapsed().toMicroseconds() - initMicroseconds ) / constant::time::kMicrosecondsPerMillisecond );
            *pOutTiming = outTimingBuilder.toString();
        }
        if ( bRestarted == false )
            SW_LOG_ERROR_ID( "Engine.BackendChange", "Backend change: %#", _startupScope.getError().c_str() );

        Scene* pScene = _pSceneManager != nullptr ? _pSceneManager->getActiveScene() : nullptr;
        if ( pScene != nullptr )
            pScene->resolveActiveGameCamera();
        return bRestarted && failedResourceCount == 0;
    }

    void EngineRenderer::onMainWindowLifecycle( const WindowLifecycleEvent event )
    {
        if ( event == WindowLifecycleEvent::SurfaceLost || event == WindowLifecycleEvent::AppSuspended )
            flushSubmittedPackets();
        // 표면은 이 통보가 돌아오면 사라진다(Android) — 스왑체인 · 표면을 지금 놓고, 돌아오면 새 창으로 다시 짓는다. 멈춘 동안은 프레임을 돌지 않는다(`GenericWindow::isRenderPaused`).
        const bool bHasDevice = _pRHI != nullptr && _pRHI->hasDevice();
        if ( bHasDevice && event == WindowLifecycleEvent::SurfaceLost )
        {
            if ( _pRenderThread != nullptr )
                _pRenderThread->waitIdle( RHIWaitIdleReason::WindowSwapChain );
            _pRHI->getDevice().releaseSurface();
        }
        const bool bSurfaceRestored = bHasDevice && event == WindowLifecycleEvent::SurfaceRestored;
        if ( bSurfaceRestored && _pRHI->getDevice().restoreSurface() == false )
            SW_LOG_ERROR_ID( "Render.SurfaceRestoreFailed", "The native surface came back but the RHI could not rebuild its swap chain - the screen stays black" );
    }

    DisplayOutputDesc EngineRenderer::applyDisplayOutput( const DisplayOutputDesc& gameRequest )
    {
        if ( _pRHI == nullptr || _pRHI->hasDevice() == false )
            return gameRequest;
        // HDR 백버퍼에 내는 길(UI RT 합성 · 인코딩 PSO)은 렌더러에 있다. 렌더러가 서지 않은 동안(파이프라인 바꾸기 실패) HDR 로 두면 에디터 UI 의 SDR 형식 PSO 가
        // HDR 백버퍼에 그린다. 그래서 SDR 로 내리고, 렌더러가 다시 서면 요청이 달라져 HDR 로 돌아간다.
        DisplayOutputDesc requested = gameRequest;
        if ( _pFrameRenderer != nullptr && _pFrameRenderer->isReady() == false )
            requested._colorSpace = RHIColorSpace::SRGBNonLinear;
        const GenericWindow* const pMainWindow       = MainWindowSubsystem::findMainWindow();
        const uint32               monitorGeneration = pMainWindow != nullptr ? pMainWindow->getMonitorGeneration() : 0u;
        const bool                 bSameMonitors     = monitorGeneration == _displayMonitorGeneration;
        const bool                 bForcedHDROutput  = RenderDiagnostics::get()._bForcedHDROutput != SW_FALSE; // 스왑체인도 같은 값을 직접 읽는다(`DXGISwapChain::isForcedHDROutput`)
        const bool                 bSameForce        = bForcedHDROutput == ( _bForcedHDROutput != SW_FALSE );
        const bool                 bSameInputs       = _bDisplayOutputApplied != SW_FALSE && bSameMonitors && bSameForce;
        if ( bSameInputs && requested.isSameOutput( _displayRequest ) )
            return _appliedDisplayOutput;
        IRHIDevice& device = _pRHI->getDevice();
        // SDR 요청에 SDR 장치면 스왑체인을 건드리지 않는다(기다릴 것도 능력을 물을 것도 없다).
        const bool bTouchesSwapChain = requested._colorSpace != RHIColorSpace::SRGBNonLinear || device.getBackBufferColorSpace() != RHIColorSpace::SRGBNonLinear || bSameForce == false;
        // 렌더 스레드를 먼저 세운다 — 능력(모니터 · 표면 포맷)은 렌더 스레드의 스왑체인 재생성이 고쳐 쓰므로 그 뒤에 읽는다(창 크기 바뀜과 같은 길).
        if ( bTouchesSwapChain && _pRenderThread != nullptr )
            _pRenderThread->waitIdle( RHIWaitIdleReason::DisplayOutput );
        // 받지 않는 백엔드는 알리고 모니터 능력을 따른다(받는 백엔드의 스왑체인은 정책을 직접 읽어 따로 넘길 값이 없다).
        const bool bForcedHDRRequested = bTouchesSwapChain && bForcedHDROutput;
        if ( bForcedHDRRequested && device.supportsForcedHDROutput() == false )
            SW_LOG_INFO_ID( "RHI.ForcedHDROutputUnsupported", "%# does not take the forced HDR output (DX11 / DX12 only) - the display output follows the monitor", device.getBackendName() );
        if ( bTouchesSwapChain )
            device.refreshDisplayOutputSupport(); // 요청이나 모니터가 바뀐 때만 여기 온다 — SDR 인 동안 옮긴 창의 새 모니터도 이때 묻는다
        const uint8       supportedMask = bTouchesSwapChain ? device.getCapabilities()._displayOutputSupport : RHICapabilities::makeColorSpaceBit( RHIColorSpace::SRGBNonLinear );
        DisplayOutputDesc resolved      = DisplayOutputDesc::resolve( requested, supportedMask );
        // 같은 색 공간이면 장치가 HDR10 마스터링 값만 다시 알린다(스왑체인을 다시 만들지 않는다). 실패면 장치가 실제로 내는 색 공간을 따른다 — 렌더러 · 감시 값이 거짓 HDR 을 보지 않게.
        if ( bTouchesSwapChain && device.setBackBufferColorSpace( resolved._colorSpace, resolved.makeDisplayMetadata() ) == false )
            resolved._colorSpace = device.getBackBufferColorSpace();
        _displayRequest           = requested;
        _appliedDisplayOutput     = resolved;
        _displayMonitorGeneration = monitorGeneration;
        _bDisplayOutputApplied    = SW_TRUE;
        _bForcedHDROutput         = bForcedHDROutput ? SW_TRUE : SW_FALSE;
        return resolved;
    }

    void EngineRenderer::onMainWindowResize( const uint32 width, const uint32 height )
    {
        if ( _pRHI == nullptr || _pRHI->hasDevice() == false )
            return;
        // 렌더 스레드가 따로 돌면 그 스레드가 beginFrame/endFrame 으로 스왑체인과 렌더 타깃을 계속 건드리고 있을 수 있다. 창 메시지 스레드가 바로
        // resize() 를 부르면 같은 자원에 대한 스레드 간 레이스가 된다. waitIdle() 로 큐를 비우고 GPU 까지 쉬게 한 뒤 크기를 바꾼다.
        if ( _pRenderThread != nullptr )
            _pRenderThread->waitIdle( RHIWaitIdleReason::Resize );
        _pRHI->getDevice().resize( RHILogicalExtent{ width, height } ); // 창 크기는 사용자가 보는 방향이다
    }

    void EngineRenderer::submitFrame( const RealSeconds renderDeltaTime, const FrameViewports& views, const ViewCameraProviderDelegate& sceneViewCameraProvider, const FrameDrawMode drawMode )
    {
        // 장치를 잃었으면 검은 화면으로 계속 돌지 않는다 — 렌더 스레드가 잃은 프레임을 Present 한 다음 게임 스레드 프레임에서 정책대로 끝낸다.
        const bool bDeviceCreated = _pRHI != nullptr && _pRHI->hasDevice();
        if ( bDeviceCreated && _bDeviceLostHandled == SW_FALSE )
        {
            const RHIDeviceLostPolicy           policy   = _deviceLostPolicyOverride != RHIDeviceLostPolicy::None ? _deviceLostPolicyOverride : _deviceLostPolicy;
            const optional<RHIDeviceLostPolicy> response = decideDeviceLostResponse( _pRHI->getDevice(), _pRHI->getCommittedBackend(), policy );
            if ( response.has_value() )
            {
                _bDeviceLostHandled = SW_TRUE;
                if ( *response == RHIDeviceLostPolicy::Recreate )
                {
                    // 백엔드 교체와 같은 프레임 끝의 길로 다시 만든다 — 성공하면 `applyPendingBackendChange` 가 처리 표시를 내린다.
                    SW_LOG_WARNING_ID( "Render.DeviceLostRecreate", "The %# device was lost - recreating it at the end of the frame (EngineConfig _deviceLostPolicy)",
                                       RHI::getBackendTypeName( _pRHI->getCommittedBackend() ) );
                    _pRHI->scheduleDeviceRecreate();
                }
                else
                {
                    SW_LOG_ERROR_ID( "Render.DeviceLostQuit", "The %# device was lost - quitting with exit code %# (EngineConfig _deviceLostPolicy)", RHI::getBackendTypeName( _pRHI->getCommittedBackend() ),
                                     static_cast<int32>( ProcessExitCode::DeviceLost ) );
                    engine::EngineScopeUtil::getSubsystem<QuitRequestSubsystem>().request( ProcessExitCode::DeviceLost );
                }
            }
        }
        if ( _bDeviceLostHandled != SW_FALSE )
            return; // 잃은 장치에 패킷을 더 내지 않는다 — 루프는 이 프레임 뒤 끝나거나 장치를 다시 만든다

        if ( _pRHI != nullptr && _pRHI->hasDevice() )
        {
            // 개발 기능이 더하고 뺀 bindless 검사 겹을 패킷을 짓기 전에 사슬에 들인다(바뀐 것이 있을 때만 렌더 스레드를 비운다). 칸의 주인인 RHI 가 프레임 경계에서 한다.
            _pRHI->applyBindlessIndexValidatorChanges();
            // 경로로 잡힌 머티리얼(메시의 저장된 참조)의 초기화는 게임 스레드가 한다(프레임당 상한, 패킷 빌더는 `Ready` 가 아닌 배치를 건너뛴다). 머티리얼은 게임 스레드
            // 객체이고 GPU 자원(상수 버퍼)은 렌더 스레드의 프록시가 만든다(언리얼 `UMaterial` / `FMaterialRenderProxy`) — 그래서 렌더 스레드를 기다리지 않는다.
            // 줄이 비어도 부른다 — 초기화를 마친 고정 머티리얼을 PSO 미리 만들기 값으로 옮기는 일도 여기서 한다.
            engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<MaterialCache>().initializePending( &_pRHI->getDevice(), FrameCountLimit::fromCount( MaterialCache::kMaxInitsPerFrame ) );
            // 밉 스트리밍이 바꿔 끼운 옛 텍스처를 게임 스레드에서 해제한다 — 이미 만든 패킷이 옛 SRV 번호를 쓰는 동안은 `releaseHandle` 이 미룬다.
            engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<TextureCache>().releaseRetiredTextures( &_pRHI->getDevice() );
        }

        // 패킷 · 씬 스냅샷은 FrameRenderer 단계가 만든다. 그 단계가 서지 않았으면(헤드리스 작업) 낼 패킷이 없다.
        if ( _pPacketBuilder == nullptr || _pPacketBuilder->isInitialized() == false )
            return;
        if ( _pRHI == nullptr )
            ::sw::internal::LowLevelReportUtil::reportContractViolation( SW_FUNCTION_SIGNATURE ); // 패킷 빌더는 RHI 가 있어야 선다(`FrameRendererSubsystem::initializeSubsystem`)
        // 다시 읽힌 파이프라인 XML(에디터 핫 리로드)은 이번 패킷 앞에 렌더 스레드에 바꾸기를 맡긴다 — 렌더 스레드는 파일을 읽지 않는다.
        _frameRendererSubsystem.refreshReloadedPipeline();

        Scene* pActiveScene = _pSceneManager != nullptr ? _pSceneManager->getActiveScene() : nullptr;

        // 패킷 채우기의 순서는 여기서 보인다: 열기 → 관찰자 → 씬 · 뷰 → 캔버스 → 제출. 씬 · 뷰는 위의 씬 틱 · 디버그 그리기 · UI 갱신 뒤라
        // 이번 프레임의 게임 상태를 싣고, 캔버스는 UI 갱신이 칠한 목록을 싣는다.
        BLOCK( "RenderFramePacket 제출" )
        {
            RenderFramePacket& packet = _pPacketBuilder->beginPacket();
            // 화면 출력은 패킷이 뜬 요청을 능력에 맞춰 적용한 값으로 싣는다 — 렌더러는 장치의 색 공간과 이 값(종이 흰색 · 최대 휘도)만 본다.
            packet._settings._displayOutput = applyDisplayOutput( packet._settings._displayOutput );
            // 그리지 않는 프레임도 패킷은 똑같이 짓는다 — 짓기가 게임 상태를 건드리는 몫(LOD 뷰 · 그려진 화면비 · 컷 소비)과 GPU 장면의 고친 구간이 그리는 실행과 같아야 한다.
            packet._drawMode = drawMode;
            if ( const FrameSkipSubsystem* const pSimulationOnly = engine::EngineScopeUtil::findSubsystem<FrameSkipSubsystem>() )
                packet._simulationOnlySerial = pSimulationOnly->getLastSkippedSerial();
            // 이 프레임을 찍어 달라고 맡긴 것(`ScreenshotRequestQueueSubsystem::requestForNextPacket`)은 다음에 그리는 이 패킷에 싣는다. 그리지 않는 패킷은 싣지 않는다(다음에 그리는 패킷이 받는다).
            ScreenshotRequestQueueSubsystem* const pMailbox = drawMode == FrameDrawMode::Draw ? engine::EngineScopeUtil::findSubsystem<ScreenshotRequestQueueSubsystem>() : nullptr;
            if ( pMailbox != nullptr )
                packet._screenshot = pMailbox->takeForPacket();

            _pPacketBuilder->populateScene( packet, views, sceneViewCameraProvider, pActiveScene, renderDeltaTime, *_pRHI, _pFrameRenderer );
            // 렌더 정착 사진의 프레임은 뷰마다 노출을 이 프레임의 측정값으로 맞춘다. 컷 뒤 적응해 온 길(텍스처가 언제 도착했는지)이 사진에 남지 않는다.
            // 뷰 설정을 채운 뒤에 세운다(`populateScene` 이 주 시점 설정을 통째로 대입한다).
            if ( packet._screenshot.getExposure() == PacketScreenshotExposure::Instant )
            {
                packet._mainView._bInstantExposure = SW_TRUE;
                for ( RenderViewRequest& request : packet._listView )
                {
                    request._settings._bInstantExposure = SW_TRUE;
                }
            }
            // 미리보기 씬(에디터 툴 창)은 씬마다 자기 스냅샷 · 렌더 타깃으로 — 활성 씬과 섞이지 않는다.
            if ( _pSceneManager != nullptr )
                _pPacketBuilder->populateScenePreviews( packet, views, *_pSceneManager );
            _pPacketBuilder->populateCanvas( packet, views.isSceneViewMain(), _pUISubsystem, _pFontSubsystem, _pRHI );
            _pPacketBuilder->resolveMarkerInstanceSlots( packet, _pUISubsystem, pActiveScene );

            if ( _pRenderThread != nullptr )
            {
                // GT 가 여기서 기다린다면 그것은 렌더 스레드가 밀린 것이다. 링이 차면 submit 이 막는다.
                SW_PROFILE_SCOPE( "GT.Packet.submit" );
                _pRenderThread->submit( packet );
            }
        }
    }

    bool EngineRenderer::hasPendingBackendChange() const
    {
        return _pRHI != nullptr && _pRHI->hasPendingBackendChange();
    }

    BackendChangeResult EngineRenderer::applyPendingBackendChange()
    {
        if ( _pRHI == nullptr )
            return BackendChangeResult::Failed;

        const bool       bRecreateLost = _pRHI->isDeviceRecreatePending(); // 잃은 장치를 같은 백엔드로 다시 만든다(`RHIDeviceLostPolicy::Recreate`)
        const RHIBackend requested     = _pRHI->consumePendingBackendChange();
        const RHIBackend previous      = _pRHI->getCommittedBackend();
        if ( requested == previous && bRecreateLost == false )
            return BackendChangeResult::Applied;

        SW_LOG_INFO_ID( "Engine.SoftRecreatingRHI", "Soft-recreating RHI: %# → %#",
                        RHI::getBackendTypeName( previous ),
                        RHI::getBackendTypeName( requested ) );
        // 교체의 단계마다 든 시간을 남긴다 - 무엇이 교체를 무겁게 하는지(내리기 · 디바이스 · 자원 다시 올리기 · 단계 다시 세우기) 실행마다 보인다.
        const Stopwatch swapWatch;

        BLOCK( "디바이스에 매인 단계 내리기" )
        {
            // RHI 에 (간접으로라도) 의존하는 단계(씬의 디바이스 · 라이브 셰이더 · 렌더 스레드 · 렌더러)를 기동 표의 역순으로, 기동과 같은
            // 본문으로 내린다. 씬 스냅샷 빌더가 든 머티리얼 · 인스턴스도 FrameRenderer 단계의 종료가 옛 디바이스가 살아 있을 때 놓는다.
            _startupScope.shutdownDependents( _rhiSubsystem );

            // 옛 디바이스의 GPU 자원은 recreateDevice 안의 shutdown 이 레지스트리에 통보하며 거둔다.
            _pRHI->getDevice().waitIdle( RHIWaitIdleReason::BackendSwap );
            engine::EngineScopeUtil::getSubsystem<ShaderCacheSubsystem>().clearCache();
        }

        const uint64 shutdownMicroseconds = swapWatch.getElapsed().toMicroseconds();
        if ( _pRHI->recreateDevice( requested ) == false )
        {
            SW_LOG_ERROR_ID( "Engine.RecreateDeviceFailedRestoringPrevious", "recreateDevice failed; restoring previous backend %#",
                             RHI::getBackendTypeName( previous ) );
            gv_rhiBackend = previous;
            _failedBackendChangeCount.add();
            // 장치 없이 돌지 않는다 — 끝내는 일은 결과를 받은 게임 호스트 루프가 한다(`GameHostLoop::applyPendingDeviceChange`).
            if ( _pRHI->recreateDevice( previous ) == false )
            {
                SW_LOG_ERROR_ID( "Engine.FailedRestorePreviousRHI", "Failed to restore previous RHI backend — device is gone." );
                return BackendChangeResult::Failed;
            }
            _bDeviceLostHandled    = SW_FALSE; // 되돌린 장치는 새 장치다
            _bDisplayOutputApplied = SW_FALSE; // 되돌린 장치도 SDR 스왑체인으로 선다
            return rebindSceneAfterDeviceRecreate() ? BackendChangeResult::Restored : BackendChangeResult::Failed;
        }

        _bDeviceLostHandled               = SW_FALSE; // 새 장치다 — 다시 잃으면 정책을 다시 묻는다
        _bDisplayOutputApplied            = SW_FALSE; // 새 장치는 SDR 스왑체인으로 선다 — 다음 프레임이 화면 출력을 다시 적용한다
        const uint64 recreateMicroseconds = swapWatch.getElapsed().toMicroseconds();
        string       rebindTiming;
        if ( rebindSceneAfterDeviceRecreate( &rebindTiming ) == false )
        {
            _failedBackendChangeCount.add();
            return BackendChangeResult::Failed; // 다시 만든 장치에 장면을 묶지 못했다 — 검은 화면으로 돌지 않는다(게임 호스트 루프가 끝낸다)
        }
        if ( bRecreateLost )
        {
            _deviceRecreateCount.add();
            SW_LOG_INFO_ID( "Render.DeviceRecreated", "The lost device was recreated on %# (recreate %#)", RHI::getBackendTypeName( _pRHI->getCommittedBackend() ), _deviceRecreateCount.get() );
        }
        SW_LOG_INFO_ID( "Engine.BackendSwapTookMs", "Backend swap took %#ms (shut down %#ms, device %#ms, %#)", swapWatch.getElapsed().toMicroseconds() / constant::time::kMicrosecondsPerMillisecond,
                        shutdownMicroseconds / constant::time::kMicrosecondsPerMillisecond,
                        ( recreateMicroseconds - shutdownMicroseconds ) / constant::time::kMicrosecondsPerMillisecond, rebindTiming.c_str() );
        // 교체 뒤 디바이스에 매인 설정이 새 디바이스를 따르는지 한 줄로 남긴다.
        SW_LOG_INFO_ID( "Engine.ActiveBackendNowMerge", "Active backend is now %# (merge batches across materials %#, native bindless sampling %#)", RHI::getBackendTypeName( _pRHI->getCommittedBackend() ),
                        _pPacketBuilder->shouldMergeBatchesAcrossMaterials() ? 1 : 0,
                        _pRHI->getDevice().supportsNativeBindlessSampling() ? 1 : 0 );
        return BackendChangeResult::Applied;
    }

    // 세 단계를 빌려 든다 — 공장이 찾으므로 먼저 만든다. 렌더러를 두지 않는 호스트(전용 서버 · 하네스)는 만들지 않는다(`kSubsystemHost`).
    SW_ENGINE_SUBSYSTEM( EngineRendererSubsystem, Startup, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& /*build*/ )
    {
        EngineRendererSubsystem&    subsystem = scope.emplaceSubsystem<EngineRendererSubsystem>( scope.getScope(), scope.get<RHISubsystem>(), scope.get<FrameRendererSubsystem>(), scope.get<RenderThreadSubsystem>() );
        EngineRenderer&             renderer  = subsystem.getEngineRenderer();
        [[maybe_unused]] const bool bExposed  = scope.exposeMember<IEngineRenderer>( subsystem, renderer );
        SW_ASSERT( bExposed );

        // 렌더러가 든 프로세스 수명 상태 가운데 앞 게임 인스턴스의 몫(감시 값의 누적 카운터 · 개발 지연 장치의 변형 PSO)을 인스턴스 경계에서 비우는 짝이다.
        // 렌더러는 장치를 들어 프로세스 수명이라 경계 함수를 재정의할 수 없다(`kSubsystemLifetimeMatches`). 언리얼은 PIE 를 멈출 때 월드를 정리하며 월드에 매인 렌더 상태를 놓는다.
        static constexpr const utf8* kArrDependency[] = { EngineRendererSubsystem::kSubsystemName };
        EngineRenderer* const        pRenderer        = &renderer;
        (void)scope.getScope().add( make_unique<DelegateGameInstanceSubsystem>(
            "EngineRendererGameInstance", kArrDependency, EngineRendererSubsystem::kSubsystemHost,
            SW_DELEGATE_LAMBDA( DelegateGameInstanceSubsystem::ResetDelegate, [pRenderer]( GameInstanceBoundary boundary )
        { pRenderer->resetGameInstanceState( boundary ); } ),
            SW_DELEGATE_LAMBDA( DelegateGameInstanceSubsystem::FindDelegate, [pRenderer]()
        { return pRenderer->findGameInstanceStateName(); } ) ) );
    } );
} // namespace sw
