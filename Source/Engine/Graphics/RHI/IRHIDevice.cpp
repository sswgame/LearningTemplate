#include "pch.h"

#include "Engine/Graphics/RHI/IRHIDevice.h"

#include "Core/Base/BuildConfig.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Log/LogOnce.h"
#include "Core/Process/Process.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Config/EngineConfig.h"
#include "Engine/CoreSubsystems/EngineDevArguments.h"
#include "Engine/Graphics/Debug/GPUBreadcrumbs.h"
#include "Engine/Graphics/RHI/Backend/RHIBindlessRegistry.h"
#include "Engine/Graphics/RHI/Backend/RHIRetireList.h"
#include "Engine/Graphics/RHI/ConstantBufferPagePool.h"
#include "Engine/Graphics/RHI/Diagnostics/IBindlessIndexValidator.h"
#include "Engine/Graphics/RHI/Diagnostics/RHIComputeBindingLog.h"
#include "Engine/Graphics/RHI/Diagnostics/RHIContractValidator.h"
#include "Engine/Graphics/RHI/Diagnostics/RHIDrawDiagnostics.h"
#include "Engine/Graphics/RHI/Diagnostics/RHIMemoryTracker.h"
#include "Engine/Graphics/RHI/IRHICommandContext.h"
#include "Engine/Graphics/RHI/IRHICommandList.h"
#include "Engine/Graphics/RHI/IRHISwapChain.h"
#include "Engine/Graphics/RHI/RHIBackendInfo.h"
#include "Engine/Graphics/RHI/RHIDeviceDesc.h"
#include "Engine/Graphics/RHI/RHIDiagnosticSwitches.h"
#include "Engine/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/Graphics/RHI/RHIRenderResource.h"
#include "Engine/Graphics/RHI/RHISwapChainDesc.h"
#include "Engine/Graphics/RHI/Transfer/RHITransferSerials.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Window/IRenderSurface.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    /** @brief 미룬 해제 줄의 칸 종류입니다. 부르는 쪽은 핸들 형식으로 `IRHIDevice::releaseHandle` 오버로드를 고르고, 줄은 packed 값과 이 종류를 든다. */
    enum class RHIHandleKind : uint8
    {
        BindlessResource = 0, ///< `registerBindlessBufferSRV` 가 돌려준 인덱스이며 `unregisterBindlessResource` 로 해제한다.
        BindlessTexture,      ///< `registerBindlessTexture` 가 돌려준 인덱스이며 `unregisterBindlessTexture` 로 해제한다.
        Buffer,               ///< `RHIBufferHandle`
        Texture,              ///< `RHITextureHandle`
        PipelineState,        ///< `RHIPipelineStateHandle`
        TransientHeap         ///< `RHITransientHeapHandle`
    };

    /**
     * @brief 핸들 하나를 그 종류의 백엔드 파괴 함수로 내립니다.
     * @details 백엔드가 "산 핸들이 아니었다" 고 하면 같은 핸들을 두 번 놓았거나(또는 다른 장치의 핸들) — 검사 구성에서 단언한다. 핸들 표의 세대가 있어 두 번째 해제가
     *          다른 자원을 놓지는 않지만, 그 자리는 소유가 둘로 갈린 결함이다(언리얼 `FRHIResource` 의 참조 수 0 아래 해제 검사와 같은 자리).
     */
    void IRHIDevice::releaseNow( RHIHandleKind kind, uint64 packed )
    {
        requireRegistryMutableNow( "releaseHandle" );
        bool bLive = true;
        switch ( kind )
        {
            case RHIHandleKind::BindlessResource:
            {
                unregisterBindlessResource( RHIBufferSRVIndex{ packed } );
                return;
            }
            case RHIHandleKind::BindlessTexture:
            {
                unregisterBindlessTexture( RHITextureSRVIndex{ packed } );
                return;
            }
            case RHIHandleKind::Buffer:
            {
                _pContractValidator->removeBuffer( RHIBufferHandle{ packed } );
                RHIReleasedResource released;
                bLive = destroyBufferNative( RHIBufferHandle{ packed }, released );
                removeBufferKind( RHIBufferHandle{ packed } );
                if ( bLive )
                    retireResource( std::move( released ), RHIMemoryKey::makeBuffer( RHIBufferHandle{ packed } ) );
                break;
            }
            case RHIHandleKind::Texture:
            {
                _pContractValidator->removeTexture( RHITextureHandle{ packed } );
                RHIReleasedResource released;
                bLive = destroyTextureNative( RHITextureHandle{ packed }, released );
                removeUploadedTexture( RHITextureHandle{ packed } );
                if ( bLive )
                    retireResource( std::move( released ), RHIMemoryKey::makeTexture( RHITextureHandle{ packed } ) );
                break;
            }
            case RHIHandleKind::PipelineState:
            {
                RHIReleasedResource released;
                bLive = destroyPipelineStateNative( RHIPipelineStateHandle{ packed }, released );
                if ( bLive )
                    enqueueGPURelease( std::move( released._release ) );
                removePipelineShaderInfo( RHIPipelineStateHandle{ packed } );
                break;
            }
            case RHIHandleKind::TransientHeap:
            {
                bLive = destroyTransientHeapNative( RHITransientHeapHandle{ packed } );
                break;
            }
        }
        SW_ASSERT( bLive && "RHI handle released twice (or it belongs to another device)" );
    }
} // namespace sw

namespace sw
{
    /** @brief 렌더 스레드가 프레임을 끝낼 때까지 미룬 핸들 반환입니다(`IRHIDevice::releaseHandle`). */
    struct RHIDeferredHandleQueue
    {
        struct Entry
        {
            uint64        _handle{ 0 }; ///< packed 값(종류는 `_kind`) — 줄 안에서만 형식을 지운다
            RHIHandleKind _kind{ RHIHandleKind::BindlessResource };
        };

        mutable mutex        _mutex;
        RHIRetireList<Entry> _listHandle;           ///< `_mutex` 아래. 키 = 렌더 스레드에 넘긴 프레임 번호(1부터) — 이 프레임이 끝나야 내린다
        atomic<uint64>       _queuedFrameCount;     ///< 렌더 스레드에 넘긴 프레임 수(누적)
        atomic<uint64>       _retiredFrameCount;    ///< 렌더 스레드가 끝낸 프레임 수(누적, 넘긴 수를 넘지 않는다)
        DevCounter           _gpuIdleWaitCount;     ///< `waitIdle` 이 GPU 를 통째로 기다린 횟수(누적, `getGPUIdleWaitCount`)
        DevCounter           _copyQueueSubmitCount; ///< 업로드를 복사 큐에 낸 횟수(누적, `getCopyQueueSubmitCount`)

        RHIDeferredHandleQueue()
            : _mutex{}
            , _listHandle{}
            , _queuedFrameCount{ 0 }
            , _retiredFrameCount{ 0 }
            , _gpuIdleWaitCount{}
            , _copyQueueSubmitCount{}
        {
        }
    };
} // namespace sw

namespace sw
{
    /** @brief 예약했고 렌더 스레드가 아직 살리지 않은 텍스처 번호와 그 번호가 처음 가리킬 텍스처입니다(`IRHIDevice::reserveBindlessTexture`). */
    struct RHIBindlessReservationQueue
    {
        struct Entry
        {
            RHITextureSRVIndex _index{ kInvalidDescriptorIndex };
            RHITextureHandle   _placeholder{ 0 };
        };

        mutex         _mutex;
        vector<Entry> _listEntry;   ///< `_mutex` 아래
        vector<Entry> _listScratch; ///< 렌더 스레드가 꺼내 살리는 임시 목록(`_mutex` 밖에서 쓴다 — 살리기가 장치를 부른다)
    };
} // namespace sw

namespace sw
{
    RHITextureSRVIndex IRHIDevice::reserveBindlessTexture( RHITextureHandle placeholder )
    {
        if ( placeholder == nullptr )
            return kInvalidDescriptorIndex;
        const RHITextureSRVIndex index = reserveBindlessTextureIndex();
        if ( index == kInvalidDescriptorIndex )
            return kInvalidDescriptorIndex;
        ScopedLock<mutex> lock{ _pBindlessReservationQueue->_mutex };
        _pBindlessReservationQueue->_listEntry.push_back( RHIBindlessReservationQueue::Entry{ index, placeholder } );
        return index;
    }

