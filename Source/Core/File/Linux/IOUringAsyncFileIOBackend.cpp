#include "pch.h"

#include "Core/Concurrency/thread.h"
#include "Core/File/IAsyncFileIOBackend.h"
#include "Core/Foundation/Constants.h"
#include "Core/Foundation/PlatformOSHeaders.h"

#if defined( SW_PLATFORM_LINUX )
    #include "Core/Concurrency/ThreadName.h"
    #include "Core/Container/vector.h"
    #include "Core/Log/Logger.h"
    #include "Core/Memory/Memory.h"
    #include "Core/Process/Process.h"
    #include "Core/Time/IClock.h"
    #include "Core/Time/MonotonicClock.h"

    #include <cerrno>
    #include <sys/syscall.h>
    #include <sys/uio.h>
    #include <thread>

    // io_uring 은 liburing 없이 시스템 호출로 직접 쓴다(vcpkg 의존을 늘리지 않는다). 커널 헤더가 없거나 시스템 호출 번호가 없는 툴체인은
    // 스레드 풀만 쓴다.
    #if __has_include( <linux/io_uring.h> )
        #include <linux/io_uring.h>
        #if defined( __NR_io_uring_setup ) && defined( __NR_io_uring_enter )
            #define SW_HAS_IO_URING 1
        #endif
    #endif

    #if defined( SW_HAS_IO_URING )
namespace sw
{
    namespace
    {
        struct LinuxAsyncFileIOBackendInternal
        {
            /** @brief 깨우기용 eventfd 읽기의 user_data 입니다(읽기 연산의 포인터와 겹치지 않는 값). */
            static constexpr uint64 kWakeUserData = 1;

            static int32 setupRing( uint32 entryCount, io_uring_params& params )
            {
                return static_cast<int32>( syscall( __NR_io_uring_setup, entryCount, &params ) );
            }

            static int32 enterRing( int32 ringFd, uint32 submitCount, uint32 minCompleteCount, uint32 flags )
            {
                return static_cast<int32>( syscall( __NR_io_uring_enter, ringFd, submitCount, minCompleteCount, flags, nullptr, 0 ) );
            }

            /** @brief @p value 이상인 가장 작은 2 의 거듭제곱입니다. */
            static uint32 roundUpToPowerOfTwo( uint32 value )
            {
                uint32 result = 1;
                while ( result < value )
                {
                    result <<= 1;
                }
                return result;
            }
        };

        /** @brief 커널에 걸린 읽기 하나입니다. iovec 은 SQE 가 커널로 넘어갈 때까지 살아 있어야 하므로 연산에 둔다. */
        struct IOUringReadOperation
        {
            iovec                        _iov;
            shared_ptr<AsyncReadRequest> _pRequest;
            size_t                       _listIndex{ 0 }; ///< 백엔드의 걸린 연산 목록에서의 자리(`IOUringAsyncFileIOBackend::_listOperation`)
        };
    } // namespace
} // namespace sw

namespace sw
{
    /**
     * @class IOUringAsyncFileIOBackend
     * @brief 리눅스 io_uring 백엔드입니다(시스템 호출 직접 — liburing 없음). IO 스레드 하나가 SQE 를 채워 제출하고 CQE 를 거둡니다.
     * @details 다른 스레드의 새 요청은 eventfd 에 쓰고, 링에 걸어 둔 eventfd 읽기가 끝나 IO 스레드가 깹니다(링은 IO 스레드만 만진다 — 잠금 없음).
     *          읽기는 `IORING_OP_READV`(5.1+)로 걸어 오래된 커널에서도 돈다. 짧게 끝난 읽기는 남은 구간을 다시 건다.
     *          `io_uring_setup` 이 실패하면(옛 커널 · WSL1 의 ENOSYS, 컨테이너 seccomp · `kernel.io_uring_disabled` 의 EPERM) `start` 가 false 를
     *          돌려 매니저가 스레드 풀로 내려간다.
     */
    class IOUringAsyncFileIOBackend final : public IAsyncFileIOBackend
    {
    public:
        IOUringAsyncFileIOBackend( AsyncFileIOQueue& queue, uint32 maxInFlightCount )
            : _thread{}
            , _pQueue{ &queue }
            , _pSqRing{ nullptr }
            , _pCqRing{ nullptr }
            , _pSqeArray{ nullptr }
            , _pSqHead{ nullptr }
            , _pSqTail{ nullptr }
            , _pSqIndexArray{ nullptr }
            , _pCqHead{ nullptr }
            , _pCqTail{ nullptr }
            , _pCqeArray{ nullptr }
            , _sqRingBytes{ 0 }
            , _cqRingBytes{ 0 }
            , _sqeArrayBytes{ 0 }
            , _wakeIov{}
            , _wakeValue{ 0 }
            , _sqMask{ 0 }
            , _cqMask{ 0 }
            , _sqEntryCount{ 0 }
            , _pendingSubmitCount{ 0 }
            , _maxInFlightCount{ maxInFlightCount > 0 ? maxInFlightCount : 1 }
            , _ringFd{ -1 }
            , _eventFd{ -1 }
            , _listOperation{}
            , _bRingFailed{ SW_FALSE }
        {
        }

