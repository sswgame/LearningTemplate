#include "pch.h"

#include "Engine/Rendering/Renderer/RenderThread.h"

#include "Core/Concurrency/ThreadRole.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/thread.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/LogOnce.h"
#include "Core/Memory/Memory.h"
#include "Core/Process/Process.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Diagnostics/Profiling/ProfilerBackend.h"
#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandContext.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHIUploadPhase.h"
#include "Engine/Rendering/Renderer/Capture/IFrameCapture.h"
#include "Engine/Rendering/Renderer/Diagnostics/IRenderFrameValidator.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderer.h"
#include "Engine/Rendering/Renderer/Frame/OffscreenSceneRenderers.h"
#include "Engine/Rendering/Renderer/Frame/PostProcess/FrameFog.h"
#include "Engine/Rendering/Renderer/Frame/View/RenderConvergenceSample.h"
#include "Engine/System/Config/EngineConfig.h"

namespace sw
{
    namespace
    {
        struct RenderThreadInternal
        {
            /** @brief `gv_useRenderThread` 의 기본값입니다. 엔진 설정 `_render._bRenderThread` 를 따르라는 뜻이다. */
            static constexpr int32 kWorkerFromEngineConfig = -1;

            /** @brief 전용 워커를 띄울지입니다. @p requested(`gv_useRenderThread`)가 음수면 @p bConfigured(엔진 설정), 0 이면 끔, 양수면 켬입니다. */
            static bool shouldUseDedicatedThread( int32 requested, bool bConfigured ) { return requested < 0 ? bConfigured : requested != 0; }

            /** @brief 컨텍스트가 스레드에 묶이는 디바이스(DX11, GL)면 이 스레드에서 컨텍스트를 뗍니다. 묶이지 않는 디바이스는 할 일이 없습니다. */
            static void unbindGraphicsContext( IRHIDevice* pDevice )
            {
                if ( pDevice != nullptr )
                    pDevice->unbindGraphicsContext();
            }
        };
    } // namespace

    // 전용 렌더 스레드를 쓸지의 명령줄 · 콘솔 덮어쓰기다. 읽는 곳은 이 파일뿐이다(`attach` 와 `submit`).
    // 음수면 엔진 설정 `_render._bRenderThread` 를 따른다(플랫폼 층이 정하고 웹 층이 끈다). 언리얼 `r.RHIThread.Enable` 이 플랫폼 ini 위에 명령줄로 덮이는 자리다.
    SW_GLOBAL_VARIABLE( int32, gv_useRenderThread, RenderThreadInternal::kWorkerFromEngineConfig,
                        "전용 RenderThread 사용 (-1 = 엔진 설정 _render._bRenderThread, 0 = 게임 스레드 인라인 submit, 1 = 전용 스레드)" );

    RenderThread::RenderThread()
        : _bindings{}
        , _pendingDeltas{}
        , _thread{}
        , _bRunning{ SW_FALSE }
        , _bContextBound{ false }
        , _bLastImmediateSubmit{ SW_FALSE }
        , _bConfiguredWorker{ SW_FALSE }
        , _budgetFrameCounter{ 0 }
        , _presentInterval{ 1u }
        , _presentFrameCounter{ 0 }
        , _sceneReadiness{}
        , _screenshotWriter{}
        , _packetRing{}
        , _queuedCommand{}
    {
    }

    RenderThread::~RenderThread()
    {
        stop();
    }

    bool RenderThread::linkInline( const Bindings& bindings )
    {
        if ( bindings._pDevice == nullptr )
            return false;

        if ( _bRunning.load( std::memory_order_relaxed ) )
        {
            SW_LOG_WARNING_ID( "RenderThread.BindIgnoredWhileWorker", "linkInline() ignored while worker is running." );
            return false;
        }

        _bindings      = bindings;
        _bContextBound = false;
        SW_LOG_INFO_ID( "RenderThread.BoundInlineSubmitNo", "Bound for inline submit (no dedicated worker). Backend=%#", bindings._pDevice->getBackendName() );
        return true;
    }

    bool RenderThread::attach( const Bindings& bindings )
    {
        // 기동 값이다. 품질 단계를 바꿔 엔진 설정을 다시 읽어도 스레드 모드는 그대로다(언리얼 `r.RHIThread.Enable` 도 기동 때 정한다).
        _bConfiguredWorker = engine::EngineScopeUtil::getSubsystem<EngineConfig>()._render._bRenderThread ? SW_TRUE : SW_FALSE;
        const bool bWorker = RenderThreadInternal::shouldUseDedicatedThread( gv_useRenderThread, _bConfiguredWorker != SW_FALSE );
        return bWorker ? start( bindings ) : linkInline( bindings );
    }

    bool RenderThread::start( const Bindings& bindings )
    {
        if ( _bRunning.load( std::memory_order_relaxed ) )
            return true;

        IRHIDevice* const pDevice = bindings._pDevice;
        // 만든 스레드에서만 쓰는 장치(WebGPU)는 명령줄로 켜도 받지 않는다. 플랫폼 이름 대신 능력 표로 가른다(docs/agents/Platform.md).
        if ( pDevice != nullptr && pDevice->getCapabilities()._bDedicatedRenderThread == SW_FALSE )
        {
            SW_LOG_ERROR_ID( "RenderThread.DeviceRejectsDedicatedThread",
                             "Backend %# can only be used on the thread that created it - the dedicated render thread is not started (use -gv_useRenderThread=0 or _render._bRenderThread=false)",
                             pDevice->getBackendName() );
            return false;
        }

        if ( linkInline( bindings ) == false )
            return false;

        RenderThreadInternal::unbindGraphicsContext( pDevice );

        _packetRing.open();
        _bRunning = SW_TRUE;
        _thread   = sw::thread( EngineThreadAccess::getKey(), "RenderThread", &RenderThread::threadMain, this );
        // 다른 스레드가 장치 대기를 부르면 이 스레드가 받은 작업을 먼저 끝내게 한다(`IRHIDevice::waitIdle`).
        if ( pDevice != nullptr )
            pDevice->setRenderThreadFlush( &RenderThread::pollPacketsThunk, this, _thread.get_id() );
        SW_LOG_TRACE_ID( "RenderThread.DedicatedWorkerStarted", "Dedicated worker started" );
        return true;
    }