    void IRHIDevice::activateReservedBindlessTextures()
    {
        RHIBindlessReservationQueue& queue = *_pBindlessReservationQueue;
        {
            ScopedLock<mutex> lock{ queue._mutex };
            if ( queue._listEntry.empty() )
                return;
            queue._listScratch.swap( queue._listEntry );
        }
        for ( const RHIBindlessReservationQueue::Entry& entry : queue._listScratch )
        {
            if ( activateReservedBindlessTexture( entry._index, entry._placeholder ) )
                continue;
            // 자리 텍스처(로드 중 · 누락 체커)는 기동이 올려 둔다 — 못 살리면 결함이다. 번호는 산 칸이 아니라 해제가 놓지 못하므로 그 번호를 쥔 쪽은 빈 번호를 그린다.
            SW_LOG_ERROR_ID( "RHI.ReservedBindlessActivateFailed", "%#: the reserved bindless index %# could not point at texture %#", getBackendName(), entry._index.getValue(), entry._placeholder.getPacked() );
        }
        queue._listScratch.clear();
    }

    RHICapabilities IRHIDevice::getCapabilities() const
    {
        return RHIAvailability::getStaticCapabilities( getBackendType() ); // 정적 테이블 — 런타임에 갈리는 능력은 백엔드가 override 한다
    }

    namespace
    {
        struct IRHIDeviceInternal
        {
            /** @brief 비동기 컴퓨트 큐가 없는 백엔드에 그 큐를 부른 호출 쪽 결함을 한 번 알립니다. 세 입구(목록 만들기 · 제출 · 기다리기)가 같은 결함이라 알림도 한 번이다. */
            static void reportAsyncComputeUnsupported( const utf8* pBackendName )
            {
                SW_LOG_ERROR_ONCE_ID( "RHI.AsyncComputeUnsupported", "%# has no async compute queue (_bAsyncCompute is false) - the caller must check the capability", pBackendName );
            }
        };
    } // namespace

    // 비동기 컴퓨트 큐가 없는 백엔드(능력 `_bAsyncCompute` 가 거짓)의 길이다. 부르는 쪽이 능력을 먼저 물으므로 여기 오면 호출 쪽 결함이다 — 그래픽스 큐로 대신 내지 않는다.
    unique_ptr<IRHICommandList> IRHIDevice::createAsyncComputeCommandList()
    {
        IRHIDeviceInternal::reportAsyncComputeUnsupported( getBackendName() );
        return nullptr;
    }

    RHIQueueSyncPoint IRHIDevice::submitAsyncComputeInternal( [[maybe_unused]] IRHICommandList* pCmdList )
    {
        IRHIDeviceInternal::reportAsyncComputeUnsupported( getBackendName() );
        return RHIQueueSyncPoint{};
    }

    void IRHIDevice::waitForAsyncCompute( [[maybe_unused]] RHIQueueSyncPoint point )
    {
        IRHIDeviceInternal::reportAsyncComputeUnsupported( getBackendName() );
    }

    void IRHIDevice::reportBarrierDuringRecording( [[maybe_unused]] const utf8* pWhat ) const
    {
        // 배포가 아닌 구성에서 늘 켠다(시작 선택이 아니다) — 병렬 기록 밖은 relaxed 읽기 하나, 안에서도 앞 8 번 뒤에는 relaxed 읽기 둘이라 값싸다.
#if defined( SW_DO_CHECKS )
        if ( _bParallelRecording.load( std::memory_order_relaxed ) == false )
            return;
        // 다 쓴 뒤에는 공유 카운터에 쓰지 않는다 — 기록 워커가 배리어마다 같은 캐시 줄을 고쳐 쓰지 않게 한다.
        if ( _parallelBarrierReportCount.load( std::memory_order_relaxed ) >= 8 )
            return;

        // 진단이다. 병렬 구간의 배리어는 둘 중 하나다: (1) 패스가 쓰기로 선언한 자원의 패스 안 왕복(`RenderGraphPassContext::transition`) — 쓰기 선언은
        // 그래프가 레벨 안 독점으로 가르므로 같은 레벨의 다른 리스트가 그 자원을 만지지 않아 맞다. (2) 렌더 패스 · 블릿이 대상 상태를 스스로 옮기는 것 · 선언이 빠진 자원 —
        // 이것은 안전하지 않다: 추적 상태는 자원마다 값 하나이고 기록 시점의 비교 교환(RHITrackedState)은 "배리어를 낼 쪽 하나" 만 정한다. 같은 레벨의 리스트는 정한
        // 순서로 실행되는데 기록 순서는 워커 경합이라, 뒤 리스트가 먼저 기록하며 전이를 가져가면 앞 리스트는 배리어 없이 먼저 실행된다(틀린 상태 — 둘의 상태가 다르면
        // DX12 장치 제거). RHI 는 어느 쪽인지 가를 수 없어 멈추지 않고 이름을 남긴다 — 여기 뜨는 이름이 (2) 라면 그 자원을 패스 선언에 넣는다.
        if ( _parallelBarrierReportCount.fetch_add( 1, std::memory_order_relaxed ) >= 8 )
            return;
        SW_LOG_TRACE_ID( "RHI.IssuedBarrierDuringParallel", "%# issued a barrier during parallel recording - safe only for a resource the pass declared as written "
                                                            "(an in-pass round trip). For an undeclared resource it is a race: the tracked state is one value per resource, "
                                                            "so a later list recorded first can take the transition and the earlier list runs without it. Declare the resource.",
                         pWhat );
#endif
    }

    void IRHIDevice::requireRegistryMutableNow( const utf8* pWhat ) const
    {
        if ( _bParallelRecording.load( std::memory_order_relaxed ) == false )
            return;
        // 로그만 남기면 프레임마다 쏟아지는 다른 줄에 묻힌다. 이건 "언젠가 GPU 가 쓰레기 디스크립터를 읽는다" 는 뜻이라 그 자리에서 멈춘다.
        reportFatalError( "%# tries to change the resource table during parallel pass recording. Creation/registration/release must finish in the graph setup phase "
                          "(a resize during recording leaves the descriptor references held by draws dangling and the GPU dies with a PageFault) - "
                          "release it through IRHIDevice::releaseHandle (see setParallelRecording)",
                          pWhat );
    }

    void IRHIDevice::beginFrame()
    {
        assumeRenderThreadRole(); // 프레임 진행 상태는 렌더 스레드의 것이다 — 다른 스레드의 그리기는 `RenderThread::executeAndWait` 로 넘긴다
        ++_frameNumber;
        _bFrameOpen.store( true, std::memory_order_release );
        // 넘친 몫만 남긴다 — 큰 업로드 하나가 든 프레임 뒤에는 그만큼 미룰 수 있는 업로드가 쉰다(평균이 예산을 넘지 않는다).
        uint64 uploadBytes = _uploadBytesThisFrame.load( std::memory_order_relaxed );
        while ( _uploadBytesThisFrame.compare_exchange_weak( uploadBytes, uploadBytes > _uploadBudgetBytesPerFrame ? uploadBytes - _uploadBudgetBytesPerFrame : 0, std::memory_order_relaxed,
                                                             std::memory_order_relaxed ) == false )
        {
        }
        activateReservedBindlessTextures(); // 예약한 번호를 그려지기 전에 살린다(R-6)
        reportResourceCounts();
        beginFrameInternal();
        _pContractValidator->beginFrame( isFrameStarted() );
        // 렌더 스레드 밖에서 낸 버퍼 갱신을 이 프레임의 어떤 기록(텍스처 전송 · 준비 · 그래프 · 포크)보다 먼저 기록한다. 비우는 곳은 여기 하나다.
        flushQueuedBufferUploads();
    }