        ~IOUringAsyncFileIOBackend() override
        {
            stop();
            releaseRing();
        }

        bool start() override
        {
            // 걸린 읽기(상한) + 깨우기 읽기 하나 + 여유. 상한을 큐가 지키므로 SQ 가 넘치지 않는다.
            const uint32    entryCount = LinuxAsyncFileIOBackendInternal::roundUpToPowerOfTwo( _maxInFlightCount + 2 );
            io_uring_params params{};
            _ringFd = LinuxAsyncFileIOBackendInternal::setupRing( entryCount, params );
            if ( _ringFd < 0 )
            {
                SW_LOG_INFO_ID( "AsyncFileIOSubsystem.IoUringNotAvailable", "io_uring is not available (errno %#) — using the thread-pool backend", errno );
                _ringFd = -1;
                return false;
            }

            _sqRingBytes   = params.sq_off.array + params.sq_entries * sizeof( uint32 );
            _cqRingBytes   = params.cq_off.cqes + params.cq_entries * sizeof( io_uring_cqe );
            _sqeArrayBytes = params.sq_entries * sizeof( io_uring_sqe );
        #if defined( IORING_FEAT_SINGLE_MMAP )
            const bool bSingleMap = ( params.features & IORING_FEAT_SINGLE_MMAP ) != 0;
        #else
            const bool bSingleMap = false;
        #endif
            if ( bSingleMap )
            {
                _sqRingBytes = _sqRingBytes > _cqRingBytes ? _sqRingBytes : _cqRingBytes;
                _cqRingBytes = _sqRingBytes;
            }

            _pSqRing = mmap( nullptr, _sqRingBytes, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_POPULATE, _ringFd, IORING_OFF_SQ_RING );
            if ( _pSqRing == MAP_FAILED )
            {
                _pSqRing = nullptr;
                SW_LOG_WARNING_ID( "AsyncFileIOSubsystem.IoUringRingMmap", "io_uring ring mmap failed (errno %#) — using the thread-pool backend", errno );
                releaseRing();
                return false;
            }
            if ( bSingleMap )
            {
                _pCqRing = _pSqRing;
            }
            else
            {
                _pCqRing = mmap( nullptr, _cqRingBytes, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_POPULATE, _ringFd, IORING_OFF_CQ_RING );
                if ( _pCqRing == MAP_FAILED )
                {
                    _pCqRing = nullptr;
                    SW_LOG_WARNING_ID( "AsyncFileIOSubsystem.IoUringCompletionRing", "io_uring completion ring mmap failed (errno %#) — using the thread-pool backend", errno );
                    releaseRing();
                    return false;
                }
            }
            void* pSqeMemory = mmap( nullptr, _sqeArrayBytes, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_POPULATE, _ringFd, IORING_OFF_SQES );
            if ( pSqeMemory == MAP_FAILED )
            {
                SW_LOG_WARNING_ID( "AsyncFileIOSubsystem.IoUringSQEMmap", "io_uring SQE mmap failed (errno %#) — using the thread-pool backend", errno );
                releaseRing();
                return false;
            }
            _pSqeArray = static_cast<io_uring_sqe*>( pSqeMemory );

            uint8* pSq     = static_cast<uint8*>( _pSqRing );
            uint8* pCq     = static_cast<uint8*>( _pCqRing );
            _pSqHead       = reinterpret_cast<uint32*>( pSq + params.sq_off.head );
            _pSqTail       = reinterpret_cast<uint32*>( pSq + params.sq_off.tail );
            _sqMask        = *reinterpret_cast<uint32*>( pSq + params.sq_off.ring_mask );
            _pSqIndexArray = reinterpret_cast<uint32*>( pSq + params.sq_off.array );
            _sqEntryCount  = params.sq_entries;
            _pCqHead       = reinterpret_cast<uint32*>( pCq + params.cq_off.head );
            _pCqTail       = reinterpret_cast<uint32*>( pCq + params.cq_off.tail );
            _cqMask        = *reinterpret_cast<uint32*>( pCq + params.cq_off.ring_mask );
            _pCqeArray     = reinterpret_cast<io_uring_cqe*>( pCq + params.cq_off.cqes );

            _eventFd = eventfd( 0, EFD_CLOEXEC );
            if ( _eventFd < 0 )
            {
                SW_LOG_WARNING_ID( "AsyncFileIOSubsystem.EventfdFailedErrnoUsing", "eventfd failed (errno %#) — using the thread-pool backend", errno );
                releaseRing();
                return false;
            }

            _thread = sw::thread( ThreadCreationKey{}, &IOUringAsyncFileIOBackend::run, this, Memory::getCurrentMemoryTag() );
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
            if ( _eventFd < 0 )
                return;
            const uint64 one = 1;
            // eventfd 쓰기는 8 바이트 하나라 짧게 끝나지 않는다. 실패(EAGAIN — 카운터가 넘침)는 이미 깨울 값이 쌓였다는 뜻이다.
            (void)::write( _eventFd, &one, sizeof( one ) );
        }

