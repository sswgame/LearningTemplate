#include "pch.h"

#include "Foundation/File/AsyncFileIOSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Concurrency/DiskIOForbiddenScope.h"
#include "Core/Concurrency/ThreadName.h"
#include "Core/Concurrency/thread.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PlatformFileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Process/Process.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/MonotonicClock.h"

#include "Foundation/Base/FoundationThreadAccess.h"
#include "Foundation/File/IAsyncFileIOBackend.h"
#include "Foundation/Reflection/EnumNameCache.h"

#include <thread>

namespace sw
{
    namespace
    {
        struct AsyncFileIOInternal
        {
            /** @brief 우선순위의 큐 슬롯 번호입니다. */
            static uint32 toQueueIndex( Priority priority )
            {
                const uint32 index = static_cast<uint32>( priority );
                return index < PriorityInfo::kCount ? index : static_cast<uint32>( Priority::Normal );
            }

            /** @brief 새 요청이 @p backend 를 깨우게 합니다. 백엔드를 띄우기(`start`) 전에 부른다. */
            static void bindWake( AsyncFileIOQueue& queue, IAsyncFileIOBackend& backend )
            {
                IAsyncFileIOBackend* const pBackend = &backend;
                queue.setWakeDelegate( SW_DELEGATE_LAMBDA( Delegate<void()>, [pBackend]()
                {
                    pBackend->wake();
                } ) );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    AsyncOpenFile::AsyncOpenFile( NativeFileHandle handle, uint64 baseOffset, uint64 size, string path )
        : _path{ std::move( path ) }
        , _size{ size }
        , _baseOffset{ baseOffset }
        , _handle{ handle }
        , _pBoundPort{ nullptr }
        , _pMemoryBytes{}
    {
    }

    AsyncOpenFile::AsyncOpenFile( shared_ptr<const vector<uint8>> pMemoryBytes, string path )
        : _path{ std::move( path ) }
        , _size{ pMemoryBytes->size() }
        , _baseOffset{ 0 }
        , _handle{ kInvalidNativeFileHandle }
        , _pBoundPort{ nullptr }
        , _pMemoryBytes{ std::move( pMemoryBytes ) }
    {
    }

    AsyncOpenFile::~AsyncOpenFile()
    {
        PlatformFileUtil::closeNativeFile( _handle );
    }

    AsyncReadRequest::AsyncReadRequest()
        : _path{}
        , _onOpen{}
        , _pFile{}
        , _onComplete{}
        , _result{}
        , _pQueue{ nullptr }
        , _offset{ 0 }
        , _size{ 0 }
        , _bytesDone{ 0 }
        , _state{ static_cast<uint8>( AsyncReadState::Queued ) }
        , _doneStatus{ static_cast<uint8>( AsyncIOStatus::Pending ) }
        , _bCancelRequested{ false }
        , _deliveryClaim{ 0 }
        , _priority{ Priority::Normal }
        , _memoryTag{ MemoryTag::Unknown }
        , _doneSignal{}
    {
    }
} // namespace sw

namespace sw
{
    AsyncFileHandle::AsyncFileHandle()
        : _pOpenFile{}
    {
    }

    AsyncFileHandle AsyncFileHandle::open( const DiskPath& filePath )
    {
        AsyncFileHandle handle;
        if ( filePath.empty() )
            return handle;

        SW_LOG_ASSERT( DiskIOForbiddenScope::isActive() == false, "Disk IO inside a section that forbids it (render thread packet): %#", filePath.str() );
        const NativeFileHandle nativeHandle = PlatformFileUtil::openNativeFileForRead( filePath );
        if ( nativeHandle == kInvalidNativeFileHandle )
            return handle;
        PlatformFileUtil::recordFileOpenedForRead( filePath, 0 ); // 핸들만 연다 - 바이트는 뒤의 위치 지정 읽기가 읽는다

        const int64 size = PlatformFileUtil::getNativeFileSize( nativeHandle );
        if ( size < 0 )
        {
            PlatformFileUtil::closeNativeFile( nativeHandle );
            return handle;
        }
        handle._pOpenFile = sw::make_shared<AsyncOpenFile>( nativeHandle, 0u, static_cast<uint64>( size ), filePath.str() );
        return handle;
    }

    AsyncFileHandle AsyncFileHandle::openNativeRange( NativeFileHandle nativeHandle, uint64 baseOffset, uint64 size, string_view path )
    {
        AsyncFileHandle handle;
        if ( nativeHandle == kInvalidNativeFileHandle )
            return handle;
        handle._pOpenFile = sw::make_shared<AsyncOpenFile>( nativeHandle, baseOffset, size, string( path ) );
        return handle;
    }

    AsyncFileHandle AsyncFileHandle::openMemory( shared_ptr<const vector<uint8>> pBytes, string_view path )
    {
        AsyncFileHandle handle;
        if ( pBytes != nullptr )
            handle._pOpenFile = sw::make_shared<AsyncOpenFile>( std::move( pBytes ), string( path ) );
        return handle;
    }