    void IRHIDevice::endFrame( bool vsync, bool bPresent )
    {
        assumeRenderThreadRole();
        if ( IRHICommandContext* const pFrameStream = getFrameStreamContext() )
            pFrameStream->endRenderPass();
        endFrameInternal( vsync, bPresent );
        _pContractValidator->endFrame();
        _bFrameOpen.store( false, std::memory_order_release );
    }

    IRHIDevice::BufferUploadRoute IRHIDevice::routeBufferUpload( RHIBufferHandle buffer, const utf8* pWhat )
    {
        const std::thread::id self = std::this_thread::get_id();
        // 렌더 스레드가 떠 있을 때만 "밖" 이 있다. 렌더 스레드가 없는 실행은 부른 스레드가 그 역할이다(`releaseHandle` 과 같은 판정).
        const bool bRenderThreadUp = _pfnRenderThreadFlush.load( std::memory_order_acquire ) != nullptr;
        if ( bRenderThreadUp && self != _renderThreadID.load( std::memory_order_relaxed ) )
            return BufferUploadRoute::Queue;
        if ( self == _passRecordingThreadID.load( std::memory_order_relaxed ) )
        {
            SW_LOG_ERROR_ID( "RHI.UploadDuringPassRecording", "%# of buffer %# on the thread that records the render graph - the copy would run before the pass lists already recorded, "
                                                              "against the states they transitioned. Nothing was written. Upload before the graph (a prepare step)",
                             pWhat, buffer.getPacked() );
            return BufferUploadRoute::Reject;
        }
        _pContractValidator->recordBufferUpload( buffer, pWhat );
        // 프레임 스트림은 렌더 스레드의 것이다. 렌더 스레드가 없는 실행에서는 부른 스레드가 스트림을 기록하는 스레드인지 모르므로 만지지 않는다(백엔드가 닫는다).
        IRHICommandContext* const pFrameStream = bRenderThreadUp ? getFrameStreamContext() : nullptr;
        if ( pFrameStream != nullptr && pFrameStream->isRenderPassOpen() )
        {
            _drawDiagnostics.reportBufferUpdateInsideRenderPass( pWhat );
            pFrameStream->endRenderPass();
        }
        // 이어 그리려고 열어 둔 패스는 여기서 닫지 않는다. 복사를 프레임 스트림에 넣는 백엔드만 `endRenderPassForCopy` 로 닫고, DX11 · GL 의 즉시 갱신은 묶음을 잇는다.
        return BufferUploadRoute::Record;
    }

    bool IRHIDevice::acceptTextureUpload( RHITextureHandle texture, bool bRewrite, const utf8* pWhat )
    {
        if ( bRewrite )
        {
            const std::thread::id self = std::this_thread::get_id();
            // 렌더 스레드가 없는 실행은 부른 스레드가 그 역할이다(`routeBufferUpload` 와 같은 판정).
            const bool bRenderThreadUp = _pfnRenderThreadFlush.load( std::memory_order_acquire ) != nullptr;
            if ( bRenderThreadUp && self != _renderThreadID.load( std::memory_order_relaxed ) )
            {
                SW_LOG_ERROR_ID( "RHI.TextureRewriteOffRenderThread", "%# of texture %# from a thread other than the render thread - the texture already has content a frame can read, and the transfer has no order "
                                                                      "against that frame. Nothing was written. Queue the update for the render thread (TextureCache::requestRegionUpdate)",
                                 pWhat, texture.getPacked() );
                return false;
            }
            if ( self == _passRecordingThreadID.load( std::memory_order_relaxed ) )
            {
                SW_LOG_ERROR_ID( "RHI.UploadDuringPassRecording", "%# of texture %# on the thread that records the render graph - the transfer would run before the pass lists already recorded. "
                                                                  "Nothing was written. Upload before the graph (a prepare step)",
                                 pWhat, texture.getPacked() );
                return false;
            }
        }
        _pContractValidator->recordTextureUpload( texture, pWhat );
        return true;
    }

    bool IRHIDevice::acceptTextureReadback( RHITextureHandle texture, const utf8* pWhat )
    {
        if ( _pContractValidator->hasRecordedTextureUse( texture ) == false )
            return true;
        SW_LOG_ERROR_ID( "RHI.TextureReadbackAfterFrameUse", "%# of texture %# after this frame recorded a transition or a render pass of it - the copy would run before those commands and read the previous "
                                                             "content. Nothing was read. Read back after endFrame",
                         pWhat, texture.getPacked() );
        return false;
    }

    void IRHIDevice::requireFrameSegment( bool bOpened, const utf8* pBackend )
    {
        if ( bOpened == false )
            reportFatalError( "%#: could not open the next frame segment (out of memory or device lost) - a frame is never dropped halfway", pBackend );
    }

    void IRHIDevice::retireResource( RHIReleasedResource released, const RHIMemoryKey& key )
    {
        const bool bTransferPending = released._transferSerial != 0 && _transferSerials.isComplete( released._transferSerial ) == false;
        if ( bTransferPending == false )
        {
            _releaseQueue.enqueueResource( std::move( released._release ), key, _frameFenceRing.getRecordingSerial() );
            return;
        }
        // 전송과 프레임이 같은 큐라 다음 프레임 펜스도 앞서 낸 전송을 덮지만, 해제가 그 큐 공유에 기대지 않게 전송 완료를 직접 본다.
        // 해제(델리게이트 64 B)와 키는 델리게이트 인라인 버퍼를 넘어 공유 칸 하나에 둔다(전송이 끝나지 않은 채 놓는 드문 길). 한 번만 불리므로 든 해제를 옮겨 넘긴다.
        struct PendingTransferRelease
        {
            RHIResourceReleaseDelegate _release;
            RHIMemoryKey               _key;
        };
        const shared_ptr<PendingTransferRelease> pPending = make_shared<PendingTransferRelease>( PendingTransferRelease{ std::move( released._release ), key } );
        _transferReleaseQueue.enqueueGPURelease( SW_DELEGATE_LAMBDA( RHIResourceReleaseDelegate, [this, pPending]()
        { _releaseQueue.enqueueResource( std::move( pPending->_release ), pPending->_key, _frameFenceRing.getRecordingSerial() ); } ),
                                                 released._transferSerial );
    }

    void IRHIDevice::waitForGPUIdle()
    {
        const bool bIdle = waitIdleInternal();
        // 전송을 기다리던 해제가 먼저 프레임 해제 큐로 넘어가야 아래에서 함께 놓인다(전송 큐에는 통지가 없다).
        if ( bIdle )
        {
            _transferReleaseQueue.releaseAllCompleted();
            _releaseQueue.releaseAllCompleted();
        }
        else
        {
            abandonReleases();
        }
    }

    void IRHIDevice::abandonReleases()
    {
        _transferReleaseQueue.abandonAll();
        _releaseQueue.abandonAll();
    }

    void IRHIDevice::waitIdle( RHIWaitIdleReason reason )
    {
        SW_LOG_TRACE_ID( "RHI.WaitIdle", "waitIdle (%#)", getEnumName( reason ) );
        // 렌더 스레드가 떠 있으면 그 스레드만 이 장치로 기록 · 제출한다. 다른 스레드가 장치 대기(펜스 Signal · 해제 큐 비우기)를 끼워 넣으려면
        // 렌더 스레드가 받은 일을 먼저 모두 끝내야 한다. 렌더 스레드 자신이 부르면 기다릴 것이 없다.
        flushRenderThread();
        // 렌더 스레드가 받은 일을 다 끝냈다 — 그 사이 미룬 핸들을 지금 내린다(GPU 대기 전에 넣어야 같은 대기가 해제 큐까지 비운다).
        flushDeferredHandleReleases();
        _pDeferredHandleQueue->_gpuIdleWaitCount.add();
        waitForGPUIdle();
        // 렌더 스레드가 쉬고 GPU 가 비었다 — 레코드 포인터를 쥔 기록이 없으니 놓은 칸을 모두 돌려받는다. 프레임을 열지 않는 도구(굽기 · 쿠킹)는 이 길로만 칸이 돌아온다.
        // 열린 프레임 안의 대기는 풀지 않는다. 그 프레임이 기록했지만 아직 내지 않은 드로우가 놓은 상수 버퍼 구간을 읽으므로, 그 프레임의 완료를 기다린다.
        if ( _bFrameOpen.load( std::memory_order_acquire ) == false )
            _frameFenceRing.markIdleWait();
    }