        AsyncIOBackendKind getKind() const override { return AsyncIOBackendKind::IOUring; }

    private:
        /** @brief 채우고 · 제출하고 · 완료를 회수하는 루프입니다. 큐가 멈추고 걸린 것이 없으면 끝납니다. */
        void run( MemoryTag memoryTag )
        {
            const ScopedMemoryTag threadMemoryTag{ memoryTag };
            ThreadCrashStack::initializeCurrentThread();
            ThreadName::setCurrentThreadName( "IO.Uring" );
            if ( armWakeRead() == false )
            {
                failRing();
                return;
            }
            while ( true )
            {
                submitPending();
                if ( _bRingFailed )
                    break;
                if ( _pQueue->isStopping() && _pQueue->getInFlightCount() == 0 )
                    return;

                const uint32 submitCount = _pendingSubmitCount;
                const int32  result      = LinuxAsyncFileIOBackendInternal::enterRing( _ringFd, submitCount, 1, IORING_ENTER_GETEVENTS );
                if ( result < 0 )
                {
                    const bool bRetryableError = errno == EINTR || errno == EAGAIN || errno == EBUSY;
                    if ( bRetryableError )
                        continue;
                    SW_LOG_ERROR_ID( "AsyncFileIOSubsystem.IoUringEnterFailed", "io_uring_enter failed (errno %#)", errno );
                    break;
                }
                // 커널이 받은 SQE 만큼 줄인다(EINTR 로 일부만 받았으면 남은 것은 다음 enter 가 낸다).
                _pendingSubmitCount -= static_cast<uint32>( result ) < submitCount ? static_cast<uint32>( result ) : submitCount;
                reapCompletions();
            }
            failRing();
        }

        /**
         * @brief 링이 다시 쓸 수 없게 됐습니다. 이 스레드가 맡은 요청을 모두 끝낸 뒤에야 돌아온다(큐에 남은 것 · 커널에 걸린 것 모두).
         * @details 걸린 읽기는 커널이 아직 버퍼에 쓸 수 있어 바로 실패로 끝내지 않는다. 시스템 호출 없이 완료 링을 거두며 기다리고, 시한이 지나면
         *          링을 닫아 커널이 취소하게 한 뒤 남은 것을 실패로 끝낸다(잃은 완료 — EBADR — 는 영영 오지 않는다).
         */
        void failRing()
        {
            _bRingFailed = SW_TRUE;
            _pQueue->stopForBackendFailure(); // 밀린 요청 · 새 요청이 아무도 꺼내지 않는 큐에서 영영 기다리지 않게
            const Deadline deadline = Deadline::afterMilliseconds( SystemMonotonicClock::get(), kFailureReapMilli );
            while ( _listOperation.empty() == false && deadline.isExpired() == false )
            {
                reapCompletions();
                ThreadUtil::sleepForMilliseconds( 1 );
            }
            if ( _listOperation.empty() )
                return;
            SW_LOG_ERROR_ID( "AsyncFileIOSubsystem.IoUringAbandonedReads", "io_uring failed with %# read(s) still in the kernel - closing the ring and failing them", _listOperation.size() );
            releaseRing();
            while ( _listOperation.empty() == false )
                finishOperation( _listOperation.back(), AsyncIOStatus::ReadFailed );
        }

