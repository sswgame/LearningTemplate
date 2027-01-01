#include "pch.h"

#include "Engine/Rendering/Renderer/EngineRenderer.h"

#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/Stopwatch.h"

#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Base/Subsystem/EngineScopeUtil.h"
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

#include "sw/config/ProcessExitCodes.gen.h"

namespace sw
{
    EngineRenderer::EngineRenderer( SubsystemCollection& startupScope, RHISubsystem& rhiSubsystem, FrameRendererSubsystem& frameRendererSubsystem, RenderThread& renderThread )
        : _startupScope{ startupScope }
        , _rhiSubsystem{ rhiSubsystem }
        , _frameRendererSubsystem{ frameRendererSubsystem }
        , _renderThread{ renderThread }
        , _pSceneManager{ nullptr }
        , _pUISubsystem{ nullptr }
        , _pFontSubsystem{ nullptr }
        , _displayOutput{}
        , _deviceRecovery{}
    {
    }

    EngineRendererSubsystem::EngineRendererSubsystem( SubsystemCollection& startupScope, RHISubsystem& rhiSubsystem, FrameRendererSubsystem& frameRendererSubsystem, RenderThread& renderThread )
        : _renderer{ startupScope, rhiSubsystem, frameRendererSubsystem, renderThread }
    {
    }

    void EngineRenderer::onStartupFinished()
    {
        _pSceneManager  = ISubsystemLocator::findSubsystemFrom<SceneSubsystem>( &_startupScope );
        _pUISubsystem   = ISubsystemLocator::findSubsystemFrom<UISubsystem>( &_startupScope );
        _pFontSubsystem = ISubsystemLocator::findSubsystemFrom<FontSubsystem>( &_startupScope );
        // 렌더 스레드가 앞 패킷을 그리며 엔진 설정(`_render`)을 읽는다 — 설정을 제자리에서 덮는 길(품질 옵션 · 파일 다시 읽기)은 받은 패킷을 끝낸 뒤에 덮는다.
        if ( ConfigSubsystem* const pConfigManager = engine::EngineScopeUtil::findSubsystem<ConfigSubsystem>() )
            pConfigManager->setWriteFence( SW_DELEGATE_METHOD( ConfigWriteFenceDelegate, &EngineRenderer::flushSubmittedPackets, this ) );
        _deviceRecovery.applyConfiguredPolicy( engine::EngineScopeUtil::getSubsystem<EngineConfig>()._deviceLostPolicy );
        // 스왑체인은 주 창 크기를 따른다 — RHI 가 섰으면 주 창도 있다(RHI 가 만들어 넘긴 창이거나 호스트가 먼저 넘긴 창).
        if ( GenericWindow* const pMainWindow = findRHI() != nullptr ? MainWindowSubsystem::findMainWindow() : nullptr )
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
        if ( GenericWindow* const pMainWindow = findRHI() != nullptr ? MainWindowSubsystem::findMainWindow() : nullptr )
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
        return findReadyDevice();
    }

    IRHIDevice* EngineRenderer::findReadyDevice() const
    {
        const RHI* const pRHI = findRHI();
        return pRHI != nullptr && pRHI->hasDevice() ? &pRHI->getDevice() : nullptr;
    }

    RHIInitResult EngineRenderer::getRHIInitResult() const
    {
        return _rhiSubsystem.getInitResult();
    }

    void EngineRenderer::flushSubmittedPackets()
    {
        const ScopedMemoryTag memoryScope{ EngineRendererSubsystem::kSubsystemMemoryTag }; // 설정 덮기 · 자동화도 부른다
        _renderThread.pollPackets();
    }

    void EngineRenderer::waitRenderThreadIdle( const RHIWaitIdleReason reason )
    {
        _renderThread.waitIdle( reason );
    }

