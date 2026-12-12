#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/PlatformOSHeaders.h"
#include "Core/Concurrency/thread.h"

#include "Foundation/Base/FoundationThreadAccess.h"
#include "Foundation/File/IAsyncFileIOBackend.h"

#if defined( SW_PLATFORM_WINDOWS )
    #include "Core/Concurrency/ThreadName.h"
    #include "Core/Container/vector.h"
    #include "Core/Log/Logger.h"
    #include "Core/Memory/Memory.h"
    #include "Core/Process/Process.h"
    #include "Core/Time/IClock.h"
    #include "Core/Time/MonotonicClock.h"

    #include <thread>

namespace sw
{
    namespace
    {
        struct WindowsAsyncFileIOBackendInternal
        {
            /** @brief 큐에 새 요청이 들어왔다는 완료 포트 패킷의 키입니다(OVERLAPPED 없음). */
            static constexpr ULONG_PTR kWakeKey = 1;
            /** @brief 파일 핸들을 포트에 묶을 때의 키입니다(읽기 완료 패킷). */
            static constexpr ULONG_PTR kReadKey = 2;
            /** @brief 핸들을 포트에 묶지 못했다는 표식입니다(오버랩드로 열지 않은 핸들). 그 파일은 동기로 읽는다. */
            static inline void* const kUnbindablePort = reinterpret_cast<void*>( static_cast<uintptr_t>( 1 ) );
            /** @brief 포트가 실패한 뒤 취소한 읽기를 OS 가 놓기를 기다리는 시한입니다. 지나면 남은 연산 · 버퍼를 새게 두고 실패로 끝낸다(종료가 무기한 멈추지 않게). */
            static constexpr Duration kFailureReap = Duration::fromSeconds( 5 );
        };

        /** @brief OS 에 걸린 읽기 하나 — OVERLAPPED 가 맨 앞이라 완료 패킷의 포인터에서 바로 찾는다. */
        struct IocpReadOperation
        {
            OVERLAPPED                   _overlapped{};
            shared_ptr<AsyncReadRequest> _pRequest;
            size_t                       _listIndex{ 0 }; ///< 백엔드의 걸린 연산 목록에서의 자리(`AsyncReadOperationList`)
            vector<uint8>                _abandonedBytes; ///< OS 가 놓지 않은 채 버린 연산의 버퍼(`AsyncReadOperationList::abandonAll`)
        };
    } // namespace
} // namespace sw

namespace sw
{
    /**
     * @class IocpAsyncFileIOBackend
     * @brief Windows 오버랩드 IO + 완료 포트 백엔드입니다. IO 스레드 하나가 큐에서 꺼내 `ReadFile` 을 걸고(상한까지) 완료 포트에서 끝난 것을 받습니다.
     * @details 파일은 `FILE_FLAG_OVERLAPPED` 로 열려 있고(`PlatformFileUtil::openNativeFileForRead`) 처음 쓸 때 이 포트에 묶습니다. 같은 핸들의
     *          동기 위치 읽기(`readNativeFileAt`)는 이벤트 핸들의 낮은 비트를 세워 포트로 완료가 오지 않게 합니다.
     */
    class IocpAsyncFileIOBackend final : public IAsyncFileIOBackend
    {
    public:
        explicit IocpAsyncFileIOBackend( AsyncFileIOQueue& queue )
            : _thread{}
            , _pQueue{ &queue }
            , _hPort{ nullptr }
            , _listOperation{ queue }
        {
        }

        ~IocpAsyncFileIOBackend() override
        {
            stop();
            if ( _hPort != nullptr )
                CloseHandle( _hPort );
        }

        bool start() override
        {
            _hPort = CreateIoCompletionPort( INVALID_HANDLE_VALUE, nullptr, 0, 1 );
            if ( _hPort == nullptr )
            {
                SW_LOG_ERROR_ID( "AsyncFileIOSubsystem.CreateIoCompletionPortFailedError", "CreateIoCompletionPort failed (error %#)", static_cast<uint32>( GetLastError() ) );
                return false;
            }
            _thread = sw::thread( FoundationThreadAccess::getKey(), &IocpAsyncFileIOBackend::run, this, Memory::getCurrentMemoryTag() );
            return true;
        }