    void IRHIDevice::flushRenderThread()
    {
        const RenderThreadFlushFunction pfnFlush = _pfnRenderThreadFlush.load( std::memory_order_acquire );
        if ( pfnFlush != nullptr && std::this_thread::get_id() != _renderThreadID.load( std::memory_order_relaxed ) )
            pfnFlush( _pRenderThreadFlushContext.load( std::memory_order_relaxed ) );
    }

    void IRHIDevice::releaseSurface()
    {
        waitIdle( RHIWaitIdleReason::WindowSwapChain );
        ScopedThreadRoleBorrow borrow{ _renderThread }; // 스왑체인 생성 · 크기 변경 · 파괴와 같다 — 렌더 스레드가 쉬는 동안 이 스레드가 역할을 빌려 표면을 놓는다
        releaseSurfaceInternal();
    }

    bool IRHIDevice::restoreSurface()
    {
        waitIdle( RHIWaitIdleReason::WindowSwapChain );
        ScopedThreadRoleBorrow borrow{ _renderThread };
        return restoreSurfaceInternal();
    }

    const DevCounter& IRHIDevice::getGPUIdleWaitCount() const
    {
        return _pDeferredHandleQueue->_gpuIdleWaitCount;
    }

    const DevCounter& IRHIDevice::getCopyQueueSubmitCount() const
    {
        return _pDeferredHandleQueue->_copyQueueSubmitCount;
    }

    void IRHIDevice::recordCopyQueueSubmit()
    {
        _pDeferredHandleQueue->_copyQueueSubmitCount.add();
    }

    bool IRHIDevice::isDeviceLost() const
    {
        return _transferSerials.isLost();
    }

    void IRHIDevice::reportDeviceLost( const utf8* pCause )
    {
        RHITransferSerials& serials = _transferSerials; // 쓰기 접근자 — 표시 저장소는 백엔드가 든 멤버 하나다
        if ( serials.markLost() == false )
            return; // 이미 표시했다 — 보고는 처음 한 번
        SW_LOG_ERROR_ID( "RHI.DeviceLost", "%# device lost (%#) - later transfer submits are rejected and GPU waits stop", getBackendName(), pCause != nullptr ? pCause : "unknown" );
        uint32       arrBreadcrumb[GPUBreadcrumbs::kMaxReported]{};
        const uint32 breadcrumbCount = readLastBreadcrumbs( arrBreadcrumb, GPUBreadcrumbs::kMaxReported );
        GPUBreadcrumbs::reportDeviceLost( getBackendName(), arrBreadcrumb, breadcrumbCount );
        reportDeviceFaultInternal();
    }

    bool IRHIDevice::simulateDeviceLost( bool bHasDevice )
    {
        if ( bHasDevice == false )
            return false;
        SW_LOG_WARNING_ID( "RHI.SimulatedDeviceLost", "%# 장치를 요청대로 잃은 상태로 표시한다(rhi.removeDevice). 이 백엔드는 장치를 지울 수 없어 첫 손실 결과를 본 뒤와 같은 상태이고, 이후 전송 제출은 거절된다",
                           getBackendName() );
        reportDeviceLost( "rhi.removeDevice" ); // 이미 잃은 장치여도 같은 상태다
        return true;
    }

    void IRHIDevice::reportGPUWaitFailure( const utf8* pWhat, RHIFenceWaitResult result )
    {
        const utf8* const pWaitName = pWhat != nullptr ? pWhat : "GPU wait";
        if ( result == RHIFenceWaitResult::TimedOut )
        {
            // 마지막 조각에서도 백엔드가 장치 소실을 답하지 않았다. 드라이버가 멈춘 것으로 보고 잃은 장치와 같은 길로 보낸다(기다림을 이어 가면 렌더 스레드가 영원히 선다).
            SW_LOG_ERROR_ID( "RHI.GPUWaitTimedOut", "%#: '%#' did not complete within %# ms and the device still reports present - treating the GPU as hung", getBackendName(), pWaitName,
                             _gpuWaitTimeout.toMilliseconds() );
        }
        reportDeviceLost( pWaitName );
    }

    void IRHIDevice::reportCommandListDropped( const utf8* pReason ) const
    {
        SW_LOG_ERROR_ONCE_ID( "RHI.CommandListDropped", "%#: a closed command list was dropped without submitting (%#)", getBackendName(), pReason );
    }

    bool IRHIDevice::queryNativeHandles( RHIBackend expectedBackend, RHINativeHandles& inoutHandles ) const
    {
        // 핸들의 뜻은 백엔드마다 다르다 — 호출처가 캐스트할 백엔드가 아니면 한 칸도 쓰지 않는다.
        if ( getBackendType() != expectedBackend )
        {
            SW_LOG_ERROR_ID( "RHI.NativeQueryWrongBackend", "Native handle query rejected: the caller expects RHIBackend %#, the device is %#", static_cast<uint32>( expectedBackend ), getBackendName() );
            return false;
        }

        // 판 번호와 크기는 부르는 모듈이 컴파일될 때의 값이다. Engine 의 값과 다르면 두 쪽이 다른 구조체를 보고 있으므로 한 칸도 쓰지 않는다.
        const bool bSameLayout = ( inoutHandles._version == kRHINativeHandlesVersion ) && ( inoutHandles._byteSize == sizeof( RHINativeHandles ) );
        if ( bSameLayout == false )
        {
            SW_LOG_ERROR_ID( "RHI.NativeHandlesLayoutMismatch", "Native handle query rejected: the caller was built with RHINativeHandles v%# (%# bytes), the engine with v%# (%# bytes) - rebuild that module",
                             inoutHandles._version, inoutHandles._byteSize, kRHINativeHandlesVersion, static_cast<uint32>( sizeof( RHINativeHandles ) ) );
            return false;
        }

        RHINativeHandles handles{};
        handles._backend = getBackendType();
        if ( queryNativeHandlesInternal( handles ) == false )
            return false;
        inoutHandles = handles;
        return true;
    }

    void* IRHIDevice::tryGetNativeTexturePointer( RHIBackend expectedBackend, RHITextureHandle texture ) const
    {
        if ( getBackendType() != expectedBackend )
        {
            SW_LOG_ERROR_ID( "RHI.NativeQueryWrongBackend", "Native texture query rejected: the caller expects RHIBackend %#, the device is %#", static_cast<uint32>( expectedBackend ), getBackendName() );
            return nullptr;
        }
        return getNativeTexturePointer( texture );
    }

    bool IRHIDevice::queryNativeHandlesInternal( RHINativeHandles& outHandles ) const
    {
        outHandles._pDevice        = getNativeDevice();
        outHandles._pGraphicsQueue = getNativeCommandQueue();
        return outHandles._pDevice != nullptr;
    }

    bool IRHIDevice::withNativeContext( RHIBackend expectedBackend, const RHINativeContextVisitor& visitor ) const
    {
        SW_ASSERT( visitor.isBound() );
        if ( getBackendType() != expectedBackend )
        {
            SW_LOG_ERROR_ID( "RHI.NativeQueryWrongBackend", "Native context query rejected: the caller expects RHIBackend %#, the device is %#", static_cast<uint32>( expectedBackend ), getBackendName() );
            return false;
        }
        withNativeContextInternal( visitor );
        return true;
    }

    void IRHIDevice::withNativeContextInternal( const RHINativeContextVisitor& visitor ) const
    {
        visitor( getNativeContext() );
    }

    void IRHIDevice::refreshGPUMemoryBudget()
    {
        RHIMemoryBudget budget{};
        if ( queryGPUMemoryBudgetInternal( budget ) == false )
            budget = RHIMemoryBudget{};
        _memoryTracker->setDriverBudget( budget );
    }