    bool AsyncFileHandle::isValid() const
    {
        return _pOpenFile != nullptr;
    }

    uint64 AsyncFileHandle::getSize() const
    {
        return _pOpenFile != nullptr ? _pOpenFile->_size : 0;
    }

    string_view AsyncFileHandle::getPath() const
    {
        if ( _pOpenFile == nullptr )
            return {};
        return _pOpenFile->_path;
    }

    bool AsyncFileHandle::readAt( uint64 offset, void* pDestination, size_t size ) const
    {
        if ( _pOpenFile == nullptr )
            return false;
        if ( size == 0 )
            return true;
        if ( pDestination == nullptr )
            return false;
        if ( _pOpenFile->_pMemoryBytes != nullptr )
        {
            const uint64 fileSize = _pOpenFile->_size;
            if ( offset > fileSize || size > fileSize - offset )
                return false;
            std::memcpy( pDestination, _pOpenFile->_pMemoryBytes->data() + offset, size );
            return true;
        }
        SW_LOG_ASSERT( DiskIOForbiddenScope::isActive() == false, "Disk IO inside a section that forbids it (render thread packet): %#", _pOpenFile->_path );
        size_t       readBytes{ 0 };
        const uint64 fileSize = _pOpenFile->_size;
        if ( offset > fileSize || size > fileSize - offset )
            return false; // 구간 파일은 OS 파일 끝이 아니라 구간 끝에서 멈춘다
        const bool bRead = PlatformFileUtil::readNativeFileAt( _pOpenFile->_handle, _pOpenFile->_baseOffset + offset, pDestination, size, readBytes );
        return bRead && readBytes == size;
    }

    void AsyncFileHandle::close()
    {
        _pOpenFile.reset();
    }
} // namespace sw

namespace sw
{
    AsyncReadHandle::AsyncReadHandle()
        : _pRequest{}
    {
    }

    AsyncReadHandle::AsyncReadHandle( shared_ptr<AsyncReadRequest> pRequest )
        : _pRequest{ std::move( pRequest ) }
    {
    }

    bool AsyncReadHandle::isDone() const
    {
        return _pRequest != nullptr && _pRequest->_state.load( std::memory_order_acquire ) == static_cast<uint8>( AsyncReadState::Done );
    }

    AsyncIOStatus AsyncReadHandle::getStatus() const
    {
        if ( _pRequest == nullptr )
            return AsyncIOStatus::Pending;
        return static_cast<AsyncIOStatus>( _pRequest->_doneStatus.load( std::memory_order_acquire ) );
    }

    bool AsyncReadHandle::cancel() const
    {
        if ( _pRequest == nullptr || _pRequest->_pQueue == nullptr )
            return false;
        return _pRequest->_pQueue->cancel( _pRequest );
    }

    void AsyncReadHandle::wait() const
    {
        (void)waitUntilDone( nullopt );
    }

    bool AsyncReadHandle::waitFor( Duration timeout ) const
    {
        return waitUntilDone( timeout );
    }

    bool AsyncReadHandle::waitUntilDone( optional<Duration> timeout ) const
    {
        if ( _pRequest == nullptr )
            return true;
        // 요청마다 제 신호에서 잠든다 — 큐의 잠금을 다투지 않고 다른 요청의 완료에 깨지 않는다(언리얼 `IAsyncReadRequest::WaitCompletion` 의 요청별 이벤트 자리).
        // 핸들은 큐에 넣은 뒤(`push`)나 바로 끝낸 뒤(`completeDetached`)에만 나가므로, 끝나지 않은 요청은 언젠가 `Done` 을 적고 이 신호를 울린다(`runDelivery` · `completeDetached`).
        FutexBroadcast& doneSignal = _pRequest->_doneSignal;
        const Stopwatch stopwatch{};
        while ( isDone() == false )
        {
            uint32 remainingMs{ 0 }; // OS 대기(`commitWait`)의 밀리초 칸. 0 은 끝없이
            if ( timeout.has_value() )
            {
                const Duration remaining = *timeout - stopwatch.getElapsed();
                if ( remaining <= Duration::zero() )
                    return false;
                // 1 ms 아래로 남은 것을 0(끝없이)으로 버리지 않게 1 이상으로, uint32 칸을 넘지 않게 자른다
                remainingMs = static_cast<uint32>( MathUtil::clamp<int64>( remaining.toMilliseconds(), 1, std::numeric_limits<uint32>::max() ) );
            }
            // 태스크로 낸 전달이 아직 돌지 않았으면 여기서 집어 실행한다 — 그 전달을 돌릴 워커가 바로 이 스레드일 수 있다(`claimDelivery`).
            // 풀 워커만 집는다 — 교착은 워커가 모두 막힐 때만 생기고, 다른 스레드의 콜백은 태스크 워커에서 돈다는 약속을 지킨다.
            const bool bWorkerHasDelivery = TaskSubsystem::isOnPoolWorkerThread() && _pRequest->_deliveryClaim.load( std::memory_order_acquire ) == 1;
            if ( bWorkerHasDelivery && _pRequest->_pQueue != nullptr )
            {
                _pRequest->_pQueue->claimDelivery( _pRequest );
                continue;
            }
            const uint32 epoch = doneSignal.prepareWait();
            if ( isDone() )
            {
                doneSignal.cancelWait();
                return true;
            }
            doneSignal.commitWait( epoch, remainingMs );
        }
        return true;
    }
} // namespace sw

namespace sw
{
    AsyncFileIOQueue::AsyncFileIOQueue( const AsyncFileIODesc& settings )
        : _mutex{}
        , _queueCv{}
        , _idleCv{}
        , _arrQueue{}
        , _wakeDelegate{}
        , _pTaskManager{ settings._pTaskManager }
        , _maxInFlightCount{ settings._maxInFlightCount > 0 ? settings._maxInFlightCount : 1 }
        , _inFlightCount{ 0 }
        , _outstandingCount{ 0 }
        , _bStopping{ false }
        , _stopStatus{ AsyncIOStatus::ShutDown }
        , _deliveryStage{ settings._pTaskManager != nullptr ? settings._pTaskManager->createStage( "AsyncIOComplete" ) : TaskStageHandle{} }
    {
    }