        void stop() override
        {
            if ( _thread.joinable() )
            {
                wake();
                _thread.join();
            }
        }

        void wake() override
        {
            if ( _hPort != nullptr )
                PostQueuedCompletionStatus( _hPort, 0, WindowsAsyncFileIOBackendInternal::kWakeKey, nullptr );
        }

        AsyncIOBackendKind getKind() const override { return AsyncIOBackendKind::Iocp; }

    private:
        /** @brief 꺼내 걸고 · 끝난 것을 받는 루프입니다. 큐가 멈추고 걸린 것이 없으면 끝납니다. */
        void run( MemoryTag memoryTag )
        {
            const ScopedMemoryTag threadMemoryTag{ memoryTag };
            ThreadCrashStack::initializeCurrentThread();
            ThreadName::setCurrentThreadName( "IO.Iocp" );
            while ( true )
            {
                submitPending();
                if ( _pQueue->isStopping() && _pQueue->getInFlightCount() == 0 )
                    return;

                DWORD       transferredBytes{ 0 };
                ULONG_PTR   completionKey{ 0 };
                OVERLAPPED* pOverlapped{ nullptr };
                const BOOL  bDequeued = GetQueuedCompletionStatus( _hPort, &transferredBytes, &completionKey, &pOverlapped, INFINITE );
                if ( pOverlapped == nullptr )
                {
                    // 깨우기 패킷이거나 포트 자체의 실패다. 실패면 맡은 요청을 모두 끝낸 뒤에야 나간다.
                    if ( bDequeued == FALSE )
                    {
                        SW_LOG_ERROR_ID( "AsyncFileIOSubsystem.GetQueuedCompletionStatusFailedError", "GetQueuedCompletionStatus failed (error %#)", static_cast<uint32>( GetLastError() ) );
                        failPort();
                        return;
                    }
                    continue;
                }
                const DWORD errorCode = bDequeued != FALSE ? ERROR_SUCCESS : GetLastError();
                onReadCompleted( reinterpret_cast<IocpReadOperation*>( pOverlapped ), transferredBytes, errorCode );
            }
        }

        /**
         * @brief 포트를 다시 쓸 수 없게 됐습니다. 이 스레드가 맡은 요청을 모두 끝낸 뒤에야 돌아온다(큐에 남은 것 · OS 에 걸린 것 모두).
         * @details 걸린 읽기의 완료 패킷은 실패한 포트로 오므로 받을 수 없다. 읽기마다 `CancelIoEx` 를 걸고 OS 가 OVERLAPPED 를 놓으면(`HasOverlappedIoCompleted`)
         *          실패로 끝낸다. 시한까지 놓지 않은 것은 연산 · 버퍼를 새게 두고 끝낸다(`AsyncReadOperationList::abandonAll`, io_uring `failRing` 과 같은 규칙).
         */
        void failPort()
        {
            _pQueue->stopForBackendFailure(); // 밀린 요청 · 새 요청이 아무도 꺼내지 않는 큐에서 영영 기다리지 않게
            if ( _listOperation.empty() )
                return;
            SW_LOG_ERROR_ID( "AsyncFileIOSubsystem.IocpAbandonedReads", "The IO completion port failed with %# read(s) still in the OS - canceling and failing them", _listOperation.size() );
            for ( IocpReadOperation* pOperation : _listOperation )
            {
                const HANDLE hFile = reinterpret_cast<HANDLE>( static_cast<intptr_t>( pOperation->_pRequest->_pFile->_handle ) );
                (void)CancelIoEx( hFile, &pOperation->_overlapped ); // 이미 끝났으면 ERROR_NOT_FOUND 다. 아래 확인이 같게 다룬다
            }
            const Deadline deadline = Deadline::after( SystemMonotonicClock::get(), WindowsAsyncFileIOBackendInternal::kFailureReap );
            while ( _listOperation.empty() == false && deadline.isExpired() == false )
            {
                for ( size_t index = _listOperation.size(); index-- > 0; )
                {
                    if ( HasOverlappedIoCompleted( &_listOperation[index]->_overlapped ) )
                        _listOperation.finish( _listOperation[index], AsyncIOStatus::ReadFailed );
                }
                // 물러나기다 — OS 가 OVERLAPPED 를 놓았다는 사건을 받을 길이 없다. 완료 패킷은 실패한 포트에 갇혔고, 파일 핸들의 신호는 한 핸들에 겹친 읽기가
                // 여럿이라 먼저 끝난 읽기의 신호에 헛돈다. 읽기마다 이벤트를 달면 포트가 멀쩡한 모든 읽기가 그 값을 치른다(io_uring 은 링 서술자를 `poll` 한다).
                ThreadUtil::sleep( Duration::fromMilliseconds( 1 ) );
            }
            if ( _listOperation.empty() )
                return;
            SW_LOG_ERROR_ID( "AsyncFileIOSubsystem.IocpCancelStillPending", "%# canceled read(s) still held by the OS - leaking their buffers and failing them", _listOperation.size() );
            _listOperation.abandonAll();
        }