    void RenderThread::stop()
    {
        if ( _bRunning.exchange( false, std::memory_order_acq_rel ) == false )
        {
            releaseBoundObjects(); // 인라인 제출은 호출한 스레드가 읽기를 이었다
            return;
        }
        _packetRing.close();
        if ( _thread.joinable() && ThreadUtil::getCurrentThreadID() != _thread.get_id() )
            _thread.join();
        if ( _bindings._pDevice != nullptr )
            _bindings._pDevice->setRenderThreadFlush( nullptr, nullptr, thread::id{} ); // 스레드가 끝났다 — 장치 대기가 기다릴 렌더 스레드가 없다
        releaseBoundObjects();
        SW_LOG_TRACE_ID( "RenderThread.Stopped", "Stopped" );
    }

    void RenderThread::releaseBoundObjects()
    {
        discardPendingRenderTargetRead(); // 디바이스를 놓기 전에 — 티켓이 팩토리보다 오래 살지 않게 한다
        // 남은 명령은 그것을 넣은 쪽(`this` 를 잡은 서브시스템 · 렌더러)을 가리키고, 그쪽은 이 뒤에 내려간다. 다음 시작으로 넘기지 않는다.
        // 다시 서는 서브시스템은 초기화에서 지금 값(고른 파이프라인 · 셰이더 캐시)을 처음부터 읽는다.
        _queuedCommand.clear();
        _bindings      = {};
        _bContextBound = false;
    }

    void RenderThread::submit( RenderFramePacket& packet )
    {
        if ( _bindings._pDevice == nullptr )
        {
            SW_LOG_WARNING_ONCE_ID( "RenderThread.SubmitNoBoundDevice", "submit() with no bound device — packet dropped." );
            return;
        }

        // 런타임에 gv_useRenderThread 가 바뀌면 스레드 모드를 그 자리에서 바꾼다.
        const bool bShouldRunWorker = RenderThreadInternal::shouldUseDedicatedThread( gv_useRenderThread, _bConfiguredWorker != SW_FALSE );
        if ( _bRunning.load( std::memory_order_acquire ) != bShouldRunWorker )
        {
            const Bindings savedBindings = _bindings; // 멈춤이 붙은 객체를 놓으므로 사본으로 다시 붙인다
            if ( bShouldRunWorker )
            {
                releaseContextAfterJob(); // 인라인 제출이 이 스레드에 잡은 컨텍스트를 워커에 넘긴다
                if ( start( savedBindings ) == false )
                {
                    // 거절한 요청을 되돌린다 — 남겨 두면 프레임마다 다시 켜려다 같은 오류를 낸다. 이번 프레임은 아래 인라인 제출로 간다.
                    GlobalVariableInfo* const pVariable = engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>().findVariableOf( gv_useRenderThread );
                    if ( pVariable != nullptr )
                        (void)pVariable->setValueWithoutNotify<int32>( 0 );
                }
            }
            else
            {
                waitIdle( RHIWaitIdleReason::Tool ); // `gv_useRenderThread` 토글은 개발 토글이다(프레임 경로가 아니다)
                // 같은 렌더러로 인라인 제출을 잇는다. 멈춤이 버리는 명령을 넘겨 다음 프레임이 그대로 돌린다.
                vector<RenderCommandDelegate> listCarriedCommand;
                (void)_queuedCommand.takeAll( listCarriedCommand );
                stop();
                if ( linkInline( savedBindings ) == false )
                    SW_LOG_ERROR_ID( "RenderThread.RenderThreadCouldNot", "Render thread could not go back to inline submit - no device is bound" );
                for ( RenderCommandDelegate& command : listCarriedCommand )
                {
                    _queuedCommand.push( std::move( command ) );
                }
            }
        }

        if ( _bRunning.load( std::memory_order_acquire ) == false )
        {
            executeInline( packet );
            return;
        }

        if ( _packetRing.waitForFreeSlot() == false )
            return; // 멈추는 중이다
        // 끝날 때까지 다른 스레드가 해제하는 자원 핸들은 미뤄진다(`IRHIDevice::releaseHandle`. 이 프레임을 병렬로 기록하는 동안 테이블을 바꾸지 않게 한다).
        // 넘긴 수는 패킷이 렌더 스레드에 보이기(head) 전에 올린다 — 끝낸 수가 넘긴 수를 앞지르지 않게. 장치 호출이라 잠금 밖에서 한다(잠금은 잎 잠금, 결정 5-3).
        // 생산자는 이 스레드 하나라 놓은 사이에 슬롯이 다시 차지 않고(소비자는 tail 만 민다), 멈춤(`stop`)도 이 스레드가 부른다.
        _bindings._pDevice->notifyRenderFrameQueued();
        _packetRing.push( packet );
    }

    void RenderThread::pollPacketsThunk( void* pContext )
    {
        static_cast<RenderThread*>( pContext )->pollPackets();
    }

    void RenderThread::pollPackets()
    {
        if ( _bRunning.load( std::memory_order_acquire ) == false || ThreadUtil::getCurrentThreadID() == _thread.get_id() )
            return;
        _packetRing.waitUntilEmpty();
    }

    template <typename TSlot, typename TDelegate>
    void RenderThread::replaceDelegate( TSlot* pSlot, TDelegate callback )
    {
        pollPackets(); // 받은 패킷이 이 훅을 다 부른 뒤에 바꾼다(헤더의 훅 세터 설명)
        const ScopedThreadRoleBorrow borrow{ _packetThread };
        *pSlot = std::move( callback );
    }

    void RenderThread::setPrepareDelegate( PrepareDelegate callback )
    {
        replaceDelegate( &_prepareDelegate, std::move( callback ) );
    }

    void RenderThread::setPresentDelegate( PresentDelegate callback )
    {
        replaceDelegate( &_presentDelegate, std::move( callback ) );
    }

    void RenderThread::setPostPresentDelegate( PresentDelegate callback )
    {
        replaceDelegate( &_postPresentDelegate, std::move( callback ) );
    }

    void RenderThread::setBeginFrameDelegate( BeginFrameDelegate callback )
    {
        replaceDelegate( &_beginFrameDelegate, std::move( callback ) );
    }

    void RenderThread::waitIdle( RHIWaitIdleReason reason )
    {
        if ( _bRunning.load( std::memory_order_acquire ) == false )
            return;
        pollPackets(); // 렌더 스레드 자신이 부르면 곧바로 돌아온다
        if ( _bindings._pDevice != nullptr )
            _bindings._pDevice->waitIdle( reason );
    }