    AsyncIOStatus AsyncFileIOQueue::push( const shared_ptr<AsyncReadRequest>& pRequest )
    {
        {
            ScopedLock<mutex> lock{ _mutex };
            if ( _bStopping )
                return _stopStatus;
            pRequest->_pQueue = this;
            pRequest->_state.store( static_cast<uint8>( AsyncReadState::Queued ), std::memory_order_release );
            _arrQueue[AsyncFileIOInternal::toQueueIndex( pRequest->_priority )].push_back( pRequest );
            ++_outstandingCount;
        }
        _queueCv.notify_one(); // 요청 하나에 꺼낼 스레드 하나
        if ( _wakeDelegate->isBound() )
            _wakeDelegate.get()();
        return AsyncIOStatus::Pending;
    }

    void AsyncFileIOQueue::completeDetached( const shared_ptr<AsyncReadRequest>& pRequest, AsyncIOStatus status )
    {
        AsyncReadRequest& request = *pRequest;
        request._pQueue           = nullptr;
        request._result._status   = status;
        request._state.store( static_cast<uint8>( AsyncReadState::Delivering ), std::memory_order_release );
        {
            const ScopedMemoryTag memoryTag{ request._memoryTag };
            if ( request._onComplete.isBound() )
                request._onComplete( request._result );
            request._onComplete = {};
            request._onOpen     = {};
        }
        request._doneStatus.store( static_cast<uint8>( status ), std::memory_order_release );
        request._state.store( static_cast<uint8>( AsyncReadState::Done ), std::memory_order_release );
        request._doneSignal.notifyAll();
    }

    bool AsyncFileIOQueue::cancel( const shared_ptr<AsyncReadRequest>& pRequest )
    {
        {
            ScopedLock<mutex>    lock{ _mutex };
            const AsyncReadState state = static_cast<AsyncReadState>( pRequest->_state.load( std::memory_order_acquire ) );
            if ( state == AsyncReadState::InFlight )
            {
                pRequest->_bCancelRequested.store( true, std::memory_order_release );
                return true;
            }
            if ( state != AsyncReadState::Queued )
                return false;
            // 큐에서 빼지 않고 상태만 바꾼다 — 꺼내는 쪽(`popQueuedLocked` · `stop`)이 `Queued` 가 아닌 칸을 버린다. 잠금 안에서 큐를 훑어 지우면
            // 스트리밍이 몇 천 개를 한꺼번에 취소할 때 취소마다 큐 길이만큼 돌았다(언리얼 IoDispatcher 도 취소를 표시하고 꺼낼 때 거른다).
            pRequest->_state.store( static_cast<uint8>( AsyncReadState::Delivering ), std::memory_order_release );
        }

        // OS 에 넘기기 전에 뺐다 — 결과는 취소다. 콜백은 다른 완료와 같은 경로(태스크 워커)로 간다.
        pRequest->_result._status = AsyncIOStatus::Canceled;
        deliver( pRequest );
        return true;
    }

    shared_ptr<AsyncReadRequest> AsyncFileIOQueue::popQueuedLocked()
    {
        for ( uint32 index = PriorityInfo::kCount; index > 0; --index )
        {
            deque<shared_ptr<AsyncReadRequest>>& queue = _arrQueue[index - 1];
            while ( queue.empty() == false )
            {
                shared_ptr<AsyncReadRequest> pRequest = std::move( queue.front() );
                queue.pop_front();
                if ( pRequest->_state.load( std::memory_order_acquire ) != static_cast<uint8>( AsyncReadState::Queued ) )
                    continue; // 큐에 있는 동안 취소했다(`cancel`) — 그 전달은 취소가 이미 냈다
                pRequest->_state.store( static_cast<uint8>( AsyncReadState::InFlight ), std::memory_order_release );
                ++_inFlightCount;
                return pRequest;
            }
        }
        return nullptr;
    }

