#include "pch.h"

#include "Engine/Renderer/RenderThread.h"

#include "Core/Concurrency/DiskIOForbiddenScope.h"
#include "Core/Concurrency/ThreadName.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/thread.h"
#include "Core/File/FileUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/LogOnce.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Process/Process.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Asset/Image/ImageFileWriter.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Config/EngineConfig.h"
#include "Engine/Graphics/RHI/IRHICommandContext.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/RHITextureDesc.h"
#include "Engine/Graphics/RHI/RHIUploadPhase.h"
#include "Engine/Graphics/RHI/Transfer/RHITransferUtil.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Profiling/ProfilerBackend.h"
#include "Engine/Renderer/Capture/RenderTargetImageFile.h"
#include "Engine/Renderer/Debug/RenderDebugRegistrySubsystem.h"
#include "Engine/Renderer/Frame/FrameRenderer.h"
#include "Engine/Renderer/Frame/OffscreenSceneRenderers.h"
#include "Engine/Renderer/Frame/PostProcess/FrameFog.h"
#include "Engine/Renderer/Frame/View/RenderConvergenceSample.h"
#include "Engine/Renderer/Frame/View/RenderPresentCounter.h"

namespace sw
{
    namespace
    {
        struct RenderThreadInternal
        {
            /** @brief `gv_useRenderThread` 의 기본값입니다. 엔진 설정 `_render._bRenderThread` 를 따르라는 뜻이다. */
            static constexpr int32 kWorkerFromEngineConfig = -1;

            /** @brief 전용 워커를 띄울지입니다. @p requested(`gv_useRenderThread`)가 음수면 @p bConfigured(엔진 설정), 0 이면 끔, 양수면 켬입니다. */
            static bool resolveWorker( int32 requested, bool bConfigured ) { return requested < 0 ? bConfigured : requested != 0; }

            /** @brief Present 캡처를 켠 뒤 쓰기 전에 더 그릴 프레임 수입니다. 켠 프레임의 캡처 텍스처는 아직 비어 있을 수 있습니다. */
            static constexpr uint32 kPresentCaptureWaitFrames = 1;
            /**
             * @brief 스크린샷 우편함 서비스입니다. 렌더러를 짓지 않는 호스트(전용 서버)와 서비스 범위가 서지 않은 곳에는 없어 nullptr 입니다.
             * @details 없으면 요청을 받을 곳이 없다 — 정적 창구는 요청을 오류로 알리고 버리며, 읽는 창구는 "아직 아무것도 처리하지 않았다" 로 답한다.
             */
            static ScreenshotRequestQueueSubsystem* findMailbox() { return engine::findSubsystem<ScreenshotRequestQueueSubsystem>(); }

            /**
             * @brief 사진 한 장의 파일 쓰기입니다. 렌더 스레드가 GPU 에서 읽어 만들고, 워커가 RGBA 로 풀어 쓴 뒤 우편함에 알린다.
             * @details 패킷 사진(`_packetScreenshot` 이 찼다 — 끝 알림은 그 의무가 한다)과 실행 중 요청(개발 명령 · 편집기 버튼 · 시작 인자 사진 — `reportCompleted`)이 같은 모양이다.
             *          렌더 스레드는 파일을 쓰지 않는다(언리얼 `FScreenshotRequest` 도 읽은 픽셀을 파일로 쓰는 일은 게임 쪽 비동기 작업이다).
             */
            struct ScreenshotFileWrite
            {
                AbsolutePath                     _path;     ///< 쓸 파일. 바이트 요청이면 비었다
                string                           _name;     ///< 로그에 남길 이름(`ScreenshotRequest::_name`)
                vector<uint8>                    _bytes;    ///< GPU 에서 읽은 그대로의 바이트
                RHITextureMipSpan                _layout{}; ///< `_pData` 는 비운다 - 워커는 `_bytes` 로 읽는다
                RHIFormat                        _format{ RHIFormat::R8G8B8A8_UNORM };
                ScreenshotRequestQueueSubsystem* _pMailbox{ nullptr };              ///< 다 쓰면 알린다 - 엔진 종료는 모듈을 내리기 전에 엔진 태스크를 모두 기다린다
                shared_ptr<atomic<uint32>>       _pInFlight;                        ///< 실행 중 요청: 쓰는 중인 수(0 이 될 때까지 다음 요청을 꺼내지 않는다)
                PacketScreenshotClaim            _packetScreenshot;                 ///< 패킷 사진의 끝 알림 의무(잡이 버려져도 사라질 때 "쓰지 못함" 으로 알린다)
                uint32                           _ticket{ 0 };                      ///< 실행 중 요청의 표(`ScreenshotRequestQueueSubsystem::requestFile` · `requestPNGBytes`)
                ScreenshotOutput                 _output{ ScreenshotOutput::File }; ///< 실행 중 요청: PNG 바이트면 파일을 쓰지 않는다
            };

            /** @brief 바이트 요청의 PNG 를 만들어 우편함에 둔다(`requestScreenshotPNGBytes`). 풀지 못하면 실패로 알린다. */
            static void encodeRequestedPNGBytes( const ScreenshotFileWrite& write )
            {
                vector<uint8> rgbaBytes;
                vector<uint8> pngBytes;
                const bool    bUnpacked = RenderTargetImageFile::unpackRGBA8( write._bytes, write._layout, write._format, rgbaBytes );
                if ( bUnpacked )
                    ImageFileWriter::encodePNGRGBA8( rgbaBytes, write._layout._width, write._layout._height, pngBytes );
                const bool bEncoded = bUnpacked && pngBytes.empty() == false;
                if ( bEncoded == false )
                    SW_LOG_WARNING_ID( "Screenshot.BytesNotEncoded", "Screenshot byte request '%#' was not encoded", write._name.c_str() );
                if ( write._pMailbox != nullptr )
                    write._pMailbox->reportCompletedPNGBytes( write._ticket, bEncoded, std::move( pngBytes ) );
            }