    void EngineRenderer::resetViewTargets()
    {
        if ( _renderThread.isAttached() == false )
            return; // 렌더 스레드가 붙지 않았으면 그린 적이 없다 — 버릴 기록이 없다
        // 받은 패킷(앞 단계의 프레임)을 먼저 끝낸다 — 버린 뒤에 그것이 그려지면 새 뷰 대상에 앞 단계의 기록이 남는다.
        _renderThread.pollPackets();
        // 추가 뷰 갱신 주기도 처음부터 — 이 프레임의 패킷이 모든 뷰를 그리라고 싣는다(버린 뷰가 앞 단계에서 흐른 시간에 따라 늦게 다시 그려지지 않게).
        _frameRendererSubsystem.getPacketBuilder().getViewSetup().restartViewSchedule();
        RenderThread* const pRenderThread = &_renderThread;
        _renderThread.enqueueCommand( SW_DELEGATE_LAMBDA( RenderCommandDelegate, [pRenderThread]( IRHIDevice& )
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
        _deviceRecovery.resetCounters();
        flushSubmittedPackets(); // 받은 패킷(앞 인스턴스의 프레임)을 먼저 끝낸다 — 그 프레임이 비운 카운터에 더하지 않게
        _frameRendererSubsystem.getFrameRenderer().resetGameInstanceCounters();
        // 시나리오 단계의 실행 인자는 재시작 전에 이미 걸렸다(`AutomationSessionSubsystem::startStage`) — 지금 뜬 값이 새 인스턴스의 값이다.
        if ( _renderThread.isAttached() == false )
            return;
        RenderDiagnostics::publish(); // 사본이 앞 프레임의 값이라 지금 뜬 변수를 다시 내보낸다(`RenderFrameSettings::capture` 와 같다)
        if ( RenderDiagnostics::get()._psoVariantDelayFrames == 0 )
            return;
        RenderThread* const pRenderThread = &_renderThread;
        _renderThread.enqueueCommand( SW_DELEGATE_LAMBDA( RenderCommandDelegate, [pRenderThread]( IRHIDevice& )
        {
            if ( FrameRenderer* const pFrameRenderer = pRenderThread->getFrameRenderer() )
                pFrameRenderer->releaseMaterialPSOVariants();
        } ) );
    }

    const utf8* EngineRenderer::findGameInstanceStateName() const
    {
        if ( getDeviceRecreateCount().get() != 0 || getFailedBackendChangeCount().get() != 0 )
            return "device recreate or backend change counters";
        if ( _frameRendererSubsystem.getFrameRenderer().getWatchValues()._psoBaseFallbackBatchesTotal.get() != 0 )
            return "PSO base fallback batch counter";
        return nullptr;
    }

    uint32 EngineRenderer::countPendingCaptureJobs( const GameObjectManager* pManager ) const
    {
        return CaptureReadiness::countPendingJobs( pManager );
    }

    void EngineRenderer::overrideDeviceLostPolicy( const RHIDeviceLostPolicy policy )
    {
        _deviceRecovery.overridePolicy( policy );
    }

    void EngineRenderer::releaseDeviceDependents()
    {
        // RHI 에 (간접으로라도) 의존하는 단계(씬의 디바이스 · 라이브 셰이더 · 렌더 스레드 · 렌더러)를 기동 표의 역순으로, 기동과 같은
        // 본문으로 내린다. 씬 스냅샷 빌더가 든 머티리얼 · 인스턴스도 FrameRenderer 단계의 종료가 옛 디바이스가 살아 있을 때 놓는다.
        _startupScope.shutdownDependents( _rhiSubsystem );
        // 장치 통보(해제 · 다시 올리기)는 리소스를 만들고 놓는 워커와 함께 돌 수 없다(`RHIRenderResource` 의 `notifyOne`). 로드 묶음 밖의 태스크(지형 · 복셀 · 물 · 파괴)도 메시를 짓고
        // `MeshCache::initRHIOnWorker` 로 올리므로 묶음만 기다리면 새 장치에 다시 올리기와 같은 메시를 겨룬다 — 모든 태스크를 먼저 끝낸다(장치 교체는 드물고 이미 멈춘 프레임이다).
        // 로드 대기는 그 뒤다: IO 완료가 낳는 로드까지 되풀이해 거둔다. 새 일을 내는 게임 스레드는 교체가 끝날 때까지 여기 있다.
        engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().waitAll( "EngineRenderer::releaseDeviceDependents" );
        engine::EngineScopeUtil::getSubsystem<AssetManager>().getLoadJobGroup().finishPendingAssetJobs();

        // 옛 디바이스의 GPU 자원은 recreateDevice 안의 shutdown 이 레지스트리에 통보하며 거둔다.
        if ( IRHIDevice* const pDevice = findReadyDevice() )
            pDevice->waitIdle( RHIWaitIdleReason::BackendSwap );
        engine::EngineScopeUtil::getSubsystem<ShaderCacheSubsystem>().clearCache();
    }

    bool EngineRenderer::rebindDeviceDependents()
    {
        IRHIDevice* const pDevice = findReadyDevice();
        if ( pDevice == nullptr )
            return false;

        _displayOutput.reset();
        // 새 디바이스가 섰다. 레지스트리 전체에 "다시 올려라" 를 알린다. 어떤 캐시를 빠뜨렸는지
        // 기억할 필요가 없는 것이 이 구조의 요점이다(언리얼 FRenderResource::InitRHI 와 같은 자리).
        const Stopwatch rebindWatch;
        // 머티리얼을 다시 올리면 텍스처를 요청한다 — 캐시가 새 디바이스를 먼저 알아야 한다(SceneRHI 단계는 아래 `restartStopped` 에서야 다시 선다).
        SceneRHISubsystem::linkAssetCaches( pDevice );
        const uint32 failedResourceCount = RHIRenderResource::initAllForDevice( pDevice );
        const uint64 initMicroseconds    = rebindWatch.getElapsed().toMicroseconds();
        // 새 장치가 거절한 리소스가 있으면 그 자리가 빈 그림으로 돈다. 단계는 그대로 다시 세워 종료가 같은 길을 밟게 하고, 결과는 실패로 돌려 게임 호스트 루프가 끝내게 한다.
        if ( failedResourceCount != 0 )
            SW_LOG_ERROR_ID( "Engine.BackendChangeResourcesFailed", "Backend change: %# render resources could not be re-created on the new device", failedResourceCount );

        // 내렸던 단계를 기동과 같은 본문으로 다시 세운다: 렌더러(업로드 큐 · 배치 합치기 설정을 새 디바이스로) → 렌더 스레드 → 라이브 셰이더 →
        // 씬의 디바이스. 본문은 이미 있는 객체를 다시 쓰므로 렌더 스레드에 걸린 훅과 그것을 가리키는 포인터가 그대로다.
        const bool bRestarted = _startupScope.restartStopped();
        SW_LOG_INFO_ID( "Engine.BackendChangeRebindTook", "장치에 매인 것을 다시 묶는 데 %#ms (자원 다시 올리기 %#ms, 단계 다시 세우기 %#ms)", rebindWatch.getElapsed().toMicroseconds() / constant::time::kMicrosecondsPerMillisecond,
                        initMicroseconds / constant::time::kMicrosecondsPerMillisecond,
                        ( rebindWatch.getElapsed().toMicroseconds() - initMicroseconds ) / constant::time::kMicrosecondsPerMillisecond );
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
        IRHIDevice* const pDevice = findReadyDevice();
        if ( pDevice == nullptr )
            return;
        switch ( event )
        {
            case WindowLifecycleEvent::AppSuspended:
            {
                pDevice->savePipelineCache(); // 배경의 프로세스를 OS 가 죽이면 종료 저장이 돌지 않는다
                break;
            }
            case WindowLifecycleEvent::SurfaceLost:
            {
                // 표면은 이 통보가 돌아오면 사라진다(Android) — 스왑체인 · 표면을 지금 놓고, 돌아오면 새 창으로 다시 짓는다. 멈춘 동안은 프레임을 돌지 않는다(`GenericWindow::isRenderPaused`).
                releaseTransientResources(); // 표면이 없는 동안 렌더 타깃도 쓰지 않는다 — 아래 대기가 함께 반납한다
                _renderThread.waitIdle( RHIWaitIdleReason::WindowSwapChain );
                pDevice->releaseSurface();
                break;
            }
            case WindowLifecycleEvent::SurfaceRestored:
            {
                if ( pDevice->restoreSurface() == false )
                    SW_LOG_ERROR_ID( "Render.SurfaceRestoreFailed", "The native surface came back but the RHI could not rebuild its swap chain - the screen stays black" );
                break;
            }
            case WindowLifecycleEvent::MemoryLow:
            case WindowLifecycleEvent::MemoryCritical:
            {
                // 캐시 주인들은 먼저 불린 수명 구독(`App::onAppLifecycle`)이 이미 놓았다.
                pDevice->waitIdle( RHIWaitIdleReason::MemoryPressure );
                break;
            }
            case WindowLifecycleEvent::AppResumed:
            {
                break;
            }
        }
    }

    void EngineRenderer::releaseTransientResources()
    {
        if ( _renderThread.isAttached() == false )
            return; // 렌더 스레드가 붙지 않았으면 그린 적이 없다
        RenderThread* const pRenderThread = &_renderThread;
        (void)_renderThread.executeAndWait( SW_DELEGATE_LAMBDA( RenderCommandDelegate, [pRenderThread]( IRHIDevice& )
        {
            if ( FrameRenderer* const pFrameRenderer = pRenderThread->getFrameRenderer() )
                pFrameRenderer->releaseTransientResources();
            if ( OffscreenSceneRenderers* const pOffscreenRenderers = pRenderThread->getOffscreenRenderers() )
                pOffscreenRenderers->releaseTransientResources();
        } ) ); // 못 돌면(멈추는 중) `executeAndWait` 이 알린다
    }

    EngineRenderer::DisplayOutput::DisplayOutput()
        : _request{}
        , _applied{}
        , _monitorGeneration{ 0 }
        , _bApplied{ SW_FALSE }
        , _bForcedHDROutput{ SW_FALSE }
    {
    }

    DisplayOutputDesc EngineRenderer::DisplayOutput::apply( const DisplayOutputDesc& gameRequest, const bool bRendererReady, IRHIDevice& device, RenderThread& renderThread )
    {
        // HDR 백버퍼에 내는 길(UI RT 합성 · 인코딩 PSO)은 렌더러에 있다. 렌더러가 서지 않은 동안(파이프라인 바꾸기 실패) HDR 로 두면 에디터 UI 의 SDR 형식 PSO 가
        // HDR 백버퍼에 그린다. 그래서 SDR 로 내리고, 렌더러가 다시 서면 요청이 달라져 HDR 로 돌아간다.
        DisplayOutputDesc requested = gameRequest;
        if ( bRendererReady == false )
            requested._colorSpace = RHIColorSpace::SRGBNonLinear;
        const GenericWindow* const pMainWindow       = MainWindowSubsystem::findMainWindow();
        const uint32               monitorGeneration = pMainWindow != nullptr ? pMainWindow->getMonitorGeneration() : 0u;
        const bool                 bSameMonitors     = monitorGeneration == _monitorGeneration;
        const bool                 bForcedHDROutput  = RenderDiagnostics::get()._bForcedHDROutput != SW_FALSE; // 스왑체인도 같은 값을 직접 읽는다(`DXGISwapChain::isForcedHDROutput`)
        const bool                 bSameForce        = bForcedHDROutput == ( _bForcedHDROutput != SW_FALSE );
        const bool                 bSameInputs       = _bApplied != SW_FALSE && bSameMonitors && bSameForce;
        if ( bSameInputs && requested.isSameOutput( _request ) )
            return _applied;
        // SDR 요청에 SDR 장치면 스왑체인을 건드리지 않는다(기다릴 것도 능력을 물을 것도 없다).
        const bool bTouchesSwapChain = requested._colorSpace != RHIColorSpace::SRGBNonLinear || device.getBackBufferColorSpace() != RHIColorSpace::SRGBNonLinear || bSameForce == false;
        // 렌더 스레드를 먼저 세운다 — 능력(모니터 · 표면 포맷)은 렌더 스레드의 스왑체인 재생성이 고쳐 쓰므로 그 뒤에 읽는다(창 크기 바뀜과 같은 길).
        if ( bTouchesSwapChain )
            renderThread.waitIdle( RHIWaitIdleReason::DisplayOutput );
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
        _request           = requested;
        _applied           = resolved;
        _monitorGeneration = monitorGeneration;
        _bApplied          = SW_TRUE;
        _bForcedHDROutput  = bForcedHDROutput ? SW_TRUE : SW_FALSE;
        return resolved;
    }

    EngineRenderer::DeviceRecovery::DeviceRecovery()
        : _policy{ RHIDeviceLostPolicy::None }
        , _bHandled{ SW_FALSE }
    {
    }

    void EngineRenderer::DeviceRecovery::applyConfiguredPolicy( const RHIDeviceLostPolicy policy )
    {
        if ( policy == RHIDeviceLostPolicy::None )
        {
            SW_LOG_ERROR_ID( "Render.DeviceLostPolicyMissing", "EngineConfig _deviceLostPolicy is not set - add it to Config/Engine/EngineConfig.json (Quit or Recreate)" );
            engine::EngineScopeUtil::getSubsystem<QuitRequestSubsystem>().request( ProcessExitCode::InitializationFailed );
        }
        if ( _policy == RHIDeviceLostPolicy::None )
            _policy = policy;
    }

    void EngineRenderer::DeviceRecovery::overridePolicy( const RHIDeviceLostPolicy policy )
    {
        SW_ASSERT( policy != RHIDeviceLostPolicy::None );
        SW_LOG_INFO_ID( "Render.DeviceLostPolicyOverride", "Device-lost policy overridden to %# (EngineConfig _deviceLostPolicy is ignored)", static_cast<int32>( policy ) );
        _policy = policy;
    }

    bool EngineRenderer::DeviceRecovery::respondToDeviceLoss( RHI& rhi )
    {
        if ( _bHandled != SW_FALSE )
            return true;
        if ( rhi.hasDevice() == false )
            return false;
        const optional<RHIDeviceLostPolicy> response = decideResponse( rhi.getDevice(), rhi.getCommittedBackend(), _policy );
        if ( response.has_value() == false )
            return false;
        _bHandled = SW_TRUE;
        if ( *response == RHIDeviceLostPolicy::Recreate )
        {
            // 백엔드 교체와 같은 프레임 끝의 길로 다시 만든다 — 새 장치가 서면 `replaceDevice` 가 처리 표시를 내린다.
            SW_LOG_WARNING_ID( "Render.DeviceLostRecreate", "The %# device was lost - recreating it at the end of the frame (EngineConfig _deviceLostPolicy)",
                               RHI::getBackendTypeName( rhi.getCommittedBackend() ) );
            rhi.scheduleDeviceRecreate();
            return true;
        }
        SW_LOG_ERROR_ID( "Render.DeviceLostQuit", "The %# device was lost - quitting with exit code %# (EngineConfig _deviceLostPolicy)", RHI::getBackendTypeName( rhi.getCommittedBackend() ),
                         static_cast<int32>( ProcessExitCode::DeviceLost ) );
        engine::EngineScopeUtil::getSubsystem<QuitRequestSubsystem>().request( ProcessExitCode::DeviceLost );
        return true;
    }

    optional<RHIDeviceLostPolicy> EngineRenderer::DeviceRecovery::decideResponse( const IRHIDevice& device, const RHIBackend backend, const RHIDeviceLostPolicy policy )
    {
        if ( device.isDeviceLost() == false )
            return {};
        // 다시 만드는 길(모듈 내리기 → 장치 → 모듈 세우기)은 호스트의 게임 호스트 루프 하나다(`GameHostLoop::applyPendingDeviceChange`, 개발 · 배포 공통).
        if ( policy == RHIDeviceLostPolicy::Recreate && RHI::canRecreateAfterDeviceLost( backend ) )
            return RHIDeviceLostPolicy::Recreate;
        return RHIDeviceLostPolicy::Quit; // `None` 이면 기동이 이미 InitializationFailed 로 끝내기를 요청했다(`applyConfiguredPolicy`) — 처음 요청의 코드가 이긴다
    }

    BackendChangeResult EngineRenderer::DeviceRecovery::replaceDevice( const RHIBackend requested, const RHIBackend previous, const bool bRecreateLost, const Steps& steps )
    {
        SW_LOG_INFO_ID( "Engine.SoftRecreatingRHI", "Soft-recreating RHI: %# → %#",
                        RHI::getBackendTypeName( previous ),
                        RHI::getBackendTypeName( requested ) );
        // 교체의 단계마다 든 시간을 남긴다 - 무엇이 교체를 무겁게 하는지(내리기 · 디바이스 · 다시 묶기) 실행마다 보인다.
        const Stopwatch swapWatch;
        steps._releaseDependents();

        const uint64 shutdownMicroseconds = swapWatch.getElapsed().toMicroseconds();
        const bool   bRequestedReady      = steps._recreateDevice( requested );
        if ( bRequestedReady == false )
        {
            SW_LOG_ERROR_ID( "Engine.RecreateDeviceFailedRestoringPrevious", "recreateDevice failed; restoring previous backend %#",
                             RHI::getBackendTypeName( previous ) );
            _failedBackendChangeCount.add();
            // 장치 없이 돌지 않는다 — 끝내는 일은 결과를 받은 게임 호스트 루프가 한다(`GameHostLoop::applyPendingDeviceChange`).
            if ( steps._recreateDevice( previous ) == false )
            {
                SW_LOG_ERROR_ID( "Engine.FailedRestorePreviousRHI", "Failed to restore previous RHI backend — device is gone." );
                return BackendChangeResult::Failed;
            }
        }

        _bHandled                         = SW_FALSE; // 새 장치다(되돌린 장치도) — 다시 잃으면 정책을 다시 묻는다
        const uint64 recreateMicroseconds = swapWatch.getElapsed().toMicroseconds();
        const bool   bRebound             = steps._rebindDependents();
        if ( bRequestedReady == false )
            return bRebound ? BackendChangeResult::Restored : BackendChangeResult::Failed;
        if ( bRebound == false )
        {
            _failedBackendChangeCount.add();
            return BackendChangeResult::Failed; // 다시 만든 장치에 장면을 묶지 못했다 — 검은 화면으로 돌지 않는다(게임 호스트 루프가 끝낸다)
        }
        if ( bRecreateLost )
        {
            _deviceRecreateCount.add();
            SW_LOG_INFO_ID( "Render.DeviceRecreated", "The lost device was recreated on %# (recreate %#)", RHI::getBackendTypeName( requested ), _deviceRecreateCount.get() );
        }
        const uint64 totalMicroseconds = swapWatch.getElapsed().toMicroseconds();
        SW_LOG_INFO_ID( "Engine.BackendSwapTookMs", "Backend swap took %#ms (shut down %#ms, device %#ms, rebind %#ms)", totalMicroseconds / constant::time::kMicrosecondsPerMillisecond,
                        shutdownMicroseconds / constant::time::kMicrosecondsPerMillisecond,
                        ( recreateMicroseconds - shutdownMicroseconds ) / constant::time::kMicrosecondsPerMillisecond,
                        ( totalMicroseconds - recreateMicroseconds ) / constant::time::kMicrosecondsPerMillisecond );
        return BackendChangeResult::Applied;
    }

    void EngineRenderer::DeviceRecovery::resetCounters()
    {
        _deviceRecreateCount.reset();
        _failedBackendChangeCount.reset();
    }

    void EngineRenderer::onMainWindowResize( const uint32 width, const uint32 height )
    {
        IRHIDevice* const pDevice = findReadyDevice();
        if ( pDevice == nullptr )
            return;
        // 렌더 스레드가 따로 돌면 그 스레드가 beginFrame/endFrame 으로 스왑체인과 렌더 타깃을 계속 건드리고 있을 수 있다. 창 메시지 스레드가 바로
        // resize() 를 부르면 같은 자원에 대한 스레드 간 레이스가 된다. waitIdle() 로 큐를 비우고 GPU 까지 쉬게 한 뒤 크기를 바꾼다.
        _renderThread.waitIdle( RHIWaitIdleReason::Resize );
        pDevice->resize( RHILogicalExtent{ width, height } ); // 창 크기는 사용자가 보는 방향이다
    }

    void EngineRenderer::submitFrame( const RealSeconds renderDeltaTime, const FrameViewports& views, const ViewCameraProviderDelegate& sceneViewCameraProvider, const FrameDrawMode drawMode )
    {
        // 장치를 잃었으면 검은 화면으로 계속 돌지 않는다 — 렌더 스레드가 잃은 프레임을 Present 한 다음 게임 스레드 프레임에서 정책대로 끝낸다.
        RHI* const pRHI = findRHI();
        if ( pRHI != nullptr && _deviceRecovery.respondToDeviceLoss( *pRHI ) )
            return; // 잃은 장치에 패킷을 더 내지 않는다 — 루프는 이 프레임 뒤 끝나거나 장치를 다시 만든다

        IRHIDevice* const pDevice = findReadyDevice();
        if ( pDevice != nullptr )
        {
            // 경로로 잡힌 머티리얼(메시의 저장된 참조)의 초기화는 게임 스레드가 한다(프레임당 상한, 패킷 빌더는 `Ready` 가 아닌 배치를 건너뛴다). 머티리얼은 게임 스레드
            // 객체이고 GPU 자원(상수 버퍼)은 렌더 스레드의 프록시가 만든다(언리얼 `UMaterial` / `FMaterialRenderProxy`) — 그래서 렌더 스레드를 기다리지 않는다.
            // 줄이 비어도 부른다 — 초기화를 마친 고정 머티리얼을 PSO 미리 만들기 값으로 옮기는 일도 여기서 한다.
            engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<MaterialCache>().initializePending( pDevice, FrameCountLimit::fromCount( MaterialCache::kMaxInitsPerFrame ) );
            // 밉 스트리밍이 바꿔 끼운 옛 텍스처를 게임 스레드에서 해제한다 — 이미 만든 패킷이 옛 SRV 번호를 쓰는 동안은 `releaseHandle` 이 미룬다.
            engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<TextureCache>().releaseRetiredTextures( pDevice );
        }

        // 패킷 · 씬 스냅샷은 FrameRenderer 단계가 만든다. 그 단계가 서지 않았으면(헤드리스 작업) 낼 패킷이 없다.
        RenderPacketBuilder& packetBuilder = _frameRendererSubsystem.getPacketBuilder();
        if ( packetBuilder.isInitialized() == false )
            return;
        if ( pRHI == nullptr )
            ::sw::internal::LowLevelReportUtil::reportContractViolation( SW_FUNCTION_SIGNATURE ); // 패킷 빌더는 RHI 가 있어야 선다(`FrameRendererSubsystem::initializeSubsystem`)
        // 다시 읽힌 파이프라인 XML(에디터 핫 리로드)은 이번 패킷 앞에 렌더 스레드에 바꾸기를 맡긴다 — 렌더 스레드는 파일을 읽지 않는다.
        _frameRendererSubsystem.refreshReloadedPipeline();

        FrameRenderer& frameRenderer = _frameRendererSubsystem.getFrameRenderer();
        Scene*         pActiveScene  = _pSceneManager != nullptr ? _pSceneManager->getActiveScene() : nullptr;

        // 패킷 채우기의 순서는 여기서 보인다: 열기 → 관찰자 → 씬 · 뷰 → 캔버스 → 제출. 씬 · 뷰는 위의 씬 틱 · 디버그 그리기 · UI 갱신 뒤라
        // 이번 프레임의 게임 상태를 싣고, 캔버스는 UI 갱신이 칠한 목록을 싣는다.
        BLOCK( "RenderFramePacket 제출" )
        {
            RenderFramePacket& packet = packetBuilder.beginPacket();
            // 화면 출력은 패킷이 뜬 요청을 능력에 맞춰 적용한 값으로 싣는다 — 렌더러는 장치의 색 공간과 이 값(종이 흰색 · 최대 휘도)만 본다.
            if ( pDevice != nullptr )
                packet._settings._displayOutput = _displayOutput.apply( packet._settings._displayOutput, frameRenderer.isReady(), *pDevice, _renderThread );
            // 그리지 않는 프레임도 패킷은 똑같이 짓는다 — 짓기가 게임 상태를 건드리는 몫(LOD 뷰 · 그려진 화면비 · 컷 소비)과 GPU 장면의 고친 구간이 그리는 실행과 같아야 한다.
            packet._drawMode = drawMode;
            if ( const FrameSkipSubsystem* const pSimulationOnly = engine::EngineScopeUtil::findSubsystem<FrameSkipSubsystem>() )
                packet._simulationOnlySerial = pSimulationOnly->getLastSkippedSerial();
            // 이 프레임을 찍어 달라고 맡긴 것(`ScreenshotRequestQueueSubsystem::requestForNextPacket`)은 다음에 그리는 이 패킷에 싣는다. 그리지 않는 패킷은 싣지 않는다(다음에 그리는 패킷이 받는다).
            ScreenshotRequestQueueSubsystem* const pMailbox = drawMode == FrameDrawMode::Draw ? engine::EngineScopeUtil::findSubsystem<ScreenshotRequestQueueSubsystem>() : nullptr;
            if ( pMailbox != nullptr )
                packet._screenshot = pMailbox->takeForPacket();

            packetBuilder.populateScene( packet, views, sceneViewCameraProvider, pActiveScene, renderDeltaTime, *pRHI, &frameRenderer );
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
                packetBuilder.populateScenePreviews( packet, views, *_pSceneManager, renderDeltaTime );
            packetBuilder.populateCanvas( packet, views.isSceneViewMain(), _pUISubsystem, _pFontSubsystem, pRHI );
            packetBuilder.resolveMarkerInstanceSlots( packet, _pUISubsystem, pActiveScene );

            if ( _renderThread.isAttached() )
            {
                // GT 가 여기서 기다린다면 그것은 렌더 스레드가 밀린 것이다. 링이 차면 submit 이 막는다.
                SW_PROFILE_SCOPE( "GT.Packet.submit" );
                _renderThread.submit( packet );
            }
        }
    }

    void EngineRenderer::onGameStepEnded( Scene& activeScene )
    {
        RenderPacketBuilder& packetBuilder = _frameRendererSubsystem.getPacketBuilder();
        if ( packetBuilder.isInitialized() )
            packetBuilder.advanceLODViews( activeScene );
    }

    bool EngineRenderer::hasPendingBackendChange() const
    {
        const RHI* const pRHI = findRHI();
        return pRHI != nullptr && pRHI->hasPendingBackendChange();
    }

    BackendChangeResult EngineRenderer::applyPendingBackendChange()
    {
        RHI* const pRHI = findRHI();
        if ( pRHI == nullptr )
            return BackendChangeResult::Failed;

        const bool       bRecreateLost = pRHI->isDeviceRecreatePending(); // 잃은 장치를 같은 백엔드로 다시 만든다(`RHIDeviceLostPolicy::Recreate`)
        const RHIBackend requested     = pRHI->consumePendingBackendChange();
        const RHIBackend previous      = pRHI->getCommittedBackend();
        if ( requested == previous && bRecreateLost == false )
            return BackendChangeResult::Applied;

        DeviceRecovery::Steps steps;
        steps._releaseDependents         = SW_DELEGATE_METHOD( Delegate<void()>, &EngineRenderer::releaseDeviceDependents, this );
        steps._recreateDevice            = SW_DELEGATE_METHOD( Delegate<bool( RHIBackend )>, &RHI::recreateDevice, pRHI );
        steps._rebindDependents          = SW_DELEGATE_METHOD( Delegate<bool()>, &EngineRenderer::rebindDeviceDependents, this );
        const BackendChangeResult result = _deviceRecovery.replaceDevice( requested, previous, bRecreateLost, steps );
        // 교체 뒤 디바이스에 매인 설정이 새 디바이스를 따르는지 한 줄로 남긴다.
        if ( result == BackendChangeResult::Applied )
        {
            SW_LOG_INFO_ID( "Engine.ActiveBackendNowMerge", "Active backend is now %# (merge batches across materials %#, native bindless sampling %#)", RHI::getBackendTypeName( pRHI->getCommittedBackend() ),
                            _frameRendererSubsystem.getPacketBuilder().shouldMergeBatchesAcrossMaterials() ? 1 : 0,
                            pRHI->getDevice().supportsNativeBindlessSampling() ? 1 : 0 );
        }
        return result;
    }

    // 세 단계를 빌려 든다 — 공장이 찾으므로 먼저 만든다. 렌더러를 두지 않는 호스트(전용 서버 · 하네스)는 만들지 않는다(`kSubsystemHost`).
    SW_ENGINE_SUBSYSTEM( EngineRendererSubsystem, Startup, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& /*build*/ )
    {
        EngineRendererSubsystem&    subsystem = scope.emplaceSubsystem<EngineRendererSubsystem>( scope.getScope(), scope.get<RHISubsystem>(), scope.get<FrameRendererSubsystem>(), scope.get<RenderThreadSubsystem>().getRenderThread() );
        [[maybe_unused]] const bool bExposed  = scope.exposeMember<IEngineRenderer>( subsystem, subsystem.getEngineRenderer() );
        SW_ASSERT( bExposed );
    } );
} // namespace sw