    shared_ptr<AsyncReadRequest> AsyncFileIOQueue::tryPop()
    {
        ScopedLock<mutex> lock{ _mutex };
        if ( _inFlightCount >= _maxInFlightCount )
            return nullptr;
        return popQueuedLocked();
    }

    shared_ptr<AsyncReadRequest> AsyncFileIOQueue::waitPop()
    {
        UniqueLock<mutex> lock{ _mutex };
        while ( true )
        {
            shared_ptr<AsyncReadRequest> pRequest = popQueuedLocked();
            if ( pRequest != nullptr )
                return pRequest;
            if ( _bStopping )
                return nullptr;
            _queueCv.wait( lock );
        }
    }

    AsyncIOStatus AsyncFileIOQueue::prepare( AsyncReadRequest& request ) const
    {
        if ( request._pFile == nullptr )
        {
            const AsyncFileHandle file = request._onOpen.isBound() ? request._onOpen() : AsyncFileHandle::open( request._path );
            request._onOpen            = {};
            if ( file.isValid() == false )
                return AsyncIOStatus::FileNotFound;
            request._pFile = file.getOpenFile();
        }

        // 구간은 정확해야 한다. 끝을 넘는 구간을 짧게 읽어 주면 부르는 쪽이 크기를 다시 측정해야 하고, 팩처럼 크기를 믿는 쪽이 틀린다.
        if ( ByteRange{ request._offset, request._size }.resolveSize( request._pFile->_size, request._size ) == false )
            return AsyncIOStatus::OutOfRange;

        // 버퍼는 요청한 쪽의 용도로 센다 — IO 스레드의 태그가 아니다.
        // 0 으로 채우지 않는다 — 곧 전부 읽어 덮고, 다 읽지 못하면(`OutOfRange` · 실패) `finish` 가 버퍼를 비운다(언리얼 IoStore 도 초기화하지 않은 버퍼에 읽는다).
        const ScopedMemoryTag memoryTag{ request._memoryTag };
        try
        {
            VectorUtil::resizeForOverwrite( request._result._bytes, static_cast<size_t>( request._size ) );
        }
        catch ( const std::bad_alloc& )
        {
            SW_LOG_ERROR_ID( "AsyncFileIOSubsystem.OutMemoryReservingBytes", "Out of memory reserving %# bytes to read '%#'", request._size, request._pFile->_path );
            return AsyncIOStatus::ReadFailed;
        }
        request._result._offset = request._offset;
        request._bytesDone      = 0;
        if ( request._pFile->_pMemoryBytes != nullptr )
        {
            // OS 에 넘길 것이 없다 — 여기서 옮겨 끝낸다(세 백엔드 모두 `Pending` 이 아니면 바로 `finish` 한다).
            if ( request._size != 0 )
                std::memcpy( request._result._bytes.data(), request._pFile->_pMemoryBytes->data() + request._offset, static_cast<size_t>( request._size ) );
            request._bytesDone = request._size;
            return AsyncIOStatus::Succeeded;
        }
        // 여기서부터 `_offset` 은 OS 파일 안 위치다 — 세 백엔드가 구간 파일(`openNativeRange`)을 몰라도 된다. 결과의 위치(`_result._offset`)는 위에서 파일 기준으로 적었다.
        request._offset += request._pFile->_baseOffset;
        return AsyncIOStatus::Pending;
    }

    void AsyncFileIOQueue::finish( const shared_ptr<AsyncReadRequest>& pRequest, AsyncIOStatus status )
    {
        AsyncReadRequest& request = *pRequest;
        // 취소 표시는 상태를 바꾸는 잠금 안에서 읽는다. 밖에서 읽으면 그 사이에 `cancel` 이 "진행 중" 을 보고 true 를 돌려준 요청이
        // 성공으로 끝난다.
        bool bCanceled{ false };
        {
            ScopedLock<mutex> lock{ _mutex };
            if ( _inFlightCount > 0 )
                --_inFlightCount;
            bCanceled = request._bCancelRequested.load( std::memory_order_acquire );
            request._state.store( static_cast<uint8>( AsyncReadState::Delivering ), std::memory_order_release );
        }
        if ( bCanceled )
            status = AsyncIOStatus::Canceled;
        if ( status != AsyncIOStatus::Succeeded )
            vector<uint8>{}.swap( request._result._bytes );
        request._result._status = status;
        // 다 쓴 파일은 여기서 놓는다 — 마지막 소유자면 콜백보다 먼저 닫혀, 콜백이 같은 파일을 다시 쓰거나 지워도 막지 않는다.
        request._pFile.reset();
        deliver( pRequest );
    }