        /** @brief 걸린 연산을 목록에서 빼고 지운 뒤 요청을 @p status 로 끝냅니다. */
        void finishOperation( IOUringReadOperation* pOperation, AsyncIOStatus status )
        {
            const size_t index = pOperation->_listIndex;
            if ( index + 1 != _listOperation.size() )
            {
                _listOperation[index]             = _listOperation.back();
                _listOperation[index]->_listIndex = index;
            }
            _listOperation.pop_back();
            const shared_ptr<AsyncReadRequest> pRequest = std::move( pOperation->_pRequest );
            sw_delete( pOperation );
            _pQueue->finish( pRequest, status );
        }

        /** @brief 상한까지 큐에서 꺼내 SQE 를 채웁니다. */
        void submitPending()
        {
            while ( true )
            {
                shared_ptr<AsyncReadRequest> pRequest = _pQueue->tryPop();
                if ( pRequest == nullptr )
                    return;

                const AsyncIOStatus prepareStatus = _pQueue->prepare( *pRequest );
                if ( prepareStatus != AsyncIOStatus::Pending )
                {
                    _pQueue->finish( pRequest, prepareStatus );
                    continue;
                }
                if ( pRequest->_size == 0 )
                {
                    _pQueue->finish( pRequest, AsyncIOStatus::Succeeded );
                    continue;
                }
                // 완료 항목이 올 때까지 커널이 연산을 쥔다 — 백엔드 목록이 소유를 맡고 완료 처리(`finishOperation`)가 `sw_delete` 로 푼다.
                IOUringReadOperation* pOperation = make_unique<IOUringReadOperation>().release();
                pOperation->_pRequest            = std::move( pRequest );
                pOperation->_listIndex           = _listOperation.size();
                _listOperation.push_back( pOperation );
                if ( pushReadSqe( pOperation ) == false )
                    return;
            }
        }

        /** @brief 남은 구간의 다음 조각을 SQE 로 채웁니다(제출은 다음 enter). 칸을 얻지 못하면 그 요청을 실패로 끝내고 링을 실패로 둔 뒤 false 입니다. */
        [[nodiscard]] bool pushReadSqe( IOUringReadOperation* pOperation )
        {
            AsyncReadRequest& request    = *pOperation->_pRequest;
            const uint64      remaining  = request._size - request._bytesDone;
            const uint64      chunkBytes = remaining < constant::file::kMaxFileReadChunkBytes ? remaining : constant::file::kMaxFileReadChunkBytes;
            pOperation->_iov.iov_base    = request._result._bytes.data() + request._bytesDone;
            pOperation->_iov.iov_len     = static_cast<size_t>( chunkBytes );

            io_uring_sqe* pSqe = acquireSqe();
            if ( pSqe == nullptr )
            {
                finishOperation( pOperation, AsyncIOStatus::ReadFailed );
                return false;
            }
            pSqe->opcode    = IORING_OP_READV;
            pSqe->fd        = static_cast<int32>( request._pFile->_handle );
            pSqe->off       = request._offset + request._bytesDone;
            pSqe->addr      = reinterpret_cast<uint64>( &pOperation->_iov );
            pSqe->len       = 1;
            pSqe->user_data = reinterpret_cast<uint64>( pOperation );
            commitSqe();
            return true;
        }