        /** @brief 상한까지 큐에서 꺼내 겁니다. */
        void submitPending()
        {
            while ( true )
            {
                shared_ptr<AsyncReadRequest> pRequest = _pQueue->tryPop();
                if ( pRequest == nullptr )
                    return;
                startRequest( pRequest );
            }
        }

        /** @brief 요청 하나를 준비해 OS 에 제출합니다. 제출할 수 없으면 바로 끝냅니다. */
        void startRequest( const shared_ptr<AsyncReadRequest>& pRequest )
        {
            const AsyncIOStatus prepareStatus = _pQueue->prepare( *pRequest );
            if ( prepareStatus != AsyncIOStatus::Pending )
            {
                _pQueue->finish( pRequest, prepareStatus );
                return;
            }
            if ( pRequest->_size == 0 )
            {
                _pQueue->finish( pRequest, AsyncIOStatus::Succeeded );
                return;
            }
            if ( associateWithPort( *pRequest->_pFile ) == false )
            {
                // 다른 매니저의 포트에 묶인 핸들이다 — 이 스레드에서 동기로 읽는다(결과는 같고 겹치지만 않는다).
                size_t     readBytes{ 0 };
                const bool bRead = PlatformFileUtil::readNativeFileAt( pRequest->_pFile->_handle, pRequest->_offset, pRequest->_result._bytes.data(),
                                                                       static_cast<size_t>( pRequest->_size ), readBytes );
                _pQueue->finish( pRequest, IAsyncFileIOBackend::classifyReadResult( bRead, readBytes, pRequest->_size ) );
                return;
            }

            // 완료 패킷이 올 때까지 OS 가 `OVERLAPPED` 를 쥔다. 목록이 소유하고 완료 처리(`finish`)가 지운다.
            issueRead( _listOperation.add( pRequest ) );
        }

        /** @brief 남은 구간의 다음 조각을 제출합니다. 제출하자마자 실패하면(완료 패킷이 오지 않는다) 바로 끝냅니다. */
        void issueRead( IocpReadOperation* pOperation )
        {
            AsyncReadRequest& request    = *pOperation->_pRequest;
            const uint64      remaining  = request._size - request._bytesDone;
            const uint64      chunkBytes = remaining < constant::file::kMaxFileReadChunkBytes ? remaining : constant::file::kMaxFileReadChunkBytes;
            const uint64      position   = request._offset + request._bytesDone;

            Memory::set( &pOperation->_overlapped, 0, sizeof( pOperation->_overlapped ) );
            pOperation->_overlapped.Offset     = static_cast<DWORD>( position & 0xFFFFFFFFull );
            pOperation->_overlapped.OffsetHigh = static_cast<DWORD>( position >> 32 );

            const HANDLE hFile = reinterpret_cast<HANDLE>( static_cast<intptr_t>( request._pFile->_handle ) );
            PlatformFileUtil::recordDeviceRead( static_cast<size_t>( chunkBytes ) ); // 읽기 관찰자(개발 도구의 디스크 흉내) — IO 스레드 하나가 재우므로 느린 디스크 한 대처럼 줄을 선다
            if ( ReadFile( hFile, request._result._bytes.data() + request._bytesDone, static_cast<DWORD>( chunkBytes ), nullptr, &pOperation->_overlapped ) != FALSE )
                return; // 바로 끝났어도 완료 패킷은 온다(FILE_SKIP_COMPLETION_PORT_ON_SUCCESS 를 켜지 않았다)

            const DWORD errorCode = GetLastError();
            if ( errorCode == ERROR_IO_PENDING )
                return;
            onReadCompleted( pOperation, 0, errorCode );
        }