    void RenderThread::executeInline( RenderFramePacket& packet )
    {
        // 게임 스레드(워커 없음) 경로다. 이 프레임 동안 이 스레드가 그래픽스 컨텍스트를 가진다.
        // 못 잡으면 기록 단계가 다시 확인해 그 프레임을 기록하지 않는다(실패 로그는 디바이스가 남긴다).
        const ScopedMemoryTag memoryScope{ kMemoryTag }; // 워커의 `threadMain` 과 같은 용도 — 렌더 쪽 풀이 스레드 모드 · 낸 쪽에 따라 다른 줄에 잡히지 않는다
        (void)ensureContextOnCurrentThread();
        executePacket( packet );
    }

    void RenderThread::threadMain()
    {
        const ScopedMemoryTag memoryScope{ kMemoryTag };
        _bContextBound = false;
        _packetThread.attachToCurrentThread(); // 이 스레드가 패킷을 실행한다 — 다른 스레드가 패킷 실행 역할로 들어오면 Debug 가 단언한다

        for ( ;; )
        {
            const PacketRing::Job job = _packetRing.waitForJob();
            if ( job._pCommand != nullptr )
            {
                _packetRing.completeCommand( runCommand( *job._pCommand ) );
                continue;
            }
            if ( job._pPacket == nullptr )
                break; // 멈췄고 남은 패킷도 없다

            // 링 슬롯에서 그대로 처리한다. 옮겨 오면 링 슬롯의 저장소가 비어 GT 가 다음에 다시 할당한다. 생산자는
            // 이 패킷이 끝날 때까지(`completePacket`) 이 슬롯을 덮어쓰지 않는다.
            // 패킷을 실행하는 동안 이 스레드는 디스크를 만지지 않는다 — 파일은 로드 워커 · IO 스레드가 읽고 쓰고, 셰이더는 워커가 컴파일한다(`compilePipelineStages`).
            // 자동화(결정적 실행)만 여기서 셰이더를 읽고 컴파일하며 기다린다 — PSO 가 서는 프레임이 컴파일 시간에 달리면 같은 시나리오의 그림이 실행마다 갈린다(`MaterialPSOBuilder`).
            executePacket( *job._pPacket );
            // 기록과 제출이 끝났다(병렬 기록 밖). 이 프레임까지 기다리던 핸들을 해제한다 — 뒤 패킷이 읽을 수 있는 것은 남는다.
            if ( _bindings._pDevice != nullptr )
                _bindings._pDevice->notifyRenderFrameRetired();
            _packetRing.completePacket();
        }
        // 이 스레드가 태스크를 기다리며 받은 도우미 슬롯을 반환한다. 렌더 스레드는 백엔드 교체와 토글마다 새로 만들어진다.
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() )
            engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().releaseCurrentThreadHelperSlot();
        _packetRing.completeCommand( false ); // 멈추는 중에 맡긴 명령은 실행하지 않는다 — 기다리는 쪽을 깨운다(실패로 돌아간다)