        /** @brief eventfd 8 바이트 읽기를 걸어 둡니다. 다른 스레드가 `wake` 하면 이것이 끝나 enter 가 돌아온다. 칸을 얻지 못하면 false 입니다(링 실패). */
        [[nodiscard]] bool armWakeRead()
        {
            io_uring_sqe* pSqe = acquireSqe();
            if ( pSqe == nullptr )
                return false;
            pSqe->opcode      = IORING_OP_READV;
            pSqe->fd          = _eventFd;
            pSqe->off         = 0;
            _wakeIov.iov_base = &_wakeValue;
            _wakeIov.iov_len  = sizeof( _wakeValue );
            pSqe->addr        = reinterpret_cast<uint64>( &_wakeIov );
            pSqe->len         = 1;
            pSqe->user_data   = LinuxAsyncFileIOBackendInternal::kWakeUserData;
            commitSqe();
            return true;
        }

        /**
         * @brief 다음 빈 SQE 를 0 으로 비워 돌려줍니다(링은 이 스레드만 쓴다). 링이 실패했으면 nullptr 이고 `_bRingFailed` 가 선다.
         * @details 큐가 제출한 수를 상한으로 제한해 SQ 는 차지 않는다. 그래도 찼으면(짧은 읽기의 이어 읽기가 몰린 경우) 쌓인 것을 먼저 제출해 슬롯을 낸다.
         *          제출이 다시 할 수 없는 오류를 내면 칸을 덮어쓰지 않는다 — 아직 제출하지 않은 SQE 를 덮으면 그 읽기의 완료가 오지 않는다.
         */
        [[nodiscard]] io_uring_sqe* acquireSqe()
        {
            if ( _bRingFailed )
                return nullptr;
            while ( *_pSqTail - __atomic_load_n( _pSqHead, __ATOMIC_ACQUIRE ) >= _sqEntryCount )
            {
                const int32 result       = LinuxAsyncFileIOBackendInternal::enterRing( _ringFd, _pendingSubmitCount, 0, 0 );
                const bool  bEnterFailed = result < 0 && errno != EINTR && errno != EAGAIN && errno != EBUSY;
                if ( result > 0 )
                    _pendingSubmitCount -= static_cast<uint32>( result ) < _pendingSubmitCount ? static_cast<uint32>( result ) : _pendingSubmitCount;
                else if ( bEnterFailed )
                {
                    SW_LOG_ERROR_ID( "AsyncFileIOSubsystem.IoUringEnterFailed", "io_uring_enter failed while the submission ring was full (errno %#)", errno );
                    _bRingFailed = SW_TRUE;
                    return nullptr;
                }
            }
            const uint32  tail = *_pSqTail;
            io_uring_sqe* pSqe = &_pSqeArray[tail & _sqMask];
            Memory::set( pSqe, 0, sizeof( io_uring_sqe ) );
            return pSqe;
        }

        /** @brief 채운 SQE 를 꼬리에 올립니다 — 커널이 보도록 꼬리는 release 로 씁니다. */
        void commitSqe()
        {
            const uint32 tail              = *_pSqTail;
            _pSqIndexArray[tail & _sqMask] = tail & _sqMask;
            __atomic_store_n( _pSqTail, tail + 1, __ATOMIC_RELEASE );
            ++_pendingSubmitCount;
        }

        /** @brief 끝난 CQE 를 모두 거둡니다. */
        void reapCompletions()
        {
            uint32       head = *_pCqHead;
            const uint32 tail = __atomic_load_n( _pCqTail, __ATOMIC_ACQUIRE );
            while ( head != tail )
            {
                const io_uring_cqe& cqe      = _pCqeArray[head & _cqMask];
                const uint64        userData = cqe.user_data;
                const int32         result   = cqe.res;
                ++head;
                __atomic_store_n( _pCqHead, head, __ATOMIC_RELEASE );

                if ( userData == LinuxAsyncFileIOBackendInternal::kWakeUserData )
                {
                    if ( _bRingFailed == false && armWakeRead() == false )
                        _bRingFailed = SW_TRUE;
                    continue;
                }
                onReadCompleted( reinterpret_cast<IOUringReadOperation*>( userData ), result );
            }
        }