    void AsyncFileIOQueue::deliver( const shared_ptr<AsyncReadRequest>& pRequest )
    {
        if ( _pTaskManager != nullptr )
        {
            // 캡처가 포인터 둘(24 바이트 안)이라 델리게이트가 힙을 쓰지 않는다.
            pRequest->_deliveryClaim.store( 1, std::memory_order_release ); // 기다리는 쪽이 집을 수 있다(`claimDelivery`)
            pRequest->_doneSignal.notifyAll();                              // 잠든 대기자를 깨워 집을 기회를 준다 — 그 대기자가 이 전달을 돌릴 워커 자신일 수 있다
            TaskHandle handle = _pTaskManager->emplaceTask(
                "AsyncIOComplete",
                SW_DELEGATE_LAMBDA( TaskDelegate, [this, pRequest]()
            {
                claimDelivery( pRequest );
            } ) );
            if ( handle.isValid() == false )
            {
                // 태스크를 낼 수 없다(태스크 매니저가 멈추는 중이거나 이미 멈췄다). 전달을 잃으면 요청이 영영 끝나지 않아 `waitIdle` 이 멈춘다 — 이 스레드에서 전달한다.
                claimDelivery( pRequest );
                return;
            }
            handle.setPriority( AsyncFileIOSubsystem::toTaskPriority( pRequest->_priority ) );
            _deliveryStage.addTask( handle ); // 제출 전에 넣는다(스테이지 계약). 스테이지는 생성자에서 만들어 두었다
            handle.submit();
            return;
        }
        runDelivery( pRequest );
    }

    void AsyncFileIOQueue::claimDelivery( const shared_ptr<AsyncReadRequest>& pRequest )
    {
        uint8 expected = 1;
        if ( pRequest->_deliveryClaim.compare_exchange_strong( expected, 2, std::memory_order_acq_rel ) )
            runDelivery( pRequest );
    }

    void AsyncFileIOQueue::runDelivery( const shared_ptr<AsyncReadRequest>& pRequest )
    {
        AsyncReadRequest& request = *pRequest;
        {
            const ScopedMemoryTag memoryTag{ request._memoryTag };
            if ( request._onComplete.isBound() )
                request._onComplete( request._result );
            // 콜백이 든 것(캡처한 리더 · 약속)을 요청보다 먼저 놓는다 — 핸들을 든 쪽이 오래 쥐어도 그것까지 붙들지 않는다.
            request._onComplete = {};
            request._onOpen     = {}; // 열기 전에 취소된 요청
        }
        request._doneStatus.store( static_cast<uint8>( request._result._status ), std::memory_order_release );
        {
            // `Done` 과 남은 수는 한 잠금 아래에서 바꾼다 — 요청이 끝난 것을 본 쪽은 남은 수에서도 빠진 것을 본다.
            ScopedLock<mutex> lock{ _mutex };
            request._state.store( static_cast<uint8>( AsyncReadState::Done ), std::memory_order_release );
            if ( _outstandingCount > 0 )
                --_outstandingCount;
            // `waitIdle` 은 0 이 될 때만 깨운다 — 완료마다 모두 깨우지 않는다. 잠금 안에서 알린다: 밖에서 알리면 그 사이 깨어난
            // `waitIdle` 다음의 `shutdown` 이 큐를 지운 뒤에 조건 변수를 건드린다.
            if ( _outstandingCount == 0 )
                _idleCv.notify_all();
        }
        // 그 요청의 대기자만 깨운다 — 큐의 잠금도, 다른 요청의 완료도 거치지 않는다. 요청은 `pRequest` 가 붙든다.
        request._doneSignal.notifyAll();
    }

    void AsyncFileIOQueue::requestStop()
    {
        stop( AsyncIOStatus::ShutDown, AsyncIOStatus::Canceled );
    }

    void AsyncFileIOQueue::stopForBackendFailure()
    {
        stop( AsyncIOStatus::ReadFailed, AsyncIOStatus::ReadFailed );
    }

    void AsyncFileIOQueue::stop( const AsyncIOStatus stopStatus, const AsyncIOStatus queuedStatus )
    {
        vector<shared_ptr<AsyncReadRequest>> listCanceled;
        {
            ScopedLock<mutex> lock{ _mutex };
            if ( _bStopping == false )
                _stopStatus = stopStatus; // 먼저 멈춘 까닭을 지킨다(내리는 중에 백엔드가 죽어도 늦은 요청은 ShutDown)
            _bStopping = true;
            for ( deque<shared_ptr<AsyncReadRequest>>& queue : _arrQueue )
            {
                for ( shared_ptr<AsyncReadRequest>& pRequest : queue )
                {
                    if ( pRequest->_state.load( std::memory_order_acquire ) != static_cast<uint8>( AsyncReadState::Queued ) )
                        continue; // 이미 취소해 전달한 칸이다 — 두 번 끝내지 않는다
                    pRequest->_state.store( static_cast<uint8>( AsyncReadState::Delivering ), std::memory_order_release );
                    listCanceled.push_back( std::move( pRequest ) );
                }
                queue.clear();
            }
        }
        _queueCv.notify_all(); // 멈춘다 — 기다리는 IO 스레드가 모두 나간다
        for ( const shared_ptr<AsyncReadRequest>& pRequest : listCanceled )
        {
            pRequest->_result._status = queuedStatus;
            deliver( pRequest );
        }
        if ( _wakeDelegate->isBound() )
            _wakeDelegate.get()();
    }