        /** @brief 조각 하나가 끝났습니다. 남았으면 이어서 걸고, 다 됐거나 실패면 요청을 끝냅니다. */
        void onReadCompleted( IocpReadOperation* pOperation, DWORD transferredBytes, DWORD errorCode )
        {
            AsyncReadRequest& request = *pOperation->_pRequest;
            request._bytesDone += transferredBytes;

            const bool bMoreToRead = errorCode == ERROR_SUCCESS && transferredBytes > 0 && request._bytesDone < request._size;
            if ( bMoreToRead && request._bCancelRequested.load( std::memory_order_acquire ) == false )
            {
                issueRead( pOperation );
                return;
            }

            AsyncIOStatus status = AsyncIOStatus::ReadFailed;
            if ( errorCode == ERROR_SUCCESS || errorCode == ERROR_HANDLE_EOF )
                status = IAsyncFileIOBackend::classifyReadResult( true, request._bytesDone, request._size );
            else if ( errorCode == ERROR_OPERATION_ABORTED )
                status = AsyncIOStatus::Canceled;
            else
                SW_LOG_ERROR_ID( "AsyncFileIOSubsystem.ReadFileFailedError", "ReadFile failed on '%#' (error %#)", request._pFile != nullptr ? request._pFile->_path.c_str() : "", static_cast<uint32>( errorCode ) );

            _listOperation.finish( pOperation, status );
        }

        /**
         * @brief 파일 핸들을 이 포트에 묶습니다(핸들마다 처음 한 번).
         * @return 이 포트로 완료를 받을 수 있으면 true. 다른 포트에 묶였거나 묶을 수 없는 핸들이면 false 입니다.
         */
        bool associateWithPort( AsyncOpenFile& file ) const
        {
            void* pExpected{ nullptr };
            if ( file._pBoundPort.compare_exchange_strong( pExpected, _hPort, std::memory_order_acq_rel ) )
            {
                const HANDLE hFile = reinterpret_cast<HANDLE>( static_cast<intptr_t>( file._handle ) );
                if ( CreateIoCompletionPort( hFile, _hPort, WindowsAsyncFileIOBackendInternal::kReadKey, 0 ) == nullptr )
                {
                    SW_LOG_WARNING_ID( "AsyncFileIOSubsystem.CannotBindIOCompletion", "Cannot bind '%#' to the IO completion port (error %#) — reading it synchronously",
                                       file._path, static_cast<uint32>( GetLastError() ) );
                    file._pBoundPort.store( WindowsAsyncFileIOBackendInternal::kUnbindablePort, std::memory_order_release );
                    return false;
                }
                return true;
            }
            return pExpected == _hPort;
        }

    private:
        sw::thread                                _thread;
        AsyncFileIOQueue*                         _pQueue;
        HANDLE                                    _hPort;
        AsyncReadOperationList<IocpReadOperation> _listOperation; ///< OS 에 걸린 읽기(IO 스레드만 만진다). 포트가 실패하면 `failPort` 가 모두 끝낸다
    };
} // namespace sw

namespace sw
{
    unique_ptr<IAsyncFileIOBackend> IAsyncFileIOBackend::createPlatform( AsyncFileIOQueue& queue, AsyncIOBackendKind kind, uint32 maxInFlightCount )
    {
        (void)maxInFlightCount; // 상한은 큐가 지킨다(`tryPop`)
        if ( kind != AsyncIOBackendKind::Auto && kind != AsyncIOBackendKind::Iocp )
            return nullptr;
        return make_unique<IocpAsyncFileIOBackend>( queue );
    }
} // namespace sw
#endif