        /** @brief 조각 하나가 끝났습니다(@p result 는 읽은 바이트 또는 -errno). */
        void onReadCompleted( IOUringReadOperation* pOperation, int32 result )
        {
            AsyncReadRequest& request = *pOperation->_pRequest;
            AsyncIOStatus     status  = AsyncIOStatus::ReadFailed;
            if ( result < 0 )
            {
                if ( result == -ECANCELED )
                    status = AsyncIOStatus::Canceled;
                else
                    SW_LOG_ERROR_ID( "AsyncFileIOSubsystem.IoUringReadFailed", "io_uring read failed on '%#' (errno %#)", request._pFile != nullptr ? request._pFile->_path.c_str() : "", -result );
            }
            else
            {
                request._bytesDone += static_cast<uint64>( result );
                const bool bMoreToRead = result > 0 && request._bytesDone < request._size;
                if ( bMoreToRead && _bRingFailed )
                {
                    finishOperation( pOperation, AsyncIOStatus::ReadFailed ); // 링이 실패했다 — 이어 읽기를 걸지 않는다
                    return;
                }
                if ( bMoreToRead && request._bCancelRequested.load( std::memory_order_acquire ) == false )
                {
                    (void)pushReadSqe( pOperation ); // 실패하면 그 안에서 요청을 끝냈다
                    return;
                }
                status = IAsyncFileIOBackend::classifyReadResult( true, request._bytesDone, request._size );
            }
            finishOperation( pOperation, status );
        }

        /** @brief 매핑과 서술자를 놓습니다. */
        void releaseRing()
        {
            if ( _pSqeArray != nullptr )
                munmap( _pSqeArray, _sqeArrayBytes );
            if ( _pCqRing != nullptr && _pCqRing != _pSqRing )
                munmap( _pCqRing, _cqRingBytes );
            if ( _pSqRing != nullptr )
                munmap( _pSqRing, _sqRingBytes );
            _pSqeArray = nullptr;
            _pCqRing   = nullptr;
            _pSqRing   = nullptr;
            if ( _eventFd >= 0 )
                ::close( _eventFd );
            if ( _ringFd >= 0 )
                ::close( _ringFd );
            _eventFd = -1;
            _ringFd  = -1;
        }

    private:
        sw::thread        _thread;
        AsyncFileIOQueue* _pQueue;
        void*             _pSqRing;
        void*             _pCqRing;
        io_uring_sqe*     _pSqeArray;
        uint32*           _pSqHead;
        uint32*           _pSqTail;
        uint32*           _pSqIndexArray;
        uint32*           _pCqHead;
        uint32*           _pCqTail;
        io_uring_cqe*     _pCqeArray;
        size_t            _sqRingBytes;
        size_t            _cqRingBytes;
        size_t            _sqeArrayBytes;
        iovec             _wakeIov;
        uint64            _wakeValue;
        uint32            _sqMask;
        uint32            _cqMask;
        uint32            _sqEntryCount;
        uint32            _pendingSubmitCount;
        uint32            _maxInFlightCount;
        int32             _ringFd;
        int32             _eventFd;
        /// @brief 커널에 건 읽기 연산(소유). 링이 실패하면 이 목록을 모두 끝내야 스레드가 빠져나간다(`failRing`).
        vector<IOUringReadOperation*> _listOperation;
        uint8                         _bRingFailed : 1; ///< 제출이 다시 할 수 없는 오류를 냈다 — 새 SQE 를 채우지 않는다

        /// @brief 링이 실패한 뒤 커널에 걸린 읽기의 완료를 기다리는 시한(ms)입니다. 지나면 링을 닫아 커널이 취소하게 한다.
        static constexpr int64 kFailureReapMilli = 5000;
    };
} // namespace sw
    #endif // SW_HAS_IO_URING

namespace sw
{
    unique_ptr<IAsyncFileIOBackend> IAsyncFileIOBackend::createPlatform( AsyncFileIOQueue& queue, AsyncIOBackendKind kind, uint32 maxInFlightCount )
    {
        if ( kind != AsyncIOBackendKind::Auto && kind != AsyncIOBackendKind::IOUring )
            return nullptr;
    #if defined( SW_HAS_IO_URING )
        return make_unique<IOUringAsyncFileIOBackend>( queue, maxInFlightCount );
    #else
        (void)queue;
        (void)maxInFlightCount;
        return nullptr;
    #endif
    }
} // namespace sw
#endif // SW_PLATFORM_LINUX