    bool AsyncFileIOQueue::isStopping() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _bStopping;
    }

    uint32 AsyncFileIOQueue::getInFlightCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _inFlightCount;
    }

    uint32 AsyncFileIOQueue::getOutstandingCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _outstandingCount;
    }

    void AsyncFileIOQueue::waitIdle() const
    {
        UniqueLock<mutex> lock{ _mutex };
        _idleCv.wait( lock, [this]() SW_REQUIRES_LOCK( _mutex )
        { return _outstandingCount == 0; } );
    }

    void AsyncFileIOQueue::waitDeliveriesForShutdown() const
    {
        if ( _pTaskManager != nullptr )
            _pTaskManager->waitStage( _deliveryStage, "AsyncFileIOSubsystem" );
        // 백엔드가 멈췄으니 남은 전달은 이미 끝났거나(그 자리 전달) 위에서 기다린 태스크다 — 여기서는 곧 돌아온다.
        waitIdle();
    }
} // namespace sw

namespace sw
{
    /**
     * @class ThreadPoolAsyncFileIOBackend
     * @brief 스레드 몇 개가 큐에서 꺼내 위치 지정 읽기(`readNativeFileAt`)를 막고 기다리는 백엔드입니다. 어느 플랫폼에서나 돌고, io_uring 이
     *        없는 리눅스의 폴백입니다. 동시에 진행하는 요청 수 = 스레드 수입니다.
     */
    class ThreadPoolAsyncFileIOBackend final : public IAsyncFileIOBackend
    {
    public:
        ThreadPoolAsyncFileIOBackend( AsyncFileIOQueue& queue, uint32 threadCount )
            : _listThread{}
            , _pQueue{ &queue }
            , _threadCount{ threadCount > 0 ? threadCount : 1 }
        {
        }

        ~ThreadPoolAsyncFileIOBackend() override { stop(); }

        bool start() override
        {
            const MemoryTag memoryTag = Memory::getCurrentMemoryTag();
            _listThread.reserve( _threadCount );
            for ( uint32 index = 0; index < _threadCount; ++index )
            {
                _listThread.emplace_back( FoundationThreadAccess::getKey(), &ThreadPoolAsyncFileIOBackend::runWorker, this, memoryTag );
            }
            return true;
        }

        void stop() override
        {
            for ( sw::thread& thread : _listThread )
            {
                if ( thread.joinable() )
                    thread.join();
            }
            _listThread.clear();
        }

        void wake() override {} // 워커는 큐의 조건 변수에서 깬다

        AsyncIOBackendKind getKind() const override { return AsyncIOBackendKind::ThreadPool; }

    private:
        /** @brief 큐가 멈출 때까지 꺼내 읽습니다. */
        void runWorker( MemoryTag memoryTag )
        {
            const ScopedMemoryTag threadMemoryTag{ memoryTag };
            ThreadCrashStack::initializeCurrentThread();
            ThreadName::setCurrentThreadName( "IO" );
            while ( true )
            {
                const shared_ptr<AsyncReadRequest> pRequest = _pQueue->waitPop();
                if ( pRequest == nullptr )
                    return;
                AsyncIOStatus status = _pQueue->prepare( *pRequest );
                if ( status == AsyncIOStatus::Pending )
                {
                    size_t     readBytes{ 0 };
                    const bool bRead = pRequest->_size == 0 ||
                                       PlatformFileUtil::readNativeFileAt( pRequest->_pFile->_handle, pRequest->_offset, pRequest->_result._bytes.data(),
                                                                           static_cast<size_t>( pRequest->_size ), readBytes );
                    status = IAsyncFileIOBackend::classifyReadResult( bRead, pRequest->_size == 0 ? 0 : readBytes, pRequest->_size );
                }
                _pQueue->finish( pRequest, status );
            }
        }

    private:
        vector<sw::thread> _listThread;
        AsyncFileIOQueue*  _pQueue;
        uint32             _threadCount;
    };
} // namespace sw

namespace sw
{
    unique_ptr<IAsyncFileIOBackend> IAsyncFileIOBackend::createThreadPool( AsyncFileIOQueue& queue, uint32 threadCount )
    {
        return make_unique<ThreadPoolAsyncFileIOBackend>( queue, threadCount );
    }

    AsyncIOStatus IAsyncFileIOBackend::classifyReadResult( bool bReadSucceeded, uint64 bytesDone, uint64 bytesRequested )
    {
        if ( bReadSucceeded == false )
            return AsyncIOStatus::ReadFailed;
        // 열 때 측정한 크기 안의 구간인데 짧게 끝났다 — 그 사이 파일이 줄었다.
        return bytesDone == bytesRequested ? AsyncIOStatus::Succeeded : AsyncIOStatus::OutOfRange;
    }
} // namespace sw