    optional<vector<RHIMemoryHeapStats>> IRHIDevice::queryGPUMemoryHeaps() const
    {
        return nullopt;
    }

    void IRHIDevice::setRenderThreadFlush( RenderThreadFlushFunction pfnFlush, void* pContext, std::thread::id renderThreadID )
    {
        if ( pfnFlush != nullptr )
        {
            _pRenderThreadFlushContext.store( pContext, std::memory_order_relaxed );
            _renderThreadID.store( renderThreadID, std::memory_order_relaxed );
            _pfnRenderThreadFlush.store( pfnFlush, std::memory_order_release );
        }
        else
        {
            _pfnRenderThreadFlush.store( nullptr, std::memory_order_release );
            _pRenderThreadFlushContext.store( nullptr, std::memory_order_relaxed );
            _renderThreadID.store( std::thread::id{}, std::memory_order_relaxed );
        }
        // 렌더 스레드 역할의 소유자도 여기서 정한다(Debug 가 역할 진입에서 스레드를 확인한다). 풀면 다음에 들어오는 스레드(종료 · 인라인 실행)가 받는다.
        if ( pfnFlush != nullptr )
            _renderThread.attachToThread( renderThreadID );
        else
            _renderThread.detach();
        onRenderThreadRoleChanged( pfnFlush != nullptr ? renderThreadID : std::thread::id{} );
        // 렌더 스레드가 서거나 풀리는 자리다 — 든 프레임이 없으니 미룬 것을 내리고 셈을 맞춘다.
        _pDeferredHandleQueue->_retiredFrameCount.store( _pDeferredHandleQueue->_queuedFrameCount.load( std::memory_order_acquire ), std::memory_order_release );
        flushDeferredHandleReleases();
    }

    void IRHIDevice::releaseHandle( RHIBufferHandle buffer )
    {
        releaseHandleInternal( RHIHandleKind::Buffer, buffer.getPacked() );
    }

    void IRHIDevice::releaseHandle( RHITextureHandle texture )
    {
        releaseHandleInternal( RHIHandleKind::Texture, texture.getPacked() );
    }

    void IRHIDevice::releaseHandle( RHIPipelineStateHandle pso )
    {
        releaseHandleInternal( RHIHandleKind::PipelineState, pso.getPacked() );
    }

    void IRHIDevice::releaseHandle( RHITransientHeapHandle heap )
    {
        releaseHandleInternal( RHIHandleKind::TransientHeap, heap.getPacked() );
    }

    void IRHIDevice::releaseBindlessIndex( RHITextureSRVIndex index )
    {
        releaseHandleInternal( RHIHandleKind::BindlessTexture, index );
    }

    void IRHIDevice::releaseBindlessIndex( RHIBufferSRVIndex index )
    {
        releaseHandleInternal( RHIHandleKind::BindlessResource, index );
    }

    void IRHIDevice::releaseHandleInternal( RHIHandleKind kind, uint64 packed )
    {
        const bool bBindless = kind == RHIHandleKind::BindlessResource || kind == RHIHandleKind::BindlessTexture;
        if ( packed == 0 && bBindless == false )
            return;
        // 미루는 기준은 "지금 든 프레임" 이 아니라 "이 해제 전에 만든 패킷" 이다. 게임 스레드가 짓고 아직 넘기지 않은 패킷도 옛 인덱스를 값으로 들고 있다
        // (GPUScene 배치의 머티리얼 텍스처 SRV). 그래서 다음에 넘길 프레임(넘긴 수 + 1)이 끝난 뒤에 내린다 — 렌더 스레드가 쉬고 있어도 그렇다.
        const uint64 queuedFrameCount = _pDeferredHandleQueue->_queuedFrameCount.load( std::memory_order_acquire );
        const bool   bFrameInFlight   = queuedFrameCount != _pDeferredHandleQueue->_retiredFrameCount.load( std::memory_order_acquire );
        const bool   bRenderThreadUp  = _pfnRenderThreadFlush.load( std::memory_order_acquire ) != nullptr;
        const bool   bFrameMayRead    = bRenderThreadUp || bFrameInFlight;
        if ( bFrameMayRead && std::this_thread::get_id() != _renderThreadID.load( std::memory_order_relaxed ) )
        {
            ScopedLock<mutex> lock{ _pDeferredHandleQueue->_mutex };
            _pDeferredHandleQueue->_listHandle.push( RHIDeferredHandleQueue::Entry{ packed, kind }, queuedFrameCount + 1 );
            return;
        }
        if ( kind == RHIHandleKind::BindlessTexture )
            activateReservedBindlessTextures(); // 예약만 하고 아직 살리지 않은 번호일 수 있다 — 살려야 해제가 그 칸을 놓는다
        releaseNow( kind, packed );
    }

    void IRHIDevice::flushDeferredHandleReleases()
    {
        releaseRetiredHandles( std::numeric_limits<uint64>::max() );
    }

    void IRHIDevice::notifyRenderFrameQueued()
    {
        _pDeferredHandleQueue->_queuedFrameCount.fetch_add( 1, std::memory_order_acq_rel );
    }

    void IRHIDevice::notifyRenderFrameRetired()
    {
        // 끝낸 수는 넘긴 수를 넘지 않는다 — 렌더 스레드를 다시 세운 뒤(셈을 맞췄다) 앞 프레임의 통보가 늦게 오는 일.
        const uint64 queuedFrameCount = _pDeferredHandleQueue->_queuedFrameCount.load( std::memory_order_acquire );
        uint64       current          = _pDeferredHandleQueue->_retiredFrameCount.load( std::memory_order_acquire );
        while ( current < queuedFrameCount && _pDeferredHandleQueue->_retiredFrameCount.compare_exchange_weak( current, current + 1, std::memory_order_acq_rel ) == false )
        {
        }
        releaseRetiredHandles( _pDeferredHandleQueue->_retiredFrameCount.load( std::memory_order_acquire ) );
    }

    void IRHIDevice::releaseRetiredHandles( uint64 retiredFrameCount )
    {
        // 기한이 지난 것만 꺼낸다. 아직 끝나지 않은 프레임(또는 짓는 중인 패킷)이 읽을 수 있는 것은 남긴다.
        vector<RHIDeferredHandleQueue::Entry> listDue;
        {
            ScopedLock<mutex> lock{ _pDeferredHandleQueue->_mutex };
            _pDeferredHandleQueue->_listHandle.extractReady( retiredFrameCount, listDue );
        }
        if ( listDue.empty() == false )
            activateReservedBindlessTextures(); // 예약한 번호를 먼저 살린다 — 해제할 번호가 아직 살지 않았으면 놓지 못한다
        for ( const RHIDeferredHandleQueue::Entry& entry : listDue )
        {
            releaseNow( entry._kind, entry._handle );
        }
    }

    size_t IRHIDevice::getDeferredHandleCount() const
    {
        ScopedLock<mutex> lock{ _pDeferredHandleQueue->_mutex };
        return _pDeferredHandleQueue->_listHandle.size();
    }

    IRHIDevice::~IRHIDevice()
    {
        // shutdown 을 거치지 않고 사라지는 디바이스(초기화 실패 경로 등)를 위한 안전망이다. 이 시점에는 백엔드 자원이
        // 이미 없으므로 돌려줄 수 없다. 든 쪽이 핸들만 잊게 한다. 정상 경로는 아래 shutdown() 이다.
        RHIRenderResource::clearAllForDevice( this );
    }