        if ( _bindings._pDevice != nullptr )
        {
            RenderThreadInternal::unbindGraphicsContext( _bindings._pDevice );
            _bContextBound = false;
        }
        _packetThread.detach(); // 다음은 인라인 실행(부른 스레드) 또는 새 워커다
    }

    void RenderThread::executePacket( RenderFramePacket& packet )
    {
        _packetThread.assertHeld();
        // 차분은 첫 줄에서 통째로 옮긴다 — 이 패킷을 그리지 않고 끝내는 길(시점 없음 · 컨텍스트 실패 · 그래프 준비 전)이 있어도 잃지 않는다(`RenderFramePacketDeltas`).
        // 글리프 업로드는 곧바로 거울에 옮기고(첫 프레임에 만든 글리프가 HUD 에서 빠졌던 결함), 사라진 씬 키는 렌더러를 내릴 수 있는 프레임(`drawScenePreviews`)이 꺼낸다.
        _pendingDeltas.appendFrom( packet._deltas );
        if ( _bindings._pFrameRenderer != nullptr )
            _bindings._pFrameRenderer->acceptCanvasAtlasUploads( _pendingDeltas );
        // 패킷 사진도 첫 줄에서 옮긴다 — 본문이 워커에 넘기지 못하고 끝나면(어느 출구든) 이 함수를 나갈 때 의무가 "쓰지 못함" 을 알린다.
        PacketScreenshotClaim screenshot = std::move( packet._screenshot );
        // 훅에 넘길 디바이스가 아예 없으면 할 수 있는 일이 없다.
        if ( _bindings._pDevice == nullptr )
            return;

        std::ignore = executeFrameBody( packet, screenshot );

        // 프레임 본문이 중간에 멈추더라도 postPresent 통지는 반드시 보낸다.
        // 에디터는 이 신호로 그리기 스냅샷의 "그리는 중" 상태를 풀고, present 훅까지 가지 못한 프레임이면 낸 스냅샷을 건너뛴 것으로 친다.
        // 빠뜨리면 UI 스레드가 다음 스냅샷을 쓸 칸을 끝없이 기다린다(`DrawSnapshotHandoff`).
        if ( _postPresentDelegate.isBound() )
        {
            SW_PROFILE_SCOPE( "RT.PostPresentDelegate" ); // `RT.Frame` 밖이다
            _postPresentDelegate( *_bindings._pDevice, packet );
        }
        releaseContextAfterJob();
    }

    bool RenderThread::executeSimulationOnlyBody( RenderFramePacket& packet )
    {
        SW_PROFILE_SCOPE( "RT.Frame.SimulationOnly" );
        if ( ensureContextOnCurrentThread() == false )
            return false;
        runQueuedCommands();
        {
            // 프레임 자원(업로드 스테이징 · 해제 큐)은 그리는 프레임과 같이 연다 — 업로드가 그 프레임에 실린다.
            SW_PROFILE_SCOPE( "RT.BeginFrame" );
            if ( _beginFrameDelegate.isBound() )
                _beginFrameDelegate( *_bindings._pDevice );
            _bindings._pDevice->beginFrame();
        }
        if ( _bindings._pFrameRenderer != nullptr && _bindings._pFrameRenderer->isReady() )
        {
            FrameRenderer::updateTextureUploads( _bindings._pDevice, packet._viewportHeight );
            _bindings._pFrameRenderer->executePacketWithoutDrawing( _bindings._pDevice, packet );
        }
        // 제출만 하고 Present 하지 않는다(수직 동기도 기다리지 않는다) — Present 간격으로 건너뛰는 프레임과 같은 길이다.
        _bindings._pDevice->endFrame( false, false );
        return false;
    }

    void RenderThread::releaseContextAfterJob()
    {
        if ( _bContextBound.load( std::memory_order_relaxed ) )
        {
            _bindings._pDevice->unbindGraphicsContext();
            _bContextBound = false;
        }
    }

    bool RenderThread::runCommand( const RenderCommandDelegate& command )
    {
        // 워커가 없으면 명령을 맡긴 스레드(`executeAndWait` — 캡처 · 개발 도구)가 여기를 돈다. 그 태그가 아니라 렌더 쪽 용도로 센다.
        const ScopedMemoryTag memoryScope{ kMemoryTag };
        if ( _bindings._pDevice == nullptr || ensureContextOnCurrentThread() == false )
            return false;
        command( *_bindings._pDevice );
        releaseContextAfterJob();
        return true;
    }

    bool RenderThread::executeAndWait( const RenderCommandDelegate& command )
    {
        if ( _bindings._pDevice == nullptr )
        {
            SW_LOG_ERROR_ID( "RenderThread.ExecuteAndWaitNoBoundDevice", "executeAndWait() with no bound device - the render command is not run" );
            return false;
        }
        // 워커가 없으면 부른 스레드가 패킷을 실행하는 스레드다(`executeInline`). 렌더 스레드 자신이 부르면 기다릴 상대가 없다.
        if ( _bRunning.load( std::memory_order_acquire ) == false || ThreadUtil::getCurrentThreadID() == _thread.get_id() )
            return runCommand( command );
        return _packetRing.pushCommandAndWait( command );
    }

    void RenderThread::enqueueCommand( RenderCommandDelegate command )
    {
        if ( command.isBound() == false )
            return;
        _queuedCommand.push( std::move( command ) );
    }

    void RenderThread::flushCommands()
    {
        if ( isAttached() == false )
            return;
        // 멈추는 중이라 실행하지 못하면 `executeAndWait` 이 알린다. 그때 남은 명령은 `stop` 이 버린다.
        (void)executeAndWait( SW_DELEGATE_LAMBDA( RenderCommandDelegate, [this]( IRHIDevice& )
        {
            _packetThread.assertHeld();
            runQueuedCommands();
        } ) );
    }

    void RenderThread::runQueuedCommands()
    {
        SW_PROFILE_SCOPE( "RT.QueuedCommands" );
        vector<RenderCommandDelegate> listCommand;
        if ( _queuedCommand.takeAll( listCommand ) )
        {
            for ( const RenderCommandDelegate& command : listCommand )
            {
                command( *_bindings._pDevice );
            }
        }
        // 명령이 맡긴 패스 PSO(파이프라인 바꾸기 · 셰이더 리로드)의 앞단이 섰으면 이 프레임부터 갈아 끼운다.
        if ( _bindings._pFrameRenderer != nullptr )
            _bindings._pFrameRenderer->updatePassPSOChanges();
    }

    bool RenderThread::executeFrameBody( RenderFramePacket& packet, PacketScreenshotClaim& screenshot )
    {
        if ( packet._bValid == 0 )
            return false;
        // 그리지 않고 진행하는 프레임 — 사진 요청을 꺼내지 않고(다음에 그리는 프레임이 받는다) 기록 · Present 없이 상태만 받는다.
        if ( packet._drawMode == FrameDrawMode::SimulationOnly )
            return executeSimulationOnlyBody( packet );

        _screenshotWriter.beginFrame( findCapture(), screenshot.empty() == false );

        // 렌더 스레드 전체다. `GT.Packet.submit` 이 크면 GT 가 여기를 기다린다는 뜻이다.
        //
        // 무엇을 기다리는지는 아래 스코프들이 알려 준다. `RT.BeginFrame`(GPU 백프레셔),
        // `RT.ExecutePacket`(기록), `RT.PresentDelegate`(에디터 UI), `RT.Present`(제출)가 있다.
        // 주의: "RT.Frame - RT.Present = 기록 시간" 이 아니다. GPU 대기의 대부분은 Present 가 아니라 `beginFrame` 에
        // 있다(이번 프레임 얼로케이터가 풀릴 때까지 펜스를 기다린다). 그 대기는 **씬 복잡도가 아니라 GPU 와 프레임
        // 페이싱**이 정한다(Release 와 DX12 벤치에서 큐브 2000개를 200개로 줄여도 거의 그대로다). 기록 경로를 CPU 에서
        // 줄여도 프레임은 줄지 않는다.
        SW_PROFILE_SCOPE( ProfileKey::kRenderFrame.c_str() );

        // 컨텍스트를 잡지 못한 프레임은 기록하지 않는다(GL 호출이 버려진다). postPresent 통지는 executePacket 이 그래도 보낸다.
        if ( ensureContextOnCurrentThread() == false )
            return false;
        runQueuedCommands();

        const bool          bOffscreen   = packet._outputRenderTarget != nullptr;
        IRHICommandContext* pFrameStream = _bindings._pDevice->getFrameStreamContext();
        if ( bOffscreen && pFrameStream == nullptr )
        {
            SW_LOG_ERROR_ONCE_ID( "RenderThread.GetFrameStreamContextNullSkippingOffscreen", "getFrameStreamContext() is null; skipping offscreen packet" );
            return false;
        }

        // 프레임 수명주기는 경로와 무관하게 항상 여기서, 어떤 기록보다 먼저 한 번 연다. `beginFrame` 은 렌더 타깃을
        // 바인딩하지 않는다. 백버퍼를 잡는 것은 아래 명시적 백버퍼 렌더 패스(`kRHIBackBufferTexture`) 하나뿐이다. 이 둘은 반드시
        // 같이 있어야 한다(백버퍼 렌더 패스를 빼면 UI 가 직전 타깃과 상태에 그려지고 DX12 는 DEVICE_HUNG 이 난다).
        // 제출 정책은 매 프레임 갱신한다. 런타임에 gv 를 토글해도 다음 프레임부터 바로 적용된다.
        // 즉시 모드는 제출 횟수가 늘어 성능이 크게 떨어지므로, 모르고 그 상태로 측정하는 일이 없도록
        // 바뀐 순간에 한 번 로그를 남긴다.
        const bool bImmediateSubmit = packet._settings._bRHIImmediateSubmit != SW_FALSE; // 패킷의 설정 사본(`-gv_rhiImmediateSubmit`) — 렌더 스레드는 변수를 읽지 않는다
        if ( bImmediateSubmit != _bLastImmediateSubmit )
        {
            _bLastImmediateSubmit = bImmediateSubmit;
            SW_LOG_INFO_ID( "RenderThread.RHISubmitMode", "RHI submit mode: %#", _bLastImmediateSubmit ? "immediate (debug)" : "batched at endFrame" );
        }
        _bindings._pDevice->setImmediateSubmit( bImmediateSubmit );
        // 개발 강제 회전(`-gv_forceScreenRotation`). 바뀐 프레임에만 스왑체인을 다시 만든다 — 프레임을 열기 전이라 백버퍼를 쥔 기록이 없다(창 크기 바뀜과 같은 자리).
        _bindings._pDevice->setForcedSurfaceTransform( packet._settings._diagnostics._forcedSurfaceTransform );
        // HDR 백버퍼에 내는 길(UI RT 합성 · 인코딩)은 렌더러에 있다. 렌더러가 서지 않았으면(파이프라인 바꾸기 실패) 이 프레임을 열기 전에 장치를 SDR 로 내린다.
        // 게임 스레드도 같은 규칙으로 SDR 을 요청하지만(`EngineRenderer::DisplayOutput::apply`) 그 요청은 링에 든 패킷 뒤에 오므로, 그 사이 프레임의 UI 가 HDR 백버퍼에 SDR 형식 PSO 로 그렸다.
        // 렌더러가 다시 서면 게임 스레드의 요청이 HDR 로 되돌린다. 열린 프레임이 없는 자리라 스왑체인을 다시 만들 수 있다(강제 회전과 같다).
        const bool bRendererNotReady = _bindings._pFrameRenderer != nullptr && _bindings._pFrameRenderer->isReady() == false;
        if ( bRendererNotReady && _bindings._pDevice->getBackBufferColorSpace() != RHIColorSpace::SRGBNonLinear )
            (void)_bindings._pDevice->setBackBufferColorSpace( RHIColorSpace::SRGBNonLinear, RHIDisplayMetadata{} );
        {
            // 여기가 GPU 백프레셔다. 백엔드의 `beginFrame` 은 이번 프레임이 쓸 커맨드
            // 얼로케이터와 프레임 리소스가 풀릴 때까지 펜스를 기다린다.
            SW_PROFILE_SCOPE( "RT.BeginFrame" );
            // 건 훅(개발 도구의 장치 손실 흉내 — 실제 TDR 이 막히는 펜스 대기 자리)을 부른다.
            if ( _beginFrameDelegate.isBound() )
                _beginFrameDelegate( *_bindings._pDevice );
            _bindings._pDevice->beginFrame();
        }
        // 텍스처 전송은 이번 프레임이 기록한 것보다 먼저 실행된다 — 게임 뷰를 지우는 기록보다도 앞에서, 렌더러(주 화면 · 미리보기) 수와 상관없이 한 번 낸다.
        if ( _bindings._pFrameRenderer != nullptr && _bindings._pFrameRenderer->isReady() )
            FrameRenderer::updateTextureUploads( _bindings._pDevice, packet._viewportHeight ); // 이번 패킷의 출력 높이 — 렌더러의 출력 크기는 그린 프레임에서만 갱신된다
        // 열지 못한 프레임(스왑체인 이미지를 얻지 못함 · 크기 0)은 기록해도 제출되지 않는다 — 그린 척하면 한 번뿐인 일(정점 풀 · 프로브 칠하기 · 층 굽기 · 쿠키)과 지난 깊이 ·
        // 노출 기록이 없는 그림을 있다고 믿는다. 그리지 않고 진행하는 프레임과 같은 길로 상태만 받고, 다음에 그리는 프레임이 시간 누적을 버린다.
        if ( _bindings._pDevice->isFrameStarted() == false )
        {
            if ( _bindings._pFrameRenderer != nullptr && _bindings._pFrameRenderer->isReady() )
                _bindings._pFrameRenderer->executePacketWithoutDrawing( _bindings._pDevice, packet );
            _bindings._pDevice->endFrame( false, false );
            RenderPresentCounter::addOne(); // 그리기 길로 프레임 끝까지 왔다 — 최소화한 동안도 시나리오(engine.window_present)가 이 수로 그 길을 지났음을 본다
            return false;                   // 이 게임 프레임의 그림은 없다 — 사진은 지난 그림을 대신 쓰지 않고 "쓰지 못함" 으로 끝난다(`executePacket`)
        }

        // 게임 뷰 렌더 타깃을 잡는다. 오프스크린도 프레임 스트림과 같은 스트림, 같은 제출이고, 순서는 큐 순서와
        // 아래 transitionTextureToShaderRead 의 배리어가 보장한다(별도 스트림이나 블로킹 제출을 두지 않는다).
        if ( bOffscreen )
            pFrameStream->clearRenderTargets( RHIRenderPassBeginInfo::color( packet._outputRenderTarget, RHIRenderPassLoadOp::Clear, packet._clearColor ) );

        // 그래프가 이 프레임을 실제로 그렸는가. 그리지 않은 프레임(렌더러 준비 전, 주 시점이 없는 패킷)은 백버퍼를 아무도 건드리지 않았다.
        bool bGraphDrew = false;
        if ( _bindings._pFrameRenderer != nullptr && _bindings._pFrameRenderer->isReady() )
        {
            // 그래프 실행 바깥의 준비 작업(업로드 큐 정리 등)도 여기에 포함된다. 안쪽의
            // `RT.Graph.executeParallel` 만으로는 그 차이가 테이블에서 사라진다.
            SW_PROFILE_SCOPE( "RT.ExecutePacket" );
            bGraphDrew = _bindings._pFrameRenderer->executePacket( _bindings._pDevice, packet );
        }

        // 에디터가 게임 뷰 텍스처를 샘플링한다. 읽기 상태로 바꾼다(열려 있는 렌더 패스도 여기서 닫힌다).
        if ( bOffscreen )
            pFrameStream->transitionTextureToShaderRead( packet._outputRenderTarget );

        drawScenePreviews( packet, pFrameStream, bGraphDrew );

        // UI 의 업로드는 백버퍼 패스를 열기 전에 한다 — 열린 패스 안의 복사는 Vulkan 이 패스를 닫아 그 뒤의 UI 드로우를 버린다.
        if ( _prepareDelegate.isBound() )
        {
            SW_PROFILE_SCOPE( "RT.PrepareDelegate" );
            const RHIUploadPhase phase{ *_bindings._pDevice, RHIUploadPhaseKey{} };
            _prepareDelegate( phase, packet );
        }

        // UI(presentDelegate)는 백버퍼에 그린다. 그래프가 오프스크린이나 백버퍼 어디에 그렸든, 여기서 타깃을
        // 명시적으로 백버퍼로 되돌린다. 그래프가 백버퍼에 그린 경우도 있으므로 Load 여야 한다.
        // 미리 돌린 화면이면 이 패스에 그리는 쪽(presentDelegate — 에디터 ImGui)이 열린 패스의 대상에서 회전 · 크기를 읽어 돌린다(`IRHICommandContext::getOpenPassSurfaceRotation`).
        const bool bRendererReady = _bindings._pFrameRenderer != nullptr && _bindings._pFrameRenderer->isReady();
        // 화면 쓰기 앞의 한 자리에서 화면 대상과 그 PSO 를 지금 백버퍼에 맞춘다. 그리지 않은 프레임(기동 첫 프레임 포함)은 셋업을 건너뛰었고, 그린 프레임은 이미 맞아 할 일이 없다.
        if ( bRendererReady && pFrameStream != nullptr )
        {
            SW_PROFILE_SCOPE( "RT.ScreenOutput" );
            _bindings._pFrameRenderer->prepareScreenOutput( *pFrameStream );
        }
        const RHITextureHandle screenTarget = bRendererReady ? _bindings._pFrameRenderer->getDisplayEncode().getScreenTarget() : kRHIBackBufferTexture;
        if ( pFrameStream != nullptr )
        {
            // 오프스크린 경로에서는 그래프가 게임 RT 에만 그렸으므로 백버퍼는 아직 아무도 건드리지 않았다.
            // 그래서 여기서 클리어한다. 백버퍼 경로에서는 그래프가 이미 그렸으므로 보존해야 한다.
            // 그래프가 그리지 않은 프레임도 백버퍼는 받은 그대로(Vulkan 은 레이아웃 UNDEFINED)라 Load 로 열 수 없다 — 클리어한다.
            const RHIRenderPassLoadOp loadOp = ( bOffscreen || bGraphDrew == false ) ? RHIRenderPassLoadOp::Clear : RHIRenderPassLoadOp::Load;
            pFrameStream->beginRenderPass( RHIRenderPassBeginInfo::color( screenTarget, loadOp, packet._clearColor ) );
        }

        if ( _presentDelegate.isBound() )
        {
            // 에디터 UI 가 이 훅으로 백버퍼에 그린다. 에디터를 켜면 이것이 프레임의 큰 비중을 차지한다.
            SW_PROFILE_SCOPE( "RT.PresentDelegate" );
            _presentDelegate( *_bindings._pDevice, packet );
        }
        // 위에서 연 백버퍼 패스를 연 쪽이 닫는다(남겨 두면 endFrame 이 닫지만 패스의 끝이 어디인지 여기서 보이게 둔다).
        if ( pFrameStream != nullptr )
            pFrameStream->endRenderPass();
        // 화면에 쓰는 일이 모두 끝났다 — HDR 출력이면 UI 를 합성해 인코딩한다(SDR 은 아무것도 하지 않는다).
        if ( pFrameStream != nullptr && bRendererReady )
            _bindings._pFrameRenderer->getDisplayEncode().recordToSwapchain( *pFrameStream );
        // 회전 시험(`-gv_screenshotBackBuffer`)의 사진은 화면 출력이 돌린 스왑체인 이미지다. 표시 뒤에는 이미지가 버려져 여기서 사본을 뜬다(읽기는 아래 패킷 사진).
        // 캡처가 없는 구성(배포)은 사본을 뜨지 않고, 읽기가 사본 없음으로 알린다(`ScreenshotWriter::writePacketScreenshot`).
        const bool           bBackBufferScreenshot = packet._settings._bScreenshotFromBackBuffer != SW_FALSE && screenshot.empty() == false && pFrameStream != nullptr && bRendererReady;
        IFrameCapture* const pCapture              = findCapture();
        if ( bBackBufferScreenshot && pCapture != nullptr )
            pCapture->recordBackBufferCopy( *pFrameStream );

        {
            // 제출과 Present 다. GPU 가 밀리면 여기서 기다린다.
            SW_PROFILE_SCOPE( "RT.Present" );
            // VSync 는 디바이스가 채택한 값이다. 여기 true 를 고정해 두면 EngineConfig 의
            // `_window._bVSync` 와 CLI `-vsync` 가 둘 다 무시되고 프레임이 모니터 주사율에 묶인다.
            const uint32 presentInterval = _presentInterval.load( std::memory_order_acquire );
            _presentFrameCounter         = presentInterval == 0 ? 0 : ( _presentFrameCounter + 1 ) % presentInterval;
            _bindings._pDevice->endFrame( _bindings._pDevice->isVSyncEnabled(), presentInterval != 0 && _presentFrameCounter == 0 );
            RenderPresentCounter::addOne(); // 감시 값 `Render.PresentedFrames` — 시나리오가 그린 프레임 수로 기다린다
        }
        // 외부 프로파일러(Tracy)의 렌더 스레드 프레임 경계다. 주 프레임(게임 스레드)과 주기가 달라 이름을 따로 둔다.
        IProfilerBackend* pProfilerBackend = ProfilerBackend::getActiveBackend();
        if ( pProfilerBackend != nullptr )
            pProfilerBackend->markFrame( "Render" );

        {
            // 드라이버의 GPU 메모리 사용량과 예산을 장부에 기록한다. 첫 프레임에도 묻는다. 보고가 "모름" 으로 시작하지 않게 하려는 것이다.
            // 프레임을 기록하는 이 스레드에서 묻는다(GL 은 컨텍스트를 잡고 묻는다. 다른 스레드면 이 프레임을 기다린다).
            const bool bRefreshBudget = ( _budgetFrameCounter % kBudgetRefreshFrames ) == 0;
            ++_budgetFrameCounter;
            if ( bRefreshBudget )
            {
                SW_PROFILE_SCOPE( "RT.RefreshGPUMemoryBudget" );
                _bindings._pDevice->refreshGPUMemoryBudget();
            }
        }

        SW_PROFILE_SCOPE( "RT.AfterPresent" ); // 사진 · 첨부 읽기
        // 이 프레임의 그림은 지금만 있다 — 패킷이 실은 사진과 실행 중 요청을 여기서 읽고, 파일 쓰기는 워커가 한다.
        _screenshotWriter.writePacketScreenshot( pCapture, screenshot, bGraphDrew, bBackBufferScreenshot );
        _screenshotWriter.writeRequestedScreenshot( pCapture, bGraphDrew );
        // 에디터 렌더 타깃 창의 CPU 읽기와 `gpu.inspect x y` 의 첨부 값 읽기(개발 도구 — 배포는 검사 셋이 없다). 스크린샷과 같은 위치라 endFrame 뒤, 이 프레임이 그린 내용이 들어 있다.
        IRenderFrameValidator* const pChecks = findDebugChecks();
        if ( pChecks != nullptr && _bindings._pDevice != nullptr )
            pChecks->serviceAfterFrameEnd( *_bindings._pDevice );

        return true;
    }

    void RenderThread::drawScenePreviews( RenderFramePacket& packet, IRHICommandContext* pFrameStream, bool bMainDrew )
    {
        // 씬마다 그리지 못한 배치 수를 이 프레임 것으로 다시 쓴다(캡처 준비 판정 `CaptureReadiness`). 주 화면이 그리지 않은 프레임은 줄이 없다 — 그려진 그림이 없으니 준비가 아니다(`CaptureReadiness::countPendingRenderJobs` 의 계약).
        array<SceneReadiness, SceneReadinessTable::kCapacity> arrReadiness{};
        uint32                                                sceneCount = 0;
        if ( bMainDrew )
            arrReadiness[sceneCount++] = SceneReadiness{ SceneKey::makeActive(), _bindings._pFrameRenderer->getLastPendingPSOBatchCount() + packet._pendingAssetCount, _bindings._pFrameRenderer->getLastBuildingPSOBatchCount(), _bindings._pFrameRenderer->getLastFailedBatchCount() };
        // 볼륨 안개의 상태는 주 화면의 것만 올린다(미리보기 렌더러는 쓰지 않는다 — 에디터 창이 보이는 이유가 주 화면의 이유다).
        if ( bMainDrew )
        {
            FrameFog::publishMainVolumeState( _bindings._pFrameRenderer->getFogVolumeState() );
            RenderConvergenceSample::publish( _bindings._pFrameRenderer->getConvergenceSample() ); // 사진 앞 렌더 정착 조건(`RenderConvergenceSample.cpp`)
        }

        // 미리보기 씬(에디터 툴 창)은 씬마다의 렌더러로 자기 타깃에 그린다(`OffscreenSceneRenderers` — 캡처와 같은 길). 사라진 씬의 렌더러는 그 씬과 함께 내린다.
        const bool bCanDrawPreviews = _bindings._pFrameRenderer != nullptr && _bindings._pFrameRenderer->isReady() && _bindings._pOffscreenRenderers != nullptr && pFrameStream != nullptr;
        if ( bCanDrawPreviews )
        {
            SW_PROFILE_SCOPE( "RT.ScenePreviews" );
            // 새 렌더러가 서는 걸음도 그리는 뷰와 같은 상한을 쓴다(0 은 무제한). 결정적 실행은 만든 프레임에 바로 그린다.
            const uint32 maxPreviewCount = packet._scenePreviewCount > 0 ? engine::EngineScopeUtil::getSubsystem<EngineConfig>()._render._maxPreviewViewsPerFrame : 0u;
            uint32       startStepCount  = ( maxPreviewCount > 0 ? FrameCountLimit::fromCount( maxPreviewCount ) : FrameCountLimit{} ).getMaxCount();
            for ( uint32 previewIndex = 0; previewIndex < packet._scenePreviewCount && sceneCount < arrReadiness.size(); ++previewIndex )
            {
                RenderFramePacket&                           preview = *packet._listScenePreview[previewIndex];
                const OffscreenSceneRenderers::PreviewResult result  = _bindings._pOffscreenRenderers->executePreview( *_bindings._pFrameRenderer, _bindings._pDevice, preview, preview._clearColor, startStepCount );
                if ( result._bStarting )
                {
                    arrReadiness[sceneCount++] = SceneReadiness{ preview._sceneKey, 1u, 0u, 0u }; // 첫 그림이 다음 프레임이다 — 남은 일로 센다
                    continue;
                }
                const FrameRenderer* const pRenderer = result._pRenderer;
                // 실패는 렌더러가 로그로 남기고 타깃은 클리어 색으로 남는다 — 기다려도 나아지지 않으니 남은 일이 아니라 실패로 센다
                arrReadiness[sceneCount++] = pRenderer != nullptr ? SceneReadiness{ preview._sceneKey, pRenderer->getLastPendingPSOBatchCount() + preview._pendingAssetCount, pRenderer->getLastBuildingPSOBatchCount(), pRenderer->getLastFailedBatchCount() }
                                                                  : SceneReadiness{ preview._sceneKey, 0u, 0u, 1u };
            }
            for ( const SceneKey sceneKey : _pendingDeltas._listRetiredSceneKey )
            {
                _bindings._pOffscreenRenderers->retire( sceneKey );
            }
            _pendingDeltas._listRetiredSceneKey.clear();
        }
        _sceneReadiness.replace( arrReadiness, sceneCount );
    }

    RenderThread::SceneReadinessTable::SceneReadinessTable()
        : _mutex{}
        , _arrSceneReadiness{}
        , _count{ 0 }
    {
    }

    void RenderThread::SceneReadinessTable::replace( const array<SceneReadiness, kCapacity>& arrReadiness, uint32 count )
    {
        scoped_lock<mutex> lock{ _mutex };
        _arrSceneReadiness = arrReadiness;
        _count             = count;
    }

    optional<RenderThread::SceneReadiness> RenderThread::SceneReadinessTable::find( SceneKey sceneKey ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        for ( uint32 index = 0; index < _count; ++index )
        {
            if ( _arrSceneReadiness[index]._sceneKey == sceneKey )
                return _arrSceneReadiness[index];
        }
        return nullopt;
    }

    RenderThread::PacketRing::PacketRing()
        : _arrRingBuffer{}
        , _head{ 0 }
        , _tail{ 0 }
        , _stop{}
        , _mutex{}
        , _cvProduce{}
        , _cvConsume{}
        , _cvIdle{}
        , _pPendingCommand{ nullptr }
        , _bCommandSucceeded{ SW_FALSE }
    {
    }

    void RenderThread::PacketRing::open()
    {
        _stop = StopSource{};
    }

    void RenderThread::PacketRing::close()
    {
        {
            // 멈춤 표시는 대기 쪽과 같은 락 안에서 설정한다. 렌더 스레드는 `_mutex` 를 잡은 채 조건(_stop, 새 패킷)을 보고 잠드는데, 락 밖에서
            // 설정하고 알리면 "조건을 거짓으로 본 뒤, 실제로 잠들기 전" 틈에 알림이 끼어 사라지고, 렌더 스레드는 영영 자고 `stop` 의 join 이 멈춘다
            // (백엔드 교체와 gv_useRenderThread 토글에서 가장 잘 드러났다).
            scoped_lock<mutex> lock{ _mutex };
            _stop.requestStop();
        }
        _cvProduce.notify_all();
        _cvConsume.notify_all();
        _cvIdle.notify_all();
    }

    bool RenderThread::PacketRing::waitForFreeSlot()
    {
        const uint32       nextHead = ( _head.load( std::memory_order_relaxed ) + 1 ) % kCapacity;
        unique_lock<mutex> lock{ _mutex };
        WindowMessageWait::wait( _cvProduce, lock, [this, nextHead]() SW_REQUIRES_LOCK( _mutex )
        { return _stop.isStopRequested() || nextHead != _tail.load( std::memory_order_acquire ); } );
        return _stop.isStopRequested() == false;
    }

    void RenderThread::PacketRing::push( RenderFramePacket& packet )
    {
        {
            scoped_lock<mutex> lock{ _mutex };
            const uint32       currentHead = _head.load( std::memory_order_relaxed );
            // 맞바꾸기다. 호출하는 쪽은 이 슬롯에 있던 지난 패킷의 저장소를 받아 다음 프레임에 그대로 쓴다.
            std::swap( _arrRingBuffer[currentHead], packet );
            _head.store( ( currentHead + 1 ) % kCapacity, std::memory_order_release );
        }
        _cvConsume.notify_one();
    }

    void RenderThread::PacketRing::waitUntilEmpty()
    {
        unique_lock<mutex> lock{ _mutex };
        WindowMessageWait::wait( _cvIdle, lock, [this]() SW_REQUIRES_LOCK( _mutex )
        { return _stop.isStopRequested() || _tail.load( std::memory_order_acquire ) == _head.load( std::memory_order_acquire ); } );
    }

    bool RenderThread::PacketRing::pushCommandAndWait( const RenderCommandDelegate& command )
    {
        unique_lock<mutex> lock{ _mutex };
        SW_ASSERT( _pPendingCommand == nullptr ); // 맡기는 쪽은 게임 스레드 하나이고 끝날 때까지 기다린다
        _pPendingCommand   = &command;
        _bCommandSucceeded = SW_FALSE;
        _cvConsume.notify_one();
        WindowMessageWait::wait( _cvIdle, lock, [this]() SW_REQUIRES_LOCK( _mutex )
        { return _pPendingCommand == nullptr || _stop.isStopRequested(); } );
        if ( _pPendingCommand == &command )
        {
            // 렌더 스레드가 멈추는 중이라 집어 가지 않았다 — 맡긴 것을 거둔다(명령의 수명은 이 함수 안이다).
            _pPendingCommand = nullptr;
            lock.unlock();
            SW_LOG_ERROR_ID( "RenderThread.RenderThreadStoppedBefore", "The render thread stopped before running the render command" );
            return false;
        }
        return _bCommandSucceeded == SW_TRUE;
    }

    RenderThread::PacketRing::Job RenderThread::PacketRing::waitForJob()
    {
        const uint32       currentTail = _tail.load( std::memory_order_relaxed );
        unique_lock<mutex> lock{ _mutex };
        _cvConsume.wait( lock, [this, currentTail]() SW_REQUIRES_LOCK( _mutex )
        { return _stop.isStopRequested() || currentTail != _head.load( std::memory_order_acquire ) || _pPendingCommand != nullptr; } );
        if ( currentTail != _head.load( std::memory_order_acquire ) )
            return Job{ &_arrRingBuffer[currentTail], nullptr };
        return Job{ nullptr, _stop.isStopRequested() ? nullptr : _pPendingCommand };
    }

    void RenderThread::PacketRing::completePacket()
    {
        {
            scoped_lock<mutex> lock{ _mutex };
            _tail.store( ( _tail.load( std::memory_order_relaxed ) + 1 ) % kCapacity, std::memory_order_release );
        }
        _cvProduce.notify_one();
        _cvIdle.notify_all();
    }

    void RenderThread::PacketRing::completeCommand( bool bSucceeded )
    {
        {
            scoped_lock<mutex> lock{ _mutex };
            _bCommandSucceeded = bSucceeded ? SW_TRUE : SW_FALSE;
            _pPendingCommand   = nullptr;
        }
        _cvIdle.notify_all();
    }

    void RenderThread::discardPendingRenderTargetRead()
    {
        if ( IRenderFrameValidator* const pChecks = findDebugChecks() )
            pChecks->discardRenderTargetRead();
    }

    IRenderFrameValidator* RenderThread::findDebugChecks() const
    {
        return _bindings._pFrameRenderer != nullptr ? _bindings._pFrameRenderer->getFrameGraphExecutor().findDebugChecks() : nullptr;
    }

    IFrameCapture* RenderThread::findCapture() const
    {
        return _bindings._pFrameRenderer != nullptr ? _bindings._pFrameRenderer->findCapture() : nullptr;
    }

    bool RenderThread::ensureContextOnCurrentThread()
    {
        if ( _bindings._pDevice == nullptr )
            return false;
        if ( _bContextBound.load( std::memory_order_relaxed ) )
            return true;

        // 실패 로그는 디바이스가 남긴다(가진 스레드와 시간까지 포함한다). 같은 실패를 두 줄로 남기지 않는다.
        // 컨텍스트가 스레드에 묶이지 않는 디바이스(DX12, Vulkan)는 붙일 것이 없어 바로 붙은 것으로 본다.
        if ( _bindings._pDevice->bindGraphicsContext() == false )
            return false;
        _bContextBound = true;
        return true;
    }
} // namespace sw