namespace sw
{
    AsyncFileIOSubsystem::AsyncFileIOSubsystem()
        : _queue{}
        , _backend{}
        , _startedSettings{}
        , _bShutDown{ SW_FALSE }
    {
    }

    AsyncFileIOSubsystem::~AsyncFileIOSubsystem()
    {
        shutdown();
    }

    bool AsyncFileIOSubsystem::initialize( const AsyncFileIODesc& settings )
    {
        if ( _queue != nullptr )
        {
            // 큐 · 백엔드는 한 번만 만든다. 다른 스레드의 요청이 잠금 없이 읽으므로 내린 뒤에도 바꿔 끼우지 않는다.
            const bool bSameSettings = _startedSettings._backendKind == settings._backendKind && _startedSettings._maxInFlightCount == settings._maxInFlightCount &&
                                       _startedSettings._threadPoolThreadCount == settings._threadPoolThreadCount && _startedSettings._pTaskManager == settings._pTaskManager;
            if ( bSameSettings && _bShutDown == SW_FALSE )
                return true;
            SW_LOG_ERROR_ID( "AsyncFileIOSubsystem.InitializeAgain", "Async file IO is already %# - initialize runs once per instance and with the same settings",
                             _bShutDown == SW_TRUE ? "shut down" : "running with other settings" );
            return false;
        }

        // 다 띄운 뒤에야 `_queue` 에 넣는다. 실패한 시작이 다른 스레드가 본 큐를 지우지 않는다.
        unique_ptr<AsyncFileIOQueue>    queue = make_unique<AsyncFileIOQueue>( settings );
        unique_ptr<IAsyncFileIOBackend> backend;
        // 깨우기 콜백은 백엔드 스레드를 띄우기 전에 건다. 그 스레드가 실패하면 `stopForBackendFailure` 가 콜백을 읽는다 — 띄운 뒤에 걸면 그 읽기와 겹친다.
        // 큐는 이 함수가 끝나야 `_queue` 로 드러나므로 띄우는 사이에 들어오는 요청은 없다.
        if ( settings._backendKind != AsyncIOBackendKind::ThreadPool )
        {
            backend = IAsyncFileIOBackend::createPlatform( *queue, settings._backendKind, settings._maxInFlightCount );
            if ( backend != nullptr )
                AsyncFileIOInternal::bindWake( *queue, *backend );
            if ( backend != nullptr && backend->start() == false )
            {
                queue->resetWakeDelegate(); // 버리는 백엔드를 가리키지 않게
                backend.reset();
            }
            if ( backend == nullptr && settings._backendKind != AsyncIOBackendKind::Auto )
            {
                SW_LOG_ERROR_ID( "AsyncFileIOSubsystem.AsyncFileIOBackend", "Async file IO backend %# is not available on this platform", getEnumName( settings._backendKind ) );
                return false;
            }
        }
        if ( backend == nullptr )
        {
            backend = IAsyncFileIOBackend::createThreadPool( *queue, settings._threadPoolThreadCount );
            AsyncFileIOInternal::bindWake( *queue, *backend );
            if ( backend->start() == false )
                return false;
        }
        _startedSettings = settings;
        _backend         = std::move( backend );
        _queue           = std::move( queue );
        SW_LOG_INFO_ID( "AsyncFileIOSubsystem.AsyncFileIOStarted", "Async file IO started (backend %#)", getEnumName( _backend->getKind() ) );
        return true;
    }

    void AsyncFileIOSubsystem::shutdown()
    {
        if ( _queue == nullptr || _bShutDown == SW_TRUE )
            return;
        _bShutDown = SW_TRUE;
        // 순서: 새 요청을 막고 큐를 비운다 → OS 에 걸린 것이 끝나면 IO 스레드가 내려간다 → 태스크로 실은 완료 콜백까지 기다린다.
        _queue->requestStop();
        _backend->stop();
        // 전달 태스크가 큐(`this`)를 쥐고 있다. 끝날 때까지 기다린다(기한 없이, 오래 걸리면 주기적으로 오류를 남긴다).
        _queue->waitDeliveriesForShutdown();
        // 큐 · 백엔드는 소멸자까지 둔다. 다른 스레드의 `submit` · `getOutstandingCount` · 핸들의 `cancel` 이 잠금 없이 큐를 읽으므로,
        // 여기서 지우면 그 스레드가 해제된 큐를 만진다. 멈춘 큐는 새 요청을 `ShutDown` 으로 돌려준다.
    }

    bool AsyncFileIOSubsystem::isInitialized() const
    {
        return _queue != nullptr && _queue->isStopping() == false;
    }

    AsyncIOBackendKind AsyncFileIOSubsystem::getBackendKind() const
    {
        return _backend != nullptr ? _backend->getKind() : AsyncIOBackendKind::Auto;
    }