    IRHIDevice::IRHIDevice( uint32 deviceGeneration )
        : _frameFenceRing{}
        , _transferSerials{ deviceGeneration }
        , _pSurface{ nullptr }
        , _pfnRenderThreadFlush{ nullptr }
        , _pRenderThreadFlushContext{ nullptr }
        , _renderThreadID{ std::thread::id{} }
        , _backBufferExtent{}
        , _bVSync{ SW_FALSE }
        , _bImmediateSubmit{ SW_FALSE }
        , _bSoftwareAdapter{ SW_FALSE }
        , _bShutDown{ SW_FALSE }
        , _bGPUBreadcrumbs{ SW_FALSE }
        , _bResourceFrontBound{ SW_FALSE }
        , _passRecordingThreadID{ std::thread::id{} }
        , _bParallelRecording{ false }
        , _parallelBarrierReportCount{ 0 }
        , _initResult{ RHIInitResult::NotStarted }
        , _memoryTracker{ make_unique<RHIMemoryTracker>() }
        , _releaseQueue{ *_memoryTracker }
        , _transferReleaseQueue{}
        , _pConstantBufferPagePool{ make_unique<ConstantBufferPagePool>( _frameFenceRing ) }
        , _pDeferredHandleQueue{ make_unique<RHIDeferredHandleQueue>() }
        , _pBindlessReservationQueue{ make_unique<RHIBindlessReservationQueue>() }
        , _pBufferStrideTable{ make_unique<RHIBufferStrideTable>() }
        , _pBindlessIndexValidatorSlot{ nullptr }
        , _pComputeBindingLog{ make_unique<RHIComputeBindingLog>() }
        , _pContractValidator{ make_unique<RHIContractValidator>() }
        , _initPhaseTimings{}
        , _drawDiagnostics{ *this }
    {
    }

    IBindlessIndexValidator* IRHIDevice::findBindlessIndexValidator() const
    {
        return _pBindlessIndexValidatorSlot != nullptr ? &_pBindlessIndexValidatorSlot->get() : nullptr;
    }

    bool IRHIDevice::initialize()
    {
        // 백엔드가 이유를 좁히지 않고 물러나면 결함일 수 있는 실패다. 환경 탓이면 백엔드가 initializeInternal 안에서 고쳐 적는다.
        _initResult = RHIInitResult::Failed;
        _bShutDown  = SW_FALSE;
        if ( _pSurface == nullptr )
            return false;

        // 정책 값은 EngineConfig 의 `_rhi` 하나다 — 장치를 만들 때 한 번 읽는 기동 값이라 실행 중에 바꾸는 개발 변수로 두지 않는다.
        const RHISettings& rhiConfig = engine::getSubsystem<EngineConfig>()._rhi;
        // 대기가 한 번도 없던 프로세스에서도 감시가 0 을 읽게 잠금 대기 구간 이름을 먼저 둔다(같은 이름이면 같은 슬롯이다. 배포는 재지 않아 이름만 남는다).
        engine::getSubsystem<FrameProfilerSubsystem>().registerScope( kBindlessLockWaitScope );

        // 요청 포맷은 모든 열거자를 나열한 switch 로 고른다. 범위 밖 값은 기본 포맷으로 대신하지 않고 멈춘다.
        RHIFormat requestedFormat = RHIFormat::Unknown;
        switch ( rhiConfig._backBufferFormat )
        {
            case RHIBackBufferFormat::RGBA8:
            {
                requestedFormat = constant::render::kBackBufferFormat;
                break;
            }
            case RHIBackBufferFormat::BGRA8:
            {
                requestedFormat = RHIFormat::B8G8R8A8_UNORM;
                break;
            }
        }
        if ( requestedFormat == RHIFormat::Unknown )
        {
            SW_LOG_ERROR_ID( "RHI.BackBufferFormatUnknown", "EngineConfig _rhi._backBufferFormat has no back buffer format for the value %# (RGBA8 or BGRA8)",
                             static_cast<uint32>( rhiConfig._backBufferFormat ) );
            return false;
        }

        if ( rhiConfig._gpuWaitTimeout <= Duration::zero() )
        {
            SW_LOG_ERROR_ID( "RHI.GPUWaitTimeoutMissing", "EngineConfig _rhi._gpuWaitTimeout must be > 0 - the device does not start" );
            return false;
        }
        _gpuWaitTimeout = rhiConfig._gpuWaitTimeout;

        RHIDeviceDesc     deviceDesc{};
        RHISwapChainDesc& swapChainDesc = deviceDesc._swapChain;
        swapChainDesc._pWindowHandle    = _pSurface->getSurfaceHandle();
        swapChainDesc._pWindowDisplay   = _pSurface->getSurfaceDisplay();
        swapChainDesc._surfaceKind      = _pSurface->getSurfaceKind();
        swapChainDesc._extent           = _pSurface->getSurfaceExtent();
        _backBufferExtent               = swapChainDesc._extent;
        swapChainDesc._sdrFormat        = requestedFormat;
        swapChainDesc._bVSync           = _bVSync;
        // 0 은 그대로 넘긴다 — 쓰는 백엔드가 오류로 거절한다(기본값으로 바꿔 주지 않는다).
        deviceDesc._stagingRingBytes           = static_cast<uint64>( rhiConfig._stagingRingMegabytes ) * constant::memory::kBytesPerMegabyte;
        deviceDesc._readbackRingBytes          = static_cast<uint64>( rhiConfig._readbackRingMegabytes ) * constant::memory::kBytesPerMegabyte;
        deviceDesc._directUploadMaxBytes       = static_cast<uint64>( rhiConfig._directUploadMaxKilobytes ) * constant::memory::kBytesPerKilobyte;
        deviceDesc._stagingSoloMaxBytes        = static_cast<uint64>( rhiConfig._stagingSingleMaxMegabytes ) * constant::memory::kBytesPerMegabyte;
        deviceDesc._uploadStagingBytes         = static_cast<uint64>( rhiConfig._uploadStagingMegabytes ) * constant::memory::kBytesPerMegabyte;
        deviceDesc._uploadStagingIdleFrames    = rhiConfig._uploadStagingIdleFrames;
        deviceDesc._pipelineCacheSaveInterval  = rhiConfig._pipelineCacheSaveInterval;
        deviceDesc._bGPUBasedValidation        = rhiConfig._bGPUBasedValidation;
        deviceDesc._bSynchronizationValidation = rhiConfig._bSynchronizationValidation;
        {
            // 검증 층 · DRED · GPU 브레드크럼은 장치를 만들기 전에만 걸 수 있어 여기서 한 번 정한다(설정 기본값, 시작 인자가 이긴다 — `resolveRHIDiagnosticSwitches`).
            const CommandLine*                    pCommandLine = engine::isEveryEngineSubsystemBound() ? &engine::getSubsystem<CommandLine>() : nullptr;
            const expected<RHIDiagnosticSwitches> switches     = resolveRHIDiagnosticSwitches( rhiConfig, pCommandLine, kCurrentRHIDiagnosticBuild );
            if ( switches.has_value() == false )
            {
                SW_LOG_ERROR_ID( "RHI.DiagnosticSwitchNotSet", "%# - add it to Config/Engine/EngineConfig.json", switches.error() );
                return false;
            }
            deviceDesc._bValidationLayer = switches->_bValidationLayer;
            deviceDesc._bDRED            = switches->_bDRED;
            _bGPUBreadcrumbs             = switches->_bGPUBreadcrumbs ? SW_TRUE : SW_FALSE;
            // 패스 표 쪽(`GPUBreadcrumbs::beginPass`)도 같은 기동 값을 본다. 서비스 범위가 없는 실행은 표가 없어 표지를 남기지 않는다.
            if ( GPUBreadcrumbLogSubsystem* const pLog = engine::findSubsystem<GPUBreadcrumbLogSubsystem>() )
                pLog->setEnabledAtDeviceCreation( switches->_bGPUBreadcrumbs );
            SW_LOG_INFO_ID( "RHI.DiagnosticSwitches",
                            "Graphics API validation layer: %#, DRED: %#, GPU breadcrumbs: %# (EngineConfig _rhi._validationLayer · _dred · _gpuBreadcrumbs, -rhi-validation · -rhi-dred · -rhi-breadcrumbs)",
                            deviceDesc._bValidationLayer ? "on" : "off", deviceDesc._bDRED ? "on" : "off", _bGPUBreadcrumbs ? "on" : "off" );
        }
        {
            string softwareEnv;
            bool   bSoftwareEnv = false;
            // 환경 변수도 명령줄과 같은 켬/끔 토큰만 받는다. 알 수 없는 값은(빈 값 포함) 끔으로 읽지 않고 멈춘다.
            if ( Process::tryReadEnvironment( "SW_RHI_SOFTWARE_ADAPTER", softwareEnv ) && StringUtil::tryParseBool( softwareEnv.c_str(), bSoftwareEnv ) == false )
            {
                SW_LOG_ERROR_ID( "RHI.SWRHISOFTWAREADAPTER", "SW_RHI_SOFTWARE_ADAPTER=\"%#\" is not a boolean (use 1, 0, true, false, yes, no, on or off)", softwareEnv.c_str() );
                return false;
            }
            deviceDesc._bSoftwareAdapter    = rhiConfig._bSoftwareAdapter || bSoftwareEnv;
            deviceDesc._bPreferMinimumPower = rhiConfig._bPreferMinimumPower;
        }
        _bSoftwareAdapter = SW_FALSE;
        if ( engine::isEveryEngineSubsystemBound() )
        {
            const CommandLine& commandLine = engine::getSubsystem<CommandLine>();
            bool               bCLIVSync{ false };
            if ( commandLine.getArgument( CommandLineArgument::VSYNC, bCLIVSync ) )
                swapChainDesc._bVSync = bCLIVSync;
            // 시나리오 재생은 시간을 프레임마다 고정해 흘리므로 모니터 주사율에 묶을 까닭이 없다 — 지켜보는 실행도 기계가 내는 만큼 빨리 돈다(언리얼 `-benchmark` · 유니티 배치 실행과 같다).
            // `-vsync` 를 적으면 그 값이 이긴다. 녹화(`-scenario-record`)는 사람이 실시간으로 하므로 그대로다.
            else if ( commandLine.isArgumentProvided( EngineDevArguments::kScenario ) )
                swapChainDesc._bVSync = false;
        }
        // 채택값을 디바이스에 되돌려 적는다. 프레젠트 경로(`RenderThread`)가 이것을 읽는다.
        _bVSync = swapChainDesc._bVSync;

        if ( rhiConfig._uploadMegabytesPerFrame == 0 )
        {
            SW_LOG_ERROR_ID( "RHI.UploadBudgetMissing", "EngineConfig _rhi._uploadMegabytesPerFrame must be > 0 - the device does not start" );
            return false;
        }
        _uploadBudgetBytesPerFrame = static_cast<uint64>( rhiConfig._uploadMegabytesPerFrame ) * constant::memory::kBytesPerMegabyte;
        _uploadBytesThisFrame.store( 0, std::memory_order_relaxed );

        _initPhaseTimings.begin();
        if ( initializeInternal( deviceDesc ) == false )
            return false;
        // 자원 공통 입구(버퍼 갱신 순서 · PSO)는 셰이더 형식 · 능력을 기동 때 한 번 받는다 — 백엔드 초기화가 끝나 런타임 능력(네이티브 bindless · 선택 스테이지)이 정해진 뒤다.
        bindResourceFront( getBackendType(), getCapabilities() );
        _initResult          = RHIInitResult::Succeeded;
        _sdrBackBufferFormat = getBackBufferFormat(); // 주 스왑체인은 SDR 로 선다 — UI 포맷의 첫 값
        // 기동 요약(`App.StartupPhasesHostScopeMs`)의 RHI 몫을 단계로 나눈 줄이다. 로그 중앙값을 시나리오 전체에서 모아 비교한다.
        SW_LOG_INFO_ID( "RHI.InitPhasesMs", "RHI %# init phases: %#", getBackendName(), _initPhaseTimings.describe().c_str() );
        if ( deviceDesc._bSoftwareAdapter )
        {
            // 요청대로 섰으면 알림이다(소프트웨어 렌더러 CI 묶음 `swrender` 가 일부러 켠다 — 호스트 스위트는 Warning 을 실패로 센다). 요청을 무시한 것만 경고다.
            if ( _bSoftwareAdapter )
                SW_LOG_INFO_ID( "RHI.RHIRunningSoftwareAdapter", "RHI %# is running on a software adapter (EngineConfig _rhi._bSoftwareAdapter) - timings are not representative", getBackendName() );
            else
                SW_LOG_WARNING_ID( "RHI.RHIIgnoredSoftwareAdapter", "RHI %# ignored the software adapter request (EngineConfig _rhi._bSoftwareAdapter) - it runs on the hardware adapter", getBackendName() );
        }
        // 요청과 채택이 다를 수 있다(Vulkan 서피스 협상). 백버퍼 PSO 는 채택값으로 만들어진다. 어느 쪽인지 로그로 남긴다.
        SW_LOG_INFO_ID( "RHI.BackBufferFormatRequested", "Back buffer format: requested %# -> adopted %# (getBackBufferFormat)",
                        static_cast<uint32>( swapChainDesc.getFormat() ), static_cast<uint32>( getBackBufferFormat() ) );
        return true;
    }