            /** @brief 워커 잡 본문입니다. 풀어 쓰고(실패는 쓰는 쪽이 경로와 함께 Error 로 남긴다) 처리했음을 알린다 - 기다리는 쪽은 처리 수로 끝을 알고, 그때 파일은 다 써졌다. */
            static void runScreenshotFileWrite( const TaskArgs& args )
            {
                const shared_ptr<ScreenshotFileWrite> pWrite = args.get<shared_ptr<ScreenshotFileWrite>>( 0 );
                ScreenshotFileWrite&                  write  = *pWrite;
                if ( write._output == ScreenshotOutput::PNGBytes )
                {
                    encodeRequestedPNGBytes( write );
                    --*write._pInFlight;
                    return;
                }
                const bool bWritten = RenderTargetImageFile::writeImageFile( write._bytes, write._layout, write._format, write._path );
                if ( write._packetScreenshot.empty() == false )
                {
                    write._packetScreenshot.complete( bWritten );
                    return;
                }
                if ( bWritten )
                    SW_LOG_INFO_ID( "Screenshot.Saved", "Screenshot saved: %#", write._path.c_str() );
                else
                    SW_LOG_WARNING_ID( "Screenshot.NotWritten", "Screenshot was not written: %#", write._path.c_str() );
                if ( write._pMailbox != nullptr )
                    write._pMailbox->reportCompleted( write._ticket, bWritten );
                --*write._pInFlight;
            }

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
        : _pDevice{ nullptr }
        , _pFrameRenderer{ nullptr }
        , _pOffscreenRenderers{ nullptr }
        , _pendingDeltas{}
        , _packetThread{}
        , _prepareHook{}
        , _presentHook{}
        , _postPresentHook{}
        , _beginFrameHook{}
        , _thread{}
        , _bRunning{ SW_FALSE }
        , _stop{}
        , _bContextBound{ false }
        , _bLastImmediateSubmit{ SW_FALSE }
        , _bConfiguredWorker{ SW_FALSE }
        , _budgetFrameCounter{ 0 }
        , _bScenarioCaptureEnabled{ false }
        , _presentInterval{ 1u }
        , _presentFrameCounter{ 0 }
        , _scenePendingMutex{}
        , _arrScenePending{}
        , _scenePendingCount{ 0 }
        , _requestedScreenshot{}
        , _requestedScreenshotWaitFrames{ 0 }
        , _pRequestedScreenshotWritesInFlight{ make_shared<atomic<uint32>>( 0u ) }
        , _arrRingBuffer{}
        , _head{ 0 }
        , _tail{ 0 }
        , _pPendingCommand{ nullptr }
        , _bCommandSucceeded{ false }
        , _queuedCommand{}
    {
    }

    RenderThread::~RenderThread()
    {
        stop();
    }

    bool RenderThread::linkInline( IRHIDevice* pDevice, FrameRenderer* pFrameRenderer, OffscreenSceneRenderers* pOffscreenRenderers )
    {
        if ( pDevice == nullptr )
            return false;

        if ( _bRunning.load( std::memory_order_relaxed ) )
        {
            SW_LOG_WARNING_ID( "RenderThread.BindIgnoredWhileWorker", "linkInline() ignored while worker is running." );
            return false;
        }

        _pDevice             = pDevice;
        _pFrameRenderer      = pFrameRenderer;
        _pOffscreenRenderers = pOffscreenRenderers;
        _bContextBound       = false;
        SW_LOG_INFO_ID( "RenderThread.BoundInlineSubmitNo", "Bound for inline submit (no dedicated worker). Backend=%#", pDevice->getBackendName() );
        return true;
    }

    bool RenderThread::attach( IRHIDevice* pDevice, FrameRenderer* pFrameRenderer, OffscreenSceneRenderers* pOffscreenRenderers )
    {
        // 기동 값이다. 품질 단계를 바꿔 엔진 설정을 다시 읽어도 스레드 모드는 그대로다(언리얼 `r.RHIThread.Enable` 도 기동 때 정한다).
        _bConfiguredWorker = engine::getSubsystem<EngineConfig>()._render._bRenderThread ? SW_TRUE : SW_FALSE;
        const bool bWorker = RenderThreadInternal::resolveWorker( gv_useRenderThread, _bConfiguredWorker != SW_FALSE );
        return bWorker ? start( pDevice, pFrameRenderer, pOffscreenRenderers ) : linkInline( pDevice, pFrameRenderer, pOffscreenRenderers );
    }

    bool RenderThread::start( IRHIDevice* pDevice, FrameRenderer* pFrameRenderer, OffscreenSceneRenderers* pOffscreenRenderers )
    {
        if ( _bRunning.load( std::memory_order_relaxed ) )
            return true;

        // 만든 스레드에서만 쓰는 장치(WebGPU)는 명령줄로 켜도 받지 않는다. 플랫폼 이름 대신 능력 표로 가른다(docs/agents/Platform.md).
        if ( pDevice != nullptr && pDevice->getCapabilities()._bDedicatedRenderThread == SW_FALSE )
        {
            SW_LOG_ERROR_ID( "RenderThread.DeviceRejectsDedicatedThread",
                             "Backend %# can only be used on the thread that created it - the dedicated render thread is not started (use -gv_useRenderThread=0 or _render._bRenderThread=false)",
                             pDevice->getBackendName() );
            return false;
        }

        if ( linkInline( pDevice, pFrameRenderer, pOffscreenRenderers ) == false )
            return false;

        RenderThreadInternal::unbindGraphicsContext( pDevice );

        _stop     = StopSource{};
        _bRunning = SW_TRUE;
        _thread   = sw::thread( EngineThreadAccess::getKey(), &RenderThread::threadMain, this );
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
            discardPendingRenderTargetRead(); // 인라인 제출은 호출한 스레드가 읽기를 이었다 — 티켓이 팩토리보다 오래 살지 않게 한다
            _queuedCommand.clear();           // 아래 멈춤과 같은 까닭
            _pDevice             = nullptr;
            _pFrameRenderer      = nullptr;
            _pOffscreenRenderers = nullptr;
            _bContextBound       = false;
            return;
        }
        {
            // 멈춤 표시는 대기 쪽과 같은 락 안에서 설정한다. 렌더 스레드는 `_mutex` 를 잡은 채 조건(_stop, 새 패킷)을 보고 잠드는데, 락 밖에서
            // 설정하고 알리면 "조건을 거짓으로 본 뒤, 실제로 잠들기 전" 틈에 알림이 끼어 사라지고, 렌더 스레드는 영영 자고 아래 join 이 멈춘다
            // (백엔드 교체와 gv_useRenderThread 토글에서 가장 잘 드러났다).
            ScopedLock<mutex> lock{ _mutex };
            _stop.requestStop();
        }
        _cvProduce.notify_all();
        _cvConsume.notify_all();
        _cvIdle.notify_all();
        if ( _thread.joinable() )
        {
            if ( std::this_thread::get_id() != _thread.get_id() )
                _thread.join();
        }
        discardPendingRenderTargetRead(); // 스레드가 끝난 뒤, 디바이스를 놓기 전에
        // 남은 명령은 그것을 넣은 쪽(`this` 를 잡은 서브시스템 · 렌더러)을 가리키고, 그쪽은 이 뒤에 내려간다. 다음 시작으로 넘기지 않는다.
        // 다시 서는 서브시스템은 초기화에서 지금 값(고른 파이프라인 · 셰이더 캐시)을 처음부터 읽는다.
        _queuedCommand.clear();
        if ( _pDevice != nullptr )
            _pDevice->setRenderThreadFlush( nullptr, nullptr, std::thread::id{} );
        _pDevice             = nullptr;
        _pFrameRenderer      = nullptr;
        _pOffscreenRenderers = nullptr;
        _bContextBound       = false;
        SW_LOG_TRACE_ID( "RenderThread.Stopped", "Stopped" );
    }