    AsyncReadHandle AsyncFileIOSubsystem::read( const DiskPath& filePath, ByteRange range, Priority priority, const AsyncReadCompleteDelegate& onComplete )
    {
        shared_ptr<AsyncReadRequest> pRequest = sw::make_shared<AsyncReadRequest>();
        pRequest->_path                       = filePath;
        pRequest->_offset                     = range._offset;
        pRequest->_size                       = range._size;
        pRequest->_priority                   = priority;
        pRequest->_memoryTag                  = Memory::getCurrentMemoryTag();
        pRequest->_onComplete                 = onComplete;
        if ( filePath.empty() )
        {
            AsyncFileIOQueue::completeDetached( pRequest, AsyncIOStatus::FileNotFound );
            return AsyncReadHandle( pRequest );
        }
        return submit( pRequest );
    }

    AsyncReadHandle AsyncFileIOSubsystem::read( const AsyncFileHandle& file, ByteRange range, Priority priority, const AsyncReadCompleteDelegate& onComplete )
    {
        shared_ptr<AsyncReadRequest> pRequest = sw::make_shared<AsyncReadRequest>();
        pRequest->_pFile                      = file.getOpenFile();
        pRequest->_offset                     = range._offset;
        pRequest->_size                       = range._size;
        pRequest->_priority                   = priority;
        pRequest->_memoryTag                  = Memory::getCurrentMemoryTag();
        pRequest->_onComplete                 = onComplete;
        if ( pRequest->_pFile == nullptr )
        {
            AsyncFileIOQueue::completeDetached( pRequest, AsyncIOStatus::FileNotFound );
            return AsyncReadHandle( pRequest );
        }
        return submit( pRequest );
    }

    AsyncReadHandle AsyncFileIOSubsystem::openAndRead( const AsyncFileOpenDelegate& onOpen, ByteRange range, Priority priority, const AsyncReadCompleteDelegate& onComplete )
    {
        shared_ptr<AsyncReadRequest> pRequest = sw::make_shared<AsyncReadRequest>();
        pRequest->_onOpen                     = onOpen;
        pRequest->_offset                     = range._offset;
        pRequest->_size                       = range._size;
        pRequest->_priority                   = priority;
        pRequest->_memoryTag                  = Memory::getCurrentMemoryTag();
        pRequest->_onComplete                 = onComplete;
        return submit( pRequest );
    }

    TaskFuture<AsyncReadResult> AsyncFileIOSubsystem::readFuture( const DiskPath& filePath, ByteRange range, Priority priority )
    {
        shared_ptr<TaskPromise<AsyncReadResult>> pPromise = sw::make_shared<TaskPromise<AsyncReadResult>>();
        TaskFuture<AsyncReadResult>              future   = pPromise->getFuture();
        // 핸들은 쓰지 않는다 — 실패도 완료 콜백(상태)으로 퓨처에 온다
        (void)read( filePath, range, priority, SW_DELEGATE_LAMBDA( AsyncReadCompleteDelegate, [pPromise]( AsyncReadResult& result )
        {
            pPromise->setValue( std::move( result ) );
        } ) );
        return future;
    }

    uint32 AsyncFileIOSubsystem::getOutstandingCount() const
    {
        return _queue != nullptr ? _queue->getOutstandingCount() : 0;
    }

    void AsyncFileIOSubsystem::waitIdle() const
    {
        if ( _queue != nullptr )
            _queue->waitIdle();
    }

    AsyncReadHandle AsyncFileIOSubsystem::submit( const shared_ptr<AsyncReadRequest>& pRequest )
    {
        if ( _queue == nullptr )
        {
            // 시작 전이다(내린 뒤는 멈춘 큐의 `push` 가 같은 결과를 낸다). 조용히 버리지 않고 결과로 알린다.
            AsyncFileIOQueue::completeDetached( pRequest, AsyncIOStatus::ShutDown );
            return AsyncReadHandle( pRequest );
        }
        const AsyncIOStatus pushStatus = _queue->push( pRequest );
        if ( pushStatus != AsyncIOStatus::Pending )
            AsyncFileIOQueue::completeDetached( pRequest, pushStatus );
        return AsyncReadHandle( pRequest );
    }

    Priority AsyncFileIOSubsystem::toTaskPriority( Priority priority )
    {
        return priority >= Priority::High ? Priority::Normal : Priority::Low;
    }

} // namespace sw

namespace sw
{
    SubsystemInitResult AsyncFileIOSubsystem::initializeSubsystem()
    {
        return initialize( _subsystemSettings ) ? SubsystemInitResult::Succeeded : SubsystemInitResult::Failed;
    }

    void AsyncFileIOSubsystem::shutdownSubsystem()
    {
        shutdown();
    }

    span<const utf8* const> AsyncFileIOSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { TaskSubsystem::kSubsystemName };
        return kArrDependency;
    }
} // namespace sw