    void IRHIDevice::setVSync( bool bVSync )
    {
        if ( _bVSync == bVSync )
            return;
        _bVSync = bVSync;
        if ( _initResult == RHIInitResult::Succeeded ) // 기동 전에는 스왑체인이 없다 — `initialize` 가 이 값으로 만든다
            applyVSyncInternal();
    }

    IRHISwapChain* IRHIDevice::createSwapChain( const RHISwapChainDesc& desc )
    {
        waitIdle( RHIWaitIdleReason::WindowSwapChain );
        ScopedThreadRoleBorrow borrow{ _renderThread }; // 렌더 스레드가 쉬는 동안 프레임 진행 상태(스왑체인 목록 · 프레임 펜스)를 이 스레드가 빌려 만진다(resize 와 같다)
        IRHISwapChain* const   pSwapChain = createSwapChainInternal( desc );
        if ( pSwapChain == nullptr )
            SW_LOG_ERROR_ID( "RHI.SwapChainCreateFailed", "%# could not create a swap chain for window %# (%#x%#)", getBackendName(), desc._pWindowHandle, desc._extent._width, desc._extent._height );
        return pSwapChain;
    }

    void IRHIDevice::resizeSwapChain( IRHISwapChain& swapChain, RHILogicalExtent extent )
    {
        const bool bUnchanged = extent.isEmpty() || extent == swapChain.getLogicalExtent();
        if ( bUnchanged )
            return;
        waitIdle( RHIWaitIdleReason::WindowSwapChain );
        ScopedThreadRoleBorrow borrow{ _renderThread };
        resizeSwapChainInternal( swapChain, extent );
    }

    void IRHIDevice::destroySwapChain( IRHISwapChain* pSwapChain )
    {
        if ( pSwapChain == nullptr )
            return;
        waitIdle( RHIWaitIdleReason::WindowSwapChain );
        ScopedThreadRoleBorrow borrow{ _renderThread };
        destroySwapChainInternal( *pSwapChain );
    }

    bool IRHIDevice::setBackBufferColorSpace( RHIColorSpace colorSpace, const RHIDisplayMetadata& metadata )
    {
        // 같은 색 공간이면 스왑체인을 다시 만들지 않는다 — HDR10 은 마스터링 값(최대 휘도 · 종이 흰색)만 다시 알린다(GPU 를 비울 까닭이 없다).
        if ( colorSpace == getBackBufferColorSpace() )
        {
            if ( colorSpace != RHIColorSpace::HDR10ST2084 )
                return true;
            ScopedThreadRoleBorrow metadataBorrow{ _renderThread };
            if ( setDisplayMetadataInternal( metadata ) )
                return true;
            SW_LOG_ERROR_ID( "RHI.DisplayMetadataFailed", "%# could not report the HDR10 mastering values - the previous values stay", getBackendName() );
            return false;
        }
        if ( ( getCapabilities()._displayOutputSupport & makeColorSpaceBit( colorSpace ) ) == 0 )
        {
            SW_LOG_ERROR_ID( "RHI.ColorSpaceUnsupported", "%# cannot present color space %# on this monitor - resolve the display output against the capabilities first",
                             getBackendName(), getEnumName( colorSpace ) );
            return false;
        }
        waitIdle( RHIWaitIdleReason::DisplayOutput );
        ScopedThreadRoleBorrow borrow{ _renderThread }; // 렌더 스레드가 쉬는 동안 백버퍼 · 프레임 진행 상태를 이 스레드가 빌려 만진다(resize 와 같다)
        // SDR 을 떠나기 전에 UI 포맷(지금 채택한 SDR 백버퍼 포맷)을 적는다 — HDR 인 동안 UI PSO · UI RT 가 이 값으로 그린다.
        if ( getBackBufferColorSpace() == RHIColorSpace::SRGBNonLinear )
            _sdrBackBufferFormat = getBackBufferFormat();
        if ( setBackBufferColorSpaceInternal( colorSpace, metadata ) == false )
        {
            SW_LOG_ERROR_ID( "RHI.ColorSpaceChangeFailed", "%# could not switch the back buffer to %# - it stays %#", getBackendName(), getEnumName( colorSpace ),
                             getEnumName( getBackBufferColorSpace() ) );
            return false;
        }
        SW_LOG_INFO_ID( "RHI.BackBufferColorSpace", "Back buffer color space: %# (format %#)", getEnumName( getBackBufferColorSpace() ), getEnumName( getBackBufferFormat() ) );
        return true;
    }