    void RenderThread::submit( RenderFramePacket& packet )
    {
        if ( _pDevice == nullptr )
        {
            SW_LOG_WARNING_ONCE_ID( "RenderThread.SubmitNoBoundDevice", "submit() with no bound device — packet dropped." );
            return;
        }

        // 런타임에 gv_useRenderThread 가 바뀌면 스레드 모드를 그 자리에서 바꾼다.
        const bool bShouldRunWorker = RenderThreadInternal::resolveWorker( gv_useRenderThread, _bConfiguredWorker != SW_FALSE );
        if ( _bRunning.load( std::memory_order_acquire ) != bShouldRunWorker )
        {
            IRHIDevice*              pSavedDevice             = _pDevice;
            FrameRenderer*           pSavedFrameRenderer      = _pFrameRenderer;
            OffscreenSceneRenderers* pSavedOffscreenRenderers = _pOffscreenRenderers;

            if ( bShouldRunWorker )
            {
                if ( _bContextBound )
                {
                    RenderThreadInternal::unbindGraphicsContext( _pDevice );
                    _bContextBound = false;
                }
                if ( start( pSavedDevice, pSavedFrameRenderer, pSavedOffscreenRenderers ) == false )
                {
                    // 거절한 요청을 되돌린다 — 남겨 두면 프레임마다 다시 켜려다 같은 오류를 낸다. 이번 프레임은 아래 인라인 제출로 간다.
                    GlobalVariableInfo* const pVariable = engine::getSubsystem<GlobalVariableManager>().findVariableOf( gv_useRenderThread );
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
                if ( linkInline( pSavedDevice, pSavedFrameRenderer, pSavedOffscreenRenderers ) == false )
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

        uint32 currentHead = _head.load( std::memory_order_relaxed );
        uint32 nextHead    = ( currentHead + 1 ) % _s_kRingCapacity;

        {
            UniqueLock<mutex> lock{ _mutex };
            _cvProduce.wait( lock, [this, nextHead]() SW_REQUIRES_LOCK( _mutex )
            { return _stop.isStopRequested() || nextHead != _tail.load( std::memory_order_acquire ); } );

            if ( _stop.isStopRequested() )
                return;
        }
        // 끝날 때까지 다른 스레드가 해제하는 자원 핸들은 미뤄진다(`IRHIDevice::releaseHandle`. 이 프레임을 병렬로 기록하는 동안 테이블을 바꾸지 않게 한다).
        // 넘긴 수는 패킷이 렌더 스레드에 보이기(head) 전에 올린다 — 끝낸 수가 넘긴 수를 앞지르지 않게. 장치 호출이라 잠금 밖에서 한다(잠금은 잎 잠금, 결정 5-3).
        // 생산자는 이 스레드 하나라 놓은 사이에 슬롯이 다시 차지 않고(소비자는 tail 만 민다), 멈춤(`stop`)도 이 스레드가 부른다.
        _pDevice->notifyRenderFrameQueued();
        {
            ScopedLock<mutex> lock{ _mutex };
            // 맞바꾸기다. 호출하는 쪽은 이 슬롯에 있던 지난 패킷의 저장소를 받아 다음 프레임에 그대로 쓴다.
            std::swap( _arrRingBuffer[currentHead], packet );
            _head.store( nextHead, std::memory_order_release );
        }
        _cvConsume.notify_one();
    }

    void RenderThread::pollPacketsThunk( void* pContext )
    {
        static_cast<RenderThread*>( pContext )->pollPackets();
    }

    void RenderThread::pollPackets()
    {
        if ( _bRunning.load( std::memory_order_acquire ) == false || std::this_thread::get_id() == _thread.get_id() )
            return;
        UniqueLock<mutex> lock{ _mutex };
        _cvIdle.wait( lock, [this]() SW_REQUIRES_LOCK( _mutex )
        { return _stop.isStopRequested() || _tail.load( std::memory_order_acquire ) == _head.load( std::memory_order_acquire ); } );
    }

    void RenderThread::setPrepareHook( PrepareHookDelegate hook )
    {
        pollPackets(); // 받은 패킷이 이 훅을 다 부른 뒤에 바꾼다(헤더의 훅 세터 설명)
        const ScopedThreadRoleBorrow borrow{ _packetThread };
        _prepareHook = std::move( hook );
    }

    void RenderThread::setPresentHook( PresentHookDelegate hook )
    {
        pollPackets();
        const ScopedThreadRoleBorrow borrow{ _packetThread };
        _presentHook = std::move( hook );
    }

    void RenderThread::setPostPresentHook( PresentHookDelegate hook )
    {
        pollPackets();
        const ScopedThreadRoleBorrow borrow{ _packetThread };
        _postPresentHook = std::move( hook );
    }

    void RenderThread::setBeginFrameHook( BeginFrameHookDelegate hook )
    {
        pollPackets();
        const ScopedThreadRoleBorrow borrow{ _packetThread };
        _beginFrameHook = std::move( hook );
    }

    void RenderThread::waitIdle( RHIWaitIdleReason reason )
    {
        if ( _bRunning.load( std::memory_order_acquire ) == false )
            return;

        if ( std::this_thread::get_id() != _thread.get_id() )
        {
            UniqueLock<mutex> lock{ _mutex };
            _cvIdle.wait( lock, [this]() SW_REQUIRES_LOCK( _mutex )
            { return _stop.isStopRequested() || _tail.load( std::memory_order_acquire ) == _head.load( std::memory_order_acquire ); } );
        }

        if ( _pDevice != nullptr )
            _pDevice->waitIdle( reason );
    }

    void RenderThread::executeInline( RenderFramePacket& packet )
    {
        // 게임 스레드(워커 없음) 경로다. 이 프레임 동안 이 스레드가 그래픽스 컨텍스트를 가진다.
        // 못 잡으면 기록 단계가 다시 확인해 그 프레임을 기록하지 않는다(실패 로그는 디바이스가 남긴다).
        (void)ensureContextOnCurrentThread();
        executePacket( packet );
    }

    void RenderThread::threadMain()
    {
        const ScopedMemoryTag memoryScope{ kMemoryTag };
        // 이 스레드에서 스택이 넘쳐도 크래시 리포트가 남게 한다(ThreadCrashStack::initializeCurrentThread 설명 참고).
        ThreadCrashStack::initializeCurrentThread();
        ThreadName::setCurrentThreadName( "RenderThread" );
        _bContextBound = false;
        _packetThread.attachToCurrentThread(); // 이 스레드가 패킷을 실행한다 — 다른 스레드가 패킷 실행 역할로 들어오면 Debug 가 단언한다

        for ( ;; )
        {
            uint32                       currentTail = _tail.load( std::memory_order_relaxed );
            const RenderCommandDelegate* pCommand    = nullptr;
            {
                UniqueLock<mutex> lock{ _mutex };
                _cvConsume.wait( lock, [this, currentTail]() SW_REQUIRES_LOCK( _mutex )
                { return _stop.isStopRequested() || currentTail != _head.load( std::memory_order_acquire ) || _pPendingCommand != nullptr; } );
                // 명령은 받은 패킷을 모두 끝낸 뒤다 — 명령을 맡긴 게임 스레드가 그 앞에 낸 프레임이 먼저 그려진다.
                if ( _stop.isStopRequested() == false && currentTail == _head.load( std::memory_order_acquire ) )
                    pCommand = _pPendingCommand;
            }
            if ( pCommand != nullptr )
            {
                const bool bSucceeded = runCommand( *pCommand );
                {
                    ScopedLock<mutex> lock{ _mutex };
                    _bCommandSucceeded = bSucceeded;
                    _pPendingCommand   = nullptr;
                }
                _cvIdle.notify_all();
                continue;
            }

            if ( _stop.isStopRequested() && currentTail == _head.load( std::memory_order_acquire ) )
            {
                // 이 스레드가 태스크를 기다리며 받은 도우미 슬롯을 반환한다. 렌더 스레드는 백엔드 교체와 토글마다 새로 만들어진다.
                if ( engine::isEveryEngineSubsystemBound() )
                    engine::getSubsystem<TaskSubsystem>().releaseCurrentThreadHelperSlot();
                break;
            }

            // 링 슬롯에서 그대로 처리한다. 옮겨 오면 링 슬롯의 저장소가 비어 GT 가 다음에 다시 할당한다. 생산자는
            // tail 이 앞으로 갈 때까지 이 슬롯을 덮어쓰지 않는다.
            // 패킷을 실행하는 동안 이 스레드는 디스크를 만지지 않는다(단언) — 파일은 로드 워커 · IO 스레드 · 셰이더 캐시의 로드 스레드가 읽고 쓴다.
            {
                const DiskIOForbiddenScope forbidDiskIO;
                executePacket( _arrRingBuffer[currentTail] );
            }
            // 기록과 제출이 끝났다(병렬 기록 밖). 이 프레임까지 기다리던 핸들을 해제한다 — 뒤 패킷이 읽을 수 있는 것은 남는다.
            if ( _pDevice != nullptr )
                _pDevice->notifyRenderFrameRetired();

            {
                ScopedLock<mutex> lock{ _mutex };
                _tail.store( ( currentTail + 1 ) % _s_kRingCapacity, std::memory_order_release );
            }
            _cvProduce.notify_one();
            _cvIdle.notify_all();
        }
        {
            // 멈추는 중에 맡긴 명령은 실행하지 않는다 — 기다리는 쪽을 깨운다(실패로 돌아간다).
            ScopedLock<mutex> lock{ _mutex };
            _bCommandSucceeded = false;
            _pPendingCommand   = nullptr;
        }
        _cvIdle.notify_all();

        if ( _pDevice != nullptr )
        {
            RenderThreadInternal::unbindGraphicsContext( _pDevice );
            _bContextBound = false;
        }
        _packetThread.detach(); // 다음은 인라인 실행(부른 스레드) 또는 새 워커다
    }

    void RenderThread::executePacket( RenderFramePacket& packet )
    {
        _packetThread.assumeHeld();
        // 차분은 첫 줄에서 통째로 옮긴다 — 이 패킷을 그리지 않고 끝내는 길(시점 없음 · 컨텍스트 실패 · 그래프 준비 전)이 있어도 잃지 않는다(`RenderFramePacketDeltas`).
        // 글리프 업로드는 곧바로 거울에 옮기고(첫 프레임에 만든 글리프가 HUD 에서 빠졌던 결함), 사라진 씬 키는 렌더러를 내릴 수 있는 프레임(`drawScenePreviews`)이 꺼낸다.
        _pendingDeltas.appendFrom( packet._deltas );
        if ( _pFrameRenderer != nullptr )
            _pFrameRenderer->acceptCanvasAtlasUploads( _pendingDeltas );
        // 패킷 사진도 첫 줄에서 옮긴다 — 본문이 워커에 넘기지 못하고 끝나면(어느 출구든) 이 함수를 나갈 때 의무가 "쓰지 못함" 을 알린다.
        PacketScreenshotClaim screenshot = std::move( packet._screenshot );
        // 훅에 넘길 디바이스가 아예 없으면 할 수 있는 일이 없다.
        if ( _pDevice == nullptr )
            return;

        std::ignore = executeFrameBody( packet, screenshot );

        // 프레임 본문이 중간에 멈추더라도 postPresent 통지는 반드시 보낸다.
        // 에디터는 이 신호로 그리기 스냅샷의 "그리는 중" 상태를 풀고, present 훅까지 가지 못한 프레임이면 낸 스냅샷을 건너뛴 것으로 친다.
        // 빠뜨리면 UI 스레드가 다음 스냅샷을 쓰거나 내면서 끝없이 기다린다(`DrawSnapshotHandoff`).
        if ( _postPresentHook.isBound() )
            _postPresentHook( *_pDevice, packet );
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
            if ( _beginFrameHook.isBound() )
                _beginFrameHook( *_pDevice );
            _pDevice->beginFrame();
        }
        if ( _pFrameRenderer != nullptr && _pFrameRenderer->isReady() )
        {
            FrameRenderer::updateTextureUploads( _pDevice, packet._viewportHeight );
            _pFrameRenderer->executePacketWithoutDrawing( _pDevice, packet );
        }
        // 제출만 하고 Present 하지 않는다(수직 동기도 기다리지 않는다) — Present 간격으로 건너뛰는 프레임과 같은 길이다.
        _pDevice->endFrame( false, false );
        return false;
    }

    void RenderThread::releaseContextAfterJob()
    {
        if ( _bContextBound.load( std::memory_order_relaxed ) )
        {
            _pDevice->unbindGraphicsContext();
            _bContextBound = false;
        }
    }

    bool RenderThread::runCommand( const RenderCommandDelegate& command )
    {
        if ( _pDevice == nullptr || ensureContextOnCurrentThread() == false )
            return false;
        command( *_pDevice );
        releaseContextAfterJob();
        return true;
    }

    bool RenderThread::executeAndWait( const RenderCommandDelegate& command )
    {
        if ( _pDevice == nullptr )
        {
            SW_LOG_ERROR_ID( "RenderThread.ExecuteAndWaitNoBoundDevice", "executeAndWait() with no bound device - the render command is not run" );
            return false;
        }
        // 워커가 없으면 부른 스레드가 패킷을 실행하는 스레드다(`executeInline`). 렌더 스레드 자신이 부르면 기다릴 상대가 없다.
        if ( _bRunning.load( std::memory_order_acquire ) == false || std::this_thread::get_id() == _thread.get_id() )
            return runCommand( command );
        UniqueLock<mutex> lock{ _mutex };
        SW_ASSERT( _pPendingCommand == nullptr ); // 맡기는 쪽은 게임 스레드 하나이고 끝날 때까지 기다린다
        _pPendingCommand   = &command;
        _bCommandSucceeded = false;
        _cvConsume.notify_one();
        _cvIdle.wait( lock, [this]() SW_REQUIRES_LOCK( _mutex )
        { return _pPendingCommand == nullptr || _stop.isStopRequested(); } );
        if ( _pPendingCommand == &command )
        {
            // 렌더 스레드가 멈추는 중이라 집어 가지 않았다 — 맡긴 것을 거둔다(명령의 수명은 이 함수 안이다).
            _pPendingCommand = nullptr;
            lock.unlock();
            SW_LOG_ERROR_ID( "RenderThread.RenderThreadStoppedBefore", "The render thread stopped before running the render command" );
            return false;
        }
        return _bCommandSucceeded;
    }

    void RenderThread::enqueueCommand( RenderCommandDelegate command )
    {
        if ( command.isBound() == false )
            return;
        _queuedCommand.push( std::move( command ) );
    }

    void RenderThread::runQueuedCommands()
    {
        vector<RenderCommandDelegate> listCommand;
        if ( _queuedCommand.takeAll( listCommand ) == false )
            return;
        for ( const RenderCommandDelegate& command : listCommand )
        {
            command( *_pDevice );
        }
    }

    bool RenderThread::executeFrameBody( RenderFramePacket& packet, PacketScreenshotClaim& screenshot )
    {
        if ( packet._bValid == 0 )
            return false;
        // 그리지 않고 진행하는 프레임 — 사진 요청을 꺼내지 않고(다음에 그리는 프레임이 받는다) 기록 · Present 없이 상태만 받는다.
        if ( packet._drawMode == FrameDrawMode::SimulationOnly )
            return executeSimulationOnlyBody( packet );

        // 사진을 찍을 때만(시나리오 실행 · Present 요청 · 패킷이 실은 사진) Present 결과를 텍스처로 받아 둔다. 전체 화면 복사가 한 번 더 들어간다. 프레임마다 맞춘다.
        // 캡처를 읽는 쪽(아래 패킷 사진 · `writeRequestedScreenshot`)이 셋이라 켜는 판정도 여기 하나에서 셋을 다 본다 — 패킷 사진을 빼면 시나리오 깃발 없이 맡긴 사진(사진 모드)이 빈 캡처를 읽었다.
        takeScreenshotRequest();
        if ( IFrameCapture* const pCapture = findCapture() )
        {
            const bool bRequestedPresent = _requestedScreenshot._ticket != 0 && _requestedScreenshot._texture == nullptr;
            const bool bPacketScreenshot = screenshot.empty() == false;
            pCapture->setPresentEnabled( _bScenarioCaptureEnabled.load( std::memory_order_acquire ) || bRequestedPresent || bPacketScreenshot );
        }

        // 렌더 스레드 전체다. `GT.Packet.submit` 이 크면 GT 가 여기를 기다린다는 뜻이다.
        //
        // 무엇을 기다리는지는 아래 스코프들이 알려 준다. `RT.BeginFrame`(GPU 백프레셔),
        // `RT.ExecutePacket`(기록), `RT.PresentHook`(에디터 UI), `RT.Present`(제출)가 있다.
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
        IRHICommandContext* pFrameStream = _pDevice->getFrameStreamContext();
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
        _pDevice->setImmediateSubmit( bImmediateSubmit );
#if !defined( SW_SHIPPING )
        // 개발 강제 회전(`-gv_forceScreenRotation`). 바뀐 프레임에만 스왑체인을 다시 만든다 — 프레임을 열기 전이라 백버퍼를 쥔 기록이 없다(창 크기 바뀜과 같은 자리).
        _pDevice->setForcedSurfaceTransform( packet._settings._forcedSurfaceTransform );
#endif
        // HDR 백버퍼에 내는 길(UI RT 합성 · 인코딩)은 렌더러에 있다. 렌더러가 서지 않았으면(파이프라인 바꾸기 실패) 이 프레임을 열기 전에 장치를 SDR 로 내린다.
        // 게임 스레드도 같은 규칙으로 SDR 을 요청하지만(`EngineRenderer::applyDisplayOutput`) 그 요청은 링에 든 패킷 뒤에 오므로, 그 사이 프레임의 UI 가 HDR 백버퍼에 SDR 형식 PSO 로 그렸다.
        // 렌더러가 다시 서면 게임 스레드의 요청이 HDR 로 되돌린다. 열린 프레임이 없는 자리라 스왑체인을 다시 만들 수 있다(강제 회전과 같다).
        const bool bRendererNotReady = _pFrameRenderer != nullptr && _pFrameRenderer->isReady() == false;
        if ( bRendererNotReady && _pDevice->getBackBufferColorSpace() != RHIColorSpace::SRGBNonLinear )
            (void)_pDevice->setBackBufferColorSpace( RHIColorSpace::SRGBNonLinear, RHIDisplayMetadata{} );
        {
            // 여기가 GPU 백프레셔다. 백엔드의 `beginFrame` 은 이번 프레임이 쓸 커맨드
            // 얼로케이터와 프레임 리소스가 풀릴 때까지 펜스를 기다린다.
            SW_PROFILE_SCOPE( "RT.BeginFrame" );
            // 건 훅(개발 도구의 장치 손실 흉내 — 실제 TDR 이 막히는 펜스 대기 자리)을 부른다.
            if ( _beginFrameHook.isBound() )
                _beginFrameHook( *_pDevice );
            _pDevice->beginFrame();
        }
        // 텍스처 전송은 이번 프레임이 기록한 것보다 먼저 실행된다 — 게임 뷰를 지우는 기록보다도 앞에서, 렌더러(주 화면 · 미리보기) 수와 상관없이 한 번 낸다.
        if ( _pFrameRenderer != nullptr && _pFrameRenderer->isReady() )
            FrameRenderer::updateTextureUploads( _pDevice, packet._viewportHeight ); // 이번 패킷의 출력 높이 — 렌더러의 출력 크기는 그린 프레임에서만 갱신된다
        // 열지 못한 프레임(스왑체인 이미지를 얻지 못함 · 크기 0)은 기록해도 제출되지 않는다 — 그린 척하면 한 번뿐인 일(정점 풀 · 프로브 칠하기 · 층 굽기 · 쿠키)과 지난 깊이 ·
        // 노출 기록이 없는 그림을 있다고 믿는다. 그리지 않고 진행하는 프레임과 같은 길로 상태만 받고, 다음에 그리는 프레임이 시간 누적을 버린다.
        if ( _pDevice->isFrameStarted() == false )
        {
            if ( _pFrameRenderer != nullptr && _pFrameRenderer->isReady() )
                _pFrameRenderer->executePacketWithoutDrawing( _pDevice, packet );
            _pDevice->endFrame( false, false );
            RenderPresentCounter::addOne(); // 그리기 길로 프레임 끝까지 왔다 — 최소화한 동안도 시나리오(engine.windowpresent)가 이 수로 그 길을 지났음을 본다
            return false;                   // 이 게임 프레임의 그림은 없다 — 사진은 지난 그림을 대신 쓰지 않고 "쓰지 못함" 으로 끝난다(`executePacket`)
        }

        // 게임 뷰 렌더 타깃을 잡는다. 오프스크린도 프레임 스트림과 같은 스트림, 같은 제출이고, 순서는 큐 순서와
        // 아래 prepareTextureForShaderRead 의 배리어가 보장한다(별도 스트림이나 블로킹 제출을 두지 않는다).
        if ( bOffscreen )
            pFrameStream->clearRenderTargets( RHIRenderPassBeginInfo::color( packet._outputRenderTarget, RHIRenderPassLoadOp::Clear, packet._clearColor ) );

        // 그래프가 이 프레임을 실제로 그렸는가. 그리지 않은 프레임(렌더러 준비 전, 주 시점이 없는 패킷)은 백버퍼를 아무도 건드리지 않았다.
        bool bGraphDrew = false;
        if ( _pFrameRenderer != nullptr && _pFrameRenderer->isReady() )
        {
            // 그래프 실행 바깥의 준비 작업(업로드 큐 정리 등)도 여기에 포함된다. 안쪽의
            // `RT.Graph.executeParallel` 만으로는 그 차이가 테이블에서 사라진다.
            SW_PROFILE_SCOPE( "RT.ExecutePacket" );
            bGraphDrew = _pFrameRenderer->executePacket( _pDevice, packet );
        }

        // 에디터가 게임 뷰 텍스처를 샘플링한다. 읽기 상태로 바꾼다(열려 있는 렌더 패스도 여기서 닫힌다).
        if ( bOffscreen )
            pFrameStream->prepareTextureForShaderRead( packet._outputRenderTarget );

        drawScenePreviews( packet, pFrameStream, bGraphDrew );

        // UI 의 업로드는 백버퍼 패스를 열기 전에 한다 — 열린 패스 안의 복사는 Vulkan 이 패스를 닫아 그 뒤의 UI 드로우를 버린다.
        if ( _prepareHook.isBound() )
        {
            SW_PROFILE_SCOPE( "RT.PrepareHook" );
            const RHIUploadPhase phase{ *_pDevice };
            _prepareHook( phase, packet );
        }

        // UI(presentHook)는 백버퍼에 그린다. 그래프가 오프스크린이나 백버퍼 어디에 그렸든, 여기서 타깃을
        // 명시적으로 백버퍼로 되돌린다. 그래프가 백버퍼에 그린 경우도 있으므로 Load 여야 한다.
        // 미리 돌린 화면이면 이 패스에 그리는 쪽(presentHook — 에디터 ImGui)이 열린 패스의 대상에서 회전 · 크기를 읽어 돌린다(`IRHICommandContext::getOpenPassSurfaceRotation`).
        const bool bRendererReady = _pFrameRenderer != nullptr && _pFrameRenderer->isReady();
        // 화면 쓰기 앞의 한 자리에서 화면 대상과 그 PSO 를 지금 백버퍼에 맞춘다. 그리지 않은 프레임(기동 첫 프레임 포함)은 셋업을 건너뛰었고, 그린 프레임은 이미 맞아 할 일이 없다.
        if ( bRendererReady && pFrameStream != nullptr )
            _pFrameRenderer->prepareScreenOutput( *pFrameStream );
        const RHITextureHandle screenTarget = bRendererReady ? _pFrameRenderer->getScreenTarget() : kRHIBackBufferTexture;
        if ( pFrameStream != nullptr )
        {
            // 오프스크린 경로에서는 그래프가 게임 RT 에만 그렸으므로 백버퍼는 아직 아무도 건드리지 않았다.
            // 그래서 여기서 클리어한다. 백버퍼 경로에서는 그래프가 이미 그렸으므로 보존해야 한다.
            // 그래프가 그리지 않은 프레임도 백버퍼는 받은 그대로(Vulkan 은 레이아웃 UNDEFINED)라 Load 로 열 수 없다 — 클리어한다.
            const RHIRenderPassLoadOp loadOp = ( bOffscreen || bGraphDrew == false ) ? RHIRenderPassLoadOp::Clear : RHIRenderPassLoadOp::Load;
            pFrameStream->beginRenderPass( RHIRenderPassBeginInfo::color( screenTarget, loadOp, packet._clearColor ) );
        }

        if ( _presentHook.isBound() )
        {
            // 에디터 UI 가 이 훅으로 백버퍼에 그린다. 에디터를 켜면 이것이 프레임의 큰 비중을 차지한다.
            SW_PROFILE_SCOPE( "RT.PresentHook" );
            _presentHook( *_pDevice, packet );
        }
        // 위에서 연 백버퍼 패스를 연 쪽이 닫는다(남겨 두면 endFrame 이 닫지만 패스의 끝이 어디인지 여기서 보이게 둔다).
        if ( pFrameStream != nullptr )
            pFrameStream->endRenderPass();
        // 화면에 쓰는 일이 모두 끝났다 — HDR 출력이면 UI 를 합성해 인코딩한다(SDR 은 아무것도 하지 않는다).
        if ( pFrameStream != nullptr && bRendererReady )
            _pFrameRenderer->recordScreenOutput( *pFrameStream );
        // 회전 시험(`-gv_screenshotBackBuffer`)의 사진은 화면 출력이 돌린 스왑체인 이미지다. 표시 뒤에는 이미지가 버려져 여기서 사본을 뜬다(읽기는 아래 패킷 사진).
        // 캡처가 없는 구성(배포)은 사본을 뜨지 않고, 읽기가 사본 없음으로 알린다(`readPresentedBytes`).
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
            _pDevice->endFrame( _pDevice->isVSyncEnabled(), presentInterval != 0 && _presentFrameCounter == 0 );
            RenderPresentCounter::addOne(); // 감시 값 `Render.PresentedFrames` — 시나리오가 그린 프레임 수로 기다린다
        }
        // 외부 프로파일러(Tracy)의 렌더 스레드 프레임 경계다. 주 프레임(게임 스레드)과 주기가 달라 이름을 따로 둔다.
        IProfilerBackend* pProfilerBackend = ProfilerBackend::getActiveBackend();
        if ( pProfilerBackend != nullptr )
            pProfilerBackend->markFrame( "Render" );

        {
            // 드라이버의 GPU 메모리 사용량과 예산을 장부에 기록한다. 첫 프레임에도 묻는다. 보고가 "모름" 으로 시작하지 않게 하려는 것이다.
            // 프레임을 기록하는 이 스레드에서 묻는다(GL 은 컨텍스트를 잡고 묻는다. 다른 스레드면 이 프레임을 기다린다).
            const bool bRefreshBudget = ( _budgetFrameCounter % _s_kBudgetRefreshFrames ) == 0;
            ++_budgetFrameCounter;
            if ( bRefreshBudget )
            {
                SW_PROFILE_SCOPE( "RT.RefreshGPUMemoryBudget" );
                _pDevice->refreshGPUMemoryBudget();
            }
        }

        // 패킷이 실은 사진(`ScreenshotRequestQueueSubsystem::requestForNextPacket` — 자동화 `<Screenshot>` 등)이다. 이 패킷(그 게임 프레임)이 그린 이미지를 찍는다.
        // 대기 프레임 규칙은 적용하지 않는다(맡긴 쪽이 시점을 정했다).
        // 그 프레임의 화면은 지금만 있어 읽기는 여기서 하고, 파일 쓰기는 워커가 한다 - 기다리는 쪽(시나리오 `<Pass/>`)은 처리 수로 끝을 안다.
        // 예전에는 장마다 이 스레드(인라인 제출이면 게임 스레드)에서 써 다음 프레임이 그만큼 늦었다.
        if ( screenshot.empty() == false )
        {
            shared_ptr<RenderThreadInternal::ScreenshotFileWrite> pWrite = make_shared<RenderThreadInternal::ScreenshotFileWrite>();
            pWrite->_path                                                = screenshot.getPath();
            pWrite->_name                                                = screenshot.getPath().str();
            // 그래프가 그리지 않은 프레임의 캡처 텍스처에는 지난 프레임의 그림이 있다 — 이 프레임의 사진으로 쓰지 않는다(시나리오가 앞 씬의 그림을 통과로 봤을 자리).
            // 읽지 못하면 의무는 여기 남아 `executePacket` 을 나갈 때 "쓰지 못함" 으로 알린다.
            const bool bFrameDrawn = bGraphDrew && _pFrameRenderer != nullptr;
            if ( bFrameDrawn && readPresentedBytes( pWrite->_name, bBackBufferScreenshot, pWrite->_bytes, pWrite->_layout, pWrite->_format ) )
            {
                pWrite->_layout._pData    = nullptr;
                pWrite->_packetScreenshot = std::move( screenshot );
                engine::getSubsystem<TaskSubsystem>()
                    .emplaceTask( "PacketScreenshotWrite", SW_DELEGATE_FUNCTION( TaskArgsDelegate, RenderThreadInternal::runScreenshotFileWrite ), MakeTaskArgs( pWrite ) )
                    .submit();
            }
        }

        // 실행 중 요청(`requestScreenshot`: 개발 명령 screenshot, 에디터 버튼)을 처리한다.
        writeRequestedScreenshot( bGraphDrew );
        // 에디터 렌더 타깃 창의 CPU 읽기와 `gpu.inspect x y` 의 첨부 값 읽기(개발 도구 — 배포는 검사 셋이 없다). 스크린샷과 같은 위치라 endFrame 뒤, 이 프레임이 그린 내용이 들어 있다.
        IRenderDebugChecks* const pChecks = findDebugChecks();
        if ( pChecks != nullptr && _pDevice != nullptr )
            pChecks->serviceAfterFrameEnd( *_pDevice );

        return true;
    }

    void RenderThread::drawScenePreviews( RenderFramePacket& packet, IRHICommandContext* pFrameStream, bool bMainDrew )
    {
        // 씬마다 빠뜨린 배치 수를 이 프레임 것으로 다시 쓴다(캡처 준비 판정 `CaptureReadiness`). 주 화면이 그리지 않은 프레임은 줄이 없다 — 그려진 그림이 없으니 준비가 아니다(`CaptureReadiness::countPendingRenderJobs` 의 계약).
        array<ScenePendingJob, 1 + kMaxPreviewSceneView> arrPending{};
        uint32                                           pendingCount = 0;
        if ( bMainDrew )
            arrPending[pendingCount++] = ScenePendingJob{ SceneKey::makeActive(), _pFrameRenderer->getLastPendingPSOBatchCount() };
        // 볼륨 안개의 상태는 주 화면의 것만 올린다(미리보기 렌더러는 쓰지 않는다 — 에디터 창이 보이는 이유가 주 화면의 이유다).
        if ( bMainDrew )
        {
            FrameFog::publishMainVolumeState( _pFrameRenderer->getFogVolumeState() );
            RenderConvergenceSample::publish( _pFrameRenderer->getConvergenceSample() ); // 사진 앞 렌더 정착 조건(`RenderConvergence.cpp`)
        }

        // 미리보기 씬(에디터 툴 창)은 씬마다의 렌더러로 자기 타깃에 그린다(`OffscreenSceneRenderers` — 캡처와 같은 길). 사라진 씬의 렌더러는 그 씬과 함께 내린다.
        const bool bCanDrawPreviews = _pFrameRenderer != nullptr && _pFrameRenderer->isReady() && _pOffscreenRenderers != nullptr && pFrameStream != nullptr;
        if ( bCanDrawPreviews )
        {
            SW_PROFILE_SCOPE( "RT.ScenePreviews" );
            for ( uint32 previewIndex = 0; previewIndex < packet._scenePreviewCount && pendingCount < arrPending.size(); ++previewIndex )
            {
                RenderFramePacket&   preview   = *packet._listScenePreview[previewIndex];
                FrameRenderer* const pRenderer = _pOffscreenRenderers->execute( *_pFrameRenderer, _pDevice, preview, preview._clearColor );
                // 실패는 렌더러가 로그로 남기고 타깃은 클리어 색으로 남는다 — 기다려도 나아지지 않으니 남은 일로 세지 않는다
                arrPending[pendingCount++] = ScenePendingJob{ preview._sceneKey, pRenderer != nullptr ? pRenderer->getLastPendingPSOBatchCount() : 0u };
            }
            for ( const SceneKey sceneKey : _pendingDeltas._listRetiredSceneKey )
            {
                _pOffscreenRenderers->retire( sceneKey );
            }
            _pendingDeltas._listRetiredSceneKey.clear();
        }
        ScopedLock<mutex> lock{ _scenePendingMutex };
        _arrScenePending   = arrPending;
        _scenePendingCount = pendingCount;
    }

    bool RenderThread::findPendingMaterialPSOBatchCount( SceneKey sceneKey, uint32& outCount ) const
    {
        ScopedLock<mutex> lock{ _scenePendingMutex };
        for ( uint32 index = 0; index < _scenePendingCount; ++index )
        {
            if ( _arrScenePending[index]._sceneKey == sceneKey )
            {
                outCount = _arrScenePending[index]._pendingBatchCount;
                return true;
            }
        }
        return false;
    }

    bool RenderThread::readPresentedBytes( const string& path, bool bFromBackBuffer, vector<uint8>& outBytes, RHITextureMipSpan& outLayout, RHIFormat& outFormat )
    {
        outFormat                           = constant::render::kBackBufferFormat;
        const IFrameCapture* const pCapture = findCapture(); // 개발 도구가 없는 구성(배포 · 전용 서버)은 없다 — 아래 오류로 알린다
        if ( bFromBackBuffer )
        {
            if ( pCapture != nullptr && pCapture->readbackBackBuffer( outBytes, outLayout, outFormat ) )
                return true;
            SW_LOG_ERROR_ID( "Screenshot.NoBackBufferCopy", "Screenshot '%#': this frame has no swap chain image copy to read", path ); // 개발 변수 이름은 런타임 글에 적지 않는다(배포 바이너리 검사 NoTestVariables)
            return false;
        }
        if ( pCapture != nullptr && pCapture->readbackPresent( outBytes, outLayout ) )
            return true;
        SW_LOG_ERROR_ID( "Screenshot.NoPresentCapture", "Screenshot '%#': this frame has no Present capture to read", path );
        return false;
    }

    uint32 RenderThread::requestScreenshot( const AbsolutePath& filePath, RHITextureHandle sourceTexture, RHIFormat sourceFormat )
    {
        ScreenshotRequestQueueSubsystem* const pMailbox = RenderThreadInternal::findMailbox();
        if ( pMailbox == nullptr )
        {
            SW_LOG_ERROR_ID( "RenderThread.ScreenshotNotRequestedHost", "Screenshot '%#' was not requested - this host has no screenshot mailbox (no renderer)", filePath.str() );
            return 0;
        }
        return pMailbox->requestFile( filePath, sourceTexture, sourceFormat );
    }

    ScreenshotTicketState RenderThread::findScreenshotResult( uint32 ticket )
    {
        const ScreenshotRequestQueueSubsystem* const pMailbox = RenderThreadInternal::findMailbox();
        return pMailbox != nullptr ? pMailbox->findResult( ticket ) : ScreenshotTicketState::Unknown;
    }

    uint32 RenderThread::requestScreenshotPNGBytes( string_view requestName, RHITextureHandle sourceTexture, RHIFormat sourceFormat )
    {
        ScreenshotRequestQueueSubsystem* const pMailbox = RenderThreadInternal::findMailbox();
        if ( pMailbox == nullptr )
        {
            SW_LOG_ERROR_ID( "RenderThread.ScreenshotBytesNotRequestedHost", "Screenshot byte request '%#' was not requested - this host has no screenshot mailbox (no renderer)", requestName );
            return 0;
        }
        return pMailbox->requestPNGBytes( requestName, sourceTexture, sourceFormat );
    }

    bool RenderThread::takeScreenshotPNGBytes( uint32 ticket, vector<uint8>& outPNGBytes )
    {
        ScreenshotRequestQueueSubsystem* const pMailbox = RenderThreadInternal::findMailbox();
        return pMailbox != nullptr && pMailbox->takePNGBytes( ticket, outPNGBytes ); // 우편함이 없으면 받은 사진이 없다
    }

    void RenderThread::takeScreenshotRequest()
    {
        // 앞 요청을 워커가 쓰는 중이면 꺼내지 않는다 - 표의 결과가 요청 순서대로 나오게(끝 차단 `hasUnfinishedRequest` 가 받은 수와 처리 수를 견준다).
        if ( _requestedScreenshot._ticket != 0 || _pRequestedScreenshotWritesInFlight->load() > 0 )
            return;
        ScreenshotRequestQueueSubsystem* const pMailbox = RenderThreadInternal::findMailbox();
        ScreenshotRequest                      request;
        if ( pMailbox == nullptr || pMailbox->take( request ) == false )
            return;
        _requestedScreenshot = std::move( request );
        // 렌더 타깃은 이번 프레임에 그려지므로 기다리지 않는다. Present 캡처는 켠 뒤 한 프레임을 더 그린다.
        _requestedScreenshotWaitFrames = _requestedScreenshot._texture == nullptr ? RenderThreadInternal::kPresentCaptureWaitFrames : 0;
    }

    void RenderThread::writeRequestedScreenshot( bool bGraphDrew )
    {
        if ( _requestedScreenshot._ticket == 0 || _pFrameRenderer == nullptr )
            return;
        if ( _requestedScreenshotWaitFrames > 0 )
        {
            --_requestedScreenshotWaitFrames;
            return;
        }

        // 그 프레임의 그림은 지금만 있어 GPU 읽기는 여기(디바이스 스레드)서 하고, 풀기 · 인코딩 · 쓰기는 워커가 한다(패킷 사진과 같다).
        // 예전에는 장마다 이 스레드에서 써 다음 프레임이 PNG 인코딩만큼 늦었다. 끝 알림(`reportCompleted`)은 워커가 다 쓴 뒤 한다.
        const ScreenshotRequest request                              = std::move( _requestedScreenshot );
        _requestedScreenshot                                         = ScreenshotRequest{};
        shared_ptr<RenderThreadInternal::ScreenshotFileWrite> pWrite = make_shared<RenderThreadInternal::ScreenshotFileWrite>();
        pWrite->_path                                                = request._path;
        pWrite->_name                                                = request._name;
        pWrite->_pMailbox                                            = RenderThreadInternal::findMailbox();
        pWrite->_pInFlight                                           = _pRequestedScreenshotWritesInFlight;
        pWrite->_ticket                                              = request._ticket;
        pWrite->_output                                              = request._output;
        pWrite->_format                                              = request._format;
        const IFrameCapture* const pCapture                          = findCapture();                                                                                                                           // 없으면(배포 · 전용 서버) 렌더 타깃 사진도 "쓰지 못함" 으로 끝난다
        const bool                 bRead                             = request._texture == nullptr ? bGraphDrew && readPresentedBytes( request._name, false, pWrite->_bytes, pWrite->_layout, pWrite->_format ) // 그리지 않은 프레임의 캡처는 지난 그림이다
                                                                                                   : pCapture != nullptr && pCapture->readbackTexture( request._texture, pWrite->_bytes, pWrite->_layout );
        pWrite->_layout._pData                                       = nullptr;
        if ( bRead )
        {
            (void)_pRequestedScreenshotWritesInFlight->fetch_add( 1 ); // 제출 전에 센다 - 다음 프레임의 `takeScreenshotRequest` 가 쓰는 중임을 놓치지 않는다
            engine::getSubsystem<TaskSubsystem>()
                .emplaceTask( "RequestedScreenshotWrite", SW_DELEGATE_FUNCTION( TaskArgsDelegate, RenderThreadInternal::runScreenshotFileWrite ), MakeTaskArgs( pWrite ) )
                .submit();
            return;
        }
        SW_LOG_WARNING_ID( "Screenshot.NotWritten", "Screenshot was not written: %#", pWrite->_name.c_str() );
        if ( pWrite->_pMailbox == nullptr )
            return; // 우편함이 먼저 내려갔으면 알릴 곳이 없다
        if ( pWrite->_output == ScreenshotOutput::PNGBytes )
            pWrite->_pMailbox->reportCompletedPNGBytes( pWrite->_ticket, false, {} );
        else
            pWrite->_pMailbox->reportCompleted( pWrite->_ticket, false );
    }

    void RenderThread::discardPendingRenderTargetRead()
    {
        if ( IRenderDebugChecks* const pChecks = findDebugChecks() )
            pChecks->discardRenderTargetRead();
    }

    IRenderDebugChecks* RenderThread::findDebugChecks() const
    {
        return _pFrameRenderer != nullptr ? _pFrameRenderer->findDebugChecks() : nullptr;
    }

    IFrameCapture* RenderThread::findCapture() const
    {
        return _pFrameRenderer != nullptr ? _pFrameRenderer->findCapture() : nullptr;
    }

    bool RenderThread::ensureContextOnCurrentThread()
    {
        if ( _pDevice == nullptr )
            return false;
        if ( _bContextBound.load( std::memory_order_relaxed ) )
            return true;

        // 실패 로그는 디바이스가 남긴다(가진 스레드와 시간까지 포함한다). 같은 실패를 두 줄로 남기지 않는다.
        // 컨텍스트가 스레드에 묶이지 않는 디바이스(DX12, Vulkan)는 붙일 것이 없어 바로 붙은 것으로 본다.
        if ( _pDevice->bindGraphicsContext() == false )
            return false;
        _bContextBound = true;
        return true;
    }
} // namespace sw