    bool IRHIDevice::setBackBufferColorSpaceInternal( RHIColorSpace colorSpace, const RHIDisplayMetadata& /*metadata*/ )
    {
        return colorSpace == RHIColorSpace::SRGBNonLinear;
    }

    void IRHIDevice::resize( RHILogicalExtent extent )
    {
        // 백엔드가 이 크기를 읽어 이미지 크기를 구하므로 먼저 적고, 못 바꿨으면 옛 크기로 되돌려 렌더러가 버퍼와 다른 크기로 그리지 않게 한다.
        const RHILogicalExtent previous = _backBufferExtent;
        _backBufferExtent               = extent;
        if ( resizeInternal( extent ) == false )
            _backBufferExtent = previous;
    }

#if !defined( SW_SHIPPING )
    void IRHIDevice::setForcedSurfaceTransform( RHISurfaceTransform transform )
    {
        if ( transform == _forcedSurfaceTransformRequest )
            return;
        _forcedSurfaceTransformRequest = transform;
        // HDR 출력도 받는다. 그때 화면에 쓰는 마지막 그리기는 `FrameDisplayEncode` 의 인코딩이고, 그것이 같은 회전 판정(`findTargetTransform`)으로 돌린다.
        // 받지 않는 백엔드는 알림만 남긴다 — 같은 시나리오가 다섯 백엔드에서 돌고, 돌리지 않은 그림도 같은 사진이어야 한다.
        const bool bAccepted = supportsForcedSurfaceTransform();
        if ( bAccepted == false && transform != RHISurfaceTransform::Identity )
        {
            SW_LOG_INFO_ID( "RHI.ForcedSurfaceTransformUnsupported", "%# does not take the forced screen rotation %# (DX11 / DX12 / OpenGL only) - it stays unrotated",
                            getBackendName(), getEnumName( transform ) );
            transform = RHISurfaceTransform::Identity;
        }
        if ( transform == _forcedSurfaceTransform )
            return;
        const RHISurfaceTransform previous = _forcedSurfaceTransform;
        _forcedSurfaceTransform            = transform;
        // 이미지 크기는 백엔드가 `getSurfaceRotation().getPhysicalExtent()` 로 다시 구한다. 못 돌렸으면 회전을 되돌려 버퍼와 짝을 맞춘다.
        if ( resizeInternal( _backBufferExtent ) == false )
            _forcedSurfaceTransform = previous;
        SW_LOG_INFO_ID( "RHI.ForcedSurfaceTransform", "Forced screen rotation: %# (swap chain image %#x%#)", getEnumName( _forcedSurfaceTransform ), getSurfaceRotation().getPhysicalExtent()._width,
                        getSurfaceRotation().getPhysicalExtent()._height );
    }

    void IRHIDevice::setForcedHDROutput( const bool bForced )
    {
        if ( supportsForcedHDROutput() == false )
        {
            if ( bForced )
                SW_LOG_INFO_ID( "RHI.ForcedHDROutputUnsupported", "%# does not take the forced HDR output (DX11 / DX12 only) - the display output follows the monitor", getBackendName() );
            return;
        }
        setForcedHDROutputInternal( bForced );
        SW_LOG_INFO_ID( "RHI.ForcedHDROutput", "Forced HDR output: %# (the monitor's HDR support is not asked)", bForced ? "on" : "off" );
    }
#endif

    void IRHIDevice::reportResourceCounts() const
    {
        // 할당 수 지표(감사 R-4 측정 — 머티리얼 인스턴스 5000 씬의 전후 비교). 카운터는 프레임 합이라 프레임에 한 번 내면 그 프레임의 값이다.
        const RHIMemoryKindStats buffers = _memoryTracker->getStats( RHIMemoryKind::Buffer );
        SW_PROFILE_COUNT( "RT.RHI.liveBuffers", buffers._liveCount + buffers._unknownSizeCount ); // DX12 는 버퍼마다 커밋 자원 하나다
        SW_PROFILE_COUNT( "RT.RHI.constantBufferPages", _pConstantBufferPagePool->getOpenPageCount() );
#if !defined( SW_SHIPPING )
        // 공간별 산 번호 수와 최고 수다(디스크립터 배열 크기를 정할 근거). 언리얼 D3D12 bindless 힙의 할당 수 stat 자리다(기억에 의존한 비교).
        RHIBindlessSpaceOccupancy bindless{};
        collectBindlessOccupancy( bindless );
        SW_PROFILE_COUNT( "RT.Bindless.liveTextures", bindless._texture._live );
        SW_PROFILE_COUNT( "RT.Bindless.peakTextures", bindless._texture._peak );
        SW_PROFILE_COUNT( "RT.Bindless.liveBuffers", bindless._buffer._live );
        SW_PROFILE_COUNT( "RT.Bindless.peakBuffers", bindless._buffer._peak );
        SW_PROFILE_COUNT( "RT.Bindless.liveUAVs", bindless._uav._live );
        SW_PROFILE_COUNT( "RT.Bindless.peakUAVs", bindless._uav._peak );
#endif
    }

    void IRHIDevice::shutdown()
    {
        // 순서가 계약이다(헤더 참고). 백엔드는 이 순서를 다시 적지 않고 단계 훅만 채운다.
        // 끝난 종료 뒤(백엔드 소멸자가 다시 부른다)에 쌓인 해제는 이번 2 단계가 불러 주지만, 네이티브 자원은 이미 4 단계에서 사라졌다.
        if ( _bShutDown )
        {
            SW_LOG_ASSERT( getPendingReleaseCount() == 0, "%# GPU releases were queued after %# shut down - they run against destroyed native objects",
                           getPendingReleaseCount(), getBackendName() );
        }
        // 1 은 자원을 내리기 전에 알린다 — 언리얼 FRenderResource::ReleaseRHI 자리. 든 쪽이 해제 큐에 넘긴 자원은 2 가 GPU 를 기다린 뒤 비운다.
        RHIRenderResource::releaseAllForDevice( this );
        _pConstantBufferPagePool->releaseAllPages( *this ); // 구간을 든 쪽이 모두 놓은 뒤 — 남은 페이지는 없어야 하지만 새지 않게 돌려준다
        flushDeferredHandleReleases();
        waitForGPUIdle();
        SW_LOG_ASSERT( getPendingReleaseCount() == 0, "%# kept %# GPU releases after waiting for the GPU", getBackendName(), getPendingReleaseCount() );
        detachCommandRecordingInternal();
        shutdownInternal();
        // 3 · 4 단계가 넣은 해제는 부를 단계가 남지 않았다 — 네이티브 디바이스가 사라진 뒤 해제 큐의 소멸자에서 불린다.
        SW_LOG_ASSERT( getPendingReleaseCount() == 0, "%# queued %# GPU releases while shutting down - release them before the native device goes",
                       getBackendName(), getPendingReleaseCount() );
        _bShutDown = SW_TRUE;
    }
} // namespace sw
