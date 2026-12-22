/**
 * @file IAsyncFileIOBackend.h
 * @brief `AsyncFileIOSubsystem` 의 안쪽 — 요청 상태 · 우선순위 큐 · 백엔드 계약입니다. 백엔드(스레드 풀 · IOCP · io_uring)와 매니저만 include 합니다.
 * @details 큐가 정책(우선순위 · 동시 진행 상한 · 취소 · 파일 열기와 버퍼 준비 · 완료 전달)을 모두 맡고, 백엔드는 "꺼내서 OS 에 제출하고, 끝나면 알린다"
 *          만 합니다. 그래서 백엔드를 하나 더 붙여도 정책은 그대로입니다.
 */
#pragma once
#include "Core/Base/StdHeaders.h"
#include "Core/Concurrency/Futex.h"
#include "Core/Concurrency/OnceInit.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/array.h"
#include "Core/Container/deque.h"
#include "Core/File/PlatformFileUtil.h"
#include "Core/Memory/MemoryTag.h"
#include "Core/Task/TaskHandle.h"

#include "Foundation/File/AsyncFileIOSubsystem.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"

#include <condition_variable>

namespace sw
{
    /**
     * @struct AsyncOpenFile
     * @brief 열린 OS 파일 하나의 공유 상태입니다(`AsyncFileHandle` 사본과 진행 중인 요청이 함께 참조한다). 마지막 소유자가 닫습니다.
     */
    struct AsyncOpenFile
    {

        string           _path;       ///< 연 경로(로그용)
        uint64           _size;       ///< 열 때 측정한 크기(구간이면 그 길이)
        uint64           _baseOffset; ///< OS 파일 안에서 이 파일이 시작하는 위치. 보통 0 이고, 묶음 안 구간(APK 안 저장된 팩, `openNativeRange`)이면 그 시작
        NativeFileHandle _handle;     ///< OS 핸들(Windows HANDLE · POSIX fd)
        /**
         * @brief (Windows) 이 핸들을 묶은 완료 포트입니다. 핸들 하나는 포트 하나에만 묶이므로, 다른 매니저의 포트에 묶였으면 그 매니저는
         *        이 파일을 동기로 읽습니다. 묶다가 실패하면 `kUnbindablePort` 입니다.
         */
        atomic<void*> _pBoundPort;
        /** @brief 메모리에 든 파일이면 그 바이트입니다(`_handle` 은 없다). 큐의 `prepare` 가 OS 에 넘기지 않고 옮겨 끝낸다 — 세 백엔드가 몰라도 된다. */
        shared_ptr<const vector<uint8>> _pMemoryBytes;
        /** @brief 이미 연 핸들을 넘겨받습니다. @p baseOffset 부터 @p size 바이트가 이 파일이다. */
        AsyncOpenFile( NativeFileHandle handle, uint64 baseOffset, uint64 size, string path );
        /** @brief 메모리에 든 파일입니다. */
        AsyncOpenFile( shared_ptr<const vector<uint8>> pMemoryBytes, string path );
        /** @brief 핸들을 닫습니다. */
        ~AsyncOpenFile();

        /** @brief 복사를 금지합니다(핸들을 두 번 닫는다). */
        AsyncOpenFile( const AsyncOpenFile& ) = delete;
        /** @brief 복사 대입을 금지합니다. */
        AsyncOpenFile& operator=( const AsyncOpenFile& ) = delete;
    };
} // namespace sw

namespace sw
{
    /** @brief 요청 하나가 어디쯤 있는지입니다. */
    ENUM()
    enum class AsyncReadState : uint8
    {
        Queued,     ///< 큐에서 기다린다(취소하면 OS 에 넘기지 않는다)
        InFlight,   ///< 백엔드가 꺼냈다(열기 · 읽기 중)
        Delivering, ///< 결과가 정해졌고 완료 콜백을 부르는 중이다
        Done,       ///< 완료 콜백까지 끝났다
    };

    /**
     * @struct AsyncReadRequest
     * @brief 읽기 요청 하나의 상태입니다. 큐 · 백엔드 · `AsyncReadHandle` 이 함께 듭니다.
     */
    struct AsyncReadRequest
    {

        DiskPath                  _path;       ///< 열 경로(`_pFile` 이 있으면 쓰지 않는다. `_onOpen` 이 있으면 그 콜백에 넘긴다)
        AsyncFileOpenDelegate     _onOpen;     ///< 파일을 여는 콜백(있으면 `prepare` 가 `_path` 를 넘겨 부르고 바로 놓는다)
        shared_ptr<AsyncOpenFile> _pFile;      ///< 이미 연 파일. 없으면 백엔드가 `prepare` 에서 연다
        AsyncReadCompleteDelegate _onComplete; ///< 완료 콜백
        AsyncReadResult           _result;     ///< 결과(바이트 · 상태)
        AsyncFileIOQueue*         _pQueue;     ///< 기다리기에 쓰는 큐(요청이 끝나기 전에는 큐가 살아 있다 — `shutdown` 이 모두 기다린다)
        uint64                    _offset;     ///< 구간 시작 — `AsyncFileIOQueue::prepare` 뒤에는 OS 파일 안 위치(파일의 `_baseOffset` 을 더한 것)다
        uint64                    _size;       ///< 구간 크기(`ByteRange::kToEnd` 는 `prepare` 가 실제 크기로 바꾼다)
        uint64                    _bytesDone;  ///< 백엔드가 지금까지 읽은 바이트(짧은 읽기를 이어 읽는다)
        atomic<AsyncReadState>    _state;
        atomic<AsyncIOStatus>     _doneStatus; ///< 완료 콜백까지 끝난 뒤의 상태(그 전에는 Pending)
        atomic<bool>              _bCancelRequested;
        /// 완료 전달을 누가 실행하는가 — 0 아직 없음, 1 태스크로 냈다(아직 안 돌았다), 2 누군가 집었다. 태스크와 기다리는 쪽 가운데 먼저 집은 하나만 돈다(`AsyncFileIOQueue::claimDelivery`)
        atomic<uint8> _deliveryClaim;
        Priority      _priority;
        MemoryTag     _memoryTag; ///< 요청한 스레드의 태그 — 버퍼 할당과 완료 콜백이 이 태그로 센다
        /**
         * @brief `_state` 가 `Done` 이 되면 알리는 이 요청만의 신호입니다(`AsyncReadHandle::waitFor` 가 여기서 잠든다).
         * @details 큐의 잠금 · 조건 변수를 쓰지 않는다 — 완료마다 모든 대기자(큐를 기다리는 IO 스레드 · 다른 요청의 대기자)를 깨우지 않게. 기다리는 쪽이 없으면 알림은 원자 읽기 하나다.
         */
        FutexBroadcast _doneSignal;
        /** @brief 빈 요청입니다. 매니저가 채웁니다. */
        AsyncReadRequest();

        /** @brief OS 에 걸 다음 조각의 바이트입니다(남은 구간을 `constant::file::kMaxFileReadChunkBytes` 로 자른다). */
        uint64 computeNextChunkBytes() const;
        /** @brief 방금 끝난 조각이 @p lastTransferredBytes 를 읽었을 때 이어 읽을 구간이 남았으면 true 입니다(0 바이트면 파일 끝이라 멈춘다). */
        bool hasMoreToRead( uint64 lastTransferredBytes ) const { return lastTransferredBytes > 0 && _bytesDone < _size; }
    };
} // namespace sw

namespace sw
{
    class AsyncFileIOQueue;
    class thread;

    /**
     * @class IAsyncFileIOBackend
     * @brief OS 에 읽기를 거는 쪽의 계약입니다. 큐(`AsyncFileIOQueue`)에서 꺼내(`tryPop` · `waitPop`) 준비하고(`prepare`) 읽은 뒤 알립니다(`finish`).
     * @details 플랫폼 구현은 이미 컴파일 때 고른다(`createPlatform` 을 플랫폼 폴더 .cpp 하나가 정의). 가상 계약이 남는 까닭은 한 바이너리에 구현 둘이
     *          함께 링크되어 실행 중에 고르기 때문이다. 리눅스 io_uring 은 커널 설정이나 seccomp(Docker 기본 프로필)에 막히면 `start` 가 실패해
     *          스레드 풀로 내려가고, 테스트는 한 프로세스에서 플랫폼 것과 스레드 풀(`AsyncIOBackendKind::ThreadPool`)을 함께 돌린다.
     */
    class IAsyncFileIOBackend
    {
    public:
        // 백엔드를 만드는 곳입니다. 플랫폼 것(`createPlatform`)은 그 플랫폼 폴더의 `.cpp` 하나가 정의합니다.
        /** @brief 스레드 풀 백엔드입니다(어디서나). */
        static unique_ptr<IAsyncFileIOBackend> createThreadPool( AsyncFileIOQueue& queue, uint32 threadCount );
        /**
         * @brief 플랫폼 백엔드입니다(Windows IOCP · 리눅스 io_uring). 시작하지 않은 채 돌려줍니다.
         * @param kind `Auto` 면 그 플랫폼 것, 그 플랫폼에 없는 종류면 nullptr
         */
        static unique_ptr<IAsyncFileIOBackend> createPlatform( AsyncFileIOQueue& queue, AsyncIOBackendKind kind, uint32 maxInFlightCount );
        /** @brief 읽은 바이트 수와 OS 결과로 요청 결과를 정합니다(짧게 끝났으면 파일 끝 — `OutOfRange`). */
        static AsyncIOStatus classifyReadResult( bool bReadSucceeded, uint64 bytesDone, uint64 bytesRequested );
        /** @brief 플랫폼 백엔드(IOCP · io_uring)가 실패한 뒤 OS 에 걸린 읽기가 놓이기를 기다리는 시한입니다. 지나면 남은 연산 · 버퍼를 새게 두고 실패로 끝낸다(종료가 무기한 멈추지 않게). */
        static constexpr Duration kFailureReap = Duration::fromSeconds( 5 );

        virtual ~IAsyncFileIOBackend() = default;

        /** @brief IO 스레드를 띄웁니다. 이 플랫폼 · 커널에서 쓸 수 없으면 false 입니다(그때 매니저가 스레드 풀로 내려간다). */
        [[nodiscard]] virtual bool start() = 0;
        /** @brief 큐가 멈춘 뒤(`requestStop`) 불립니다. OS 에 걸린 요청이 모두 끝나면 스레드를 내립니다. */
        virtual void stop() = 0;
        /** @brief 큐에 새 요청이 들어왔거나 멈추라는 신호입니다. 아무 스레드에서나 불립니다. */
        virtual void wake() = 0;
        /** @brief 백엔드 종류입니다. */
        virtual AsyncIOBackendKind getKind() const = 0;

    protected:
        /** @brief IO 스레드 하나를 쓰는 백엔드(IOCP · io_uring)의 `stop` 입니다. 스레드가 있으면 깨워(`wake`) 합류합니다. */
        void wakeAndJoin( thread& ioThread );
    };
} // namespace sw

namespace sw
{
    /**
     * @class AsyncFileIOQueue
     * @brief 우선순위 큐 · 동시 진행 상한 · 취소 · 준비 · 완료 전달입니다. 모든 백엔드가 같은 정책을 씁니다.
     */
    class AsyncFileIOQueue
    {
    public:
        /** @brief 설정의 상한 · 태스크 매니저를 받습니다. */
        explicit AsyncFileIOQueue( const AsyncFileIODesc& settings );

        /** @brief 새 요청이 들어올 때 백엔드를 깨우는 콜백을 겁니다. 백엔드의 I/O 스레드를 띄우기(`start`) 전에 부른다 — 그 스레드가 `stopForBackendFailure` 로 읽는다. */
        void setWakeDelegate( const Delegate<void()>& wakeDelegate ) { _wakeDelegate.set( wakeDelegate ); }
        /** @brief 건 콜백을 풉니다. 띄우지 못한 백엔드를 버리고 다른 백엔드로 바꿀 때만 쓴다(그 백엔드의 스레드는 없다). */
        void resetWakeDelegate() { _wakeDelegate.reset(); }

        /**
         * @brief 요청을 넣습니다. 넣었으면 `Pending` 입니다. 멈췄으면 그 까닭(`ShutDown` · 백엔드가 죽었으면 `ReadFailed`)이고 요청은 그대로입니다 — 부르는 쪽이
         *        그 결과로 바로 끝낸다(`completeDetached`).
         */
        [[nodiscard]] AsyncIOStatus push( const shared_ptr<AsyncReadRequest>& pRequest );
        /** @brief 큐에 넣지 못한(시작 전 · 내리는 중 · 경로 없음) 요청을 @p status 로 바로 끝냅니다. 완료 콜백은 부른 스레드에서 돕니다. */
        static void completeDetached( const shared_ptr<AsyncReadRequest>& pRequest, AsyncIOStatus status );
        /** @brief 취소합니다(`AsyncReadHandle::cancel` 의 설명). */
        bool cancel( const shared_ptr<AsyncReadRequest>& pRequest );

        /** @brief 가장 급한 요청을 꺼냅니다. 진행 중인 수가 상한이거나 큐가 비었으면 nullptr 입니다(IOCP · io_uring). */
        shared_ptr<AsyncReadRequest> tryPop();
        /** @brief 요청이 올 때까지 기다려 꺼냅니다. 멈추는 중이고 큐가 비면 nullptr 입니다(스레드 풀). */
        shared_ptr<AsyncReadRequest> waitPop();

        /**
         * @brief 꺼낸 요청을 읽을 수 있게 합니다 — 파일을 열고(없으면), 구간을 파일 크기에 맞춰 보고, 버퍼를 요청자의 태그로 잡습니다.
         * @return 읽을 준비가 됐으면 `Pending`, 아니면 실패 결과(그대로 `finish` 에 넘긴다)
         */
        AsyncIOStatus prepare( AsyncReadRequest& request ) const;
        /**
         * @brief 백엔드가 읽기를 끝냈습니다. 동시 진행 슬롯을 반납하고 완료를 전달합니다(태스크 매니저가 있으면 그 워커에서).
         * @details 취소가 요청됐으면 결과를 버리고 `Canceled` 로 바꿉니다. 성공이 아니면 바이트를 비웁니다.
         */
        void finish( const shared_ptr<AsyncReadRequest>& pRequest, AsyncIOStatus status );

        /** @brief 멈춥니다 — 새 요청을 받지 않고 큐에 남은 것을 `Canceled` 로 끝낸 뒤 백엔드를 깨웁니다. */
        void requestStop();
        /**
         * @brief 백엔드의 IO 스레드가 더 일할 수 없습니다(완료 포트 · io_uring 실패). 큐에 남은 것과 뒤에 오는 요청을 `ReadFailed` 로 바로 끝냅니다.
         * @details 이것 없이 IO 스레드만 나가면 큐는 요청을 계속 받아 아무도 꺼내지 않아 영영 끝나지 않는다(`waitIdle` · 로딩 화면이 멈춘다).
         *          OS 에 이미 건 요청은 OS 가 `OVERLAPPED` · 버퍼를 쥐고 있어 여기서 끝내지 않는다.
         */
        void stopForBackendFailure();
        /** @brief 멈추는 중이면 true 입니다. */
        bool isStopping() const;
        /** @brief 백엔드가 꺼내 아직 `finish` 하지 않은 요청 수입니다. */
        uint32 getInFlightCount() const;
        /** @brief 완료 콜백까지 끝나지 않은 요청 수입니다. */
        uint32 getOutstandingCount() const;
        /** @brief 모든 요청이 끝날 때까지 기다립니다. */
        void waitIdle() const;
        /**
         * @brief 태스크로 실은 완료 전달이 모두 끝날 때까지 기다린 뒤 모든 요청이 끝나기를 기다립니다(종료 경로 — 백엔드를 멈춘 뒤 부른다).
         * @details 전달 태스크는 큐(`this`)를 쥔다. 기한을 두고 포기하지 않는다 — `waitStage( stage, owner )` 가 오래 걸리면 남은 태스크를 주기적으로 남긴다.
         */
        void waitDeliveriesForShutdown() const;
        /**
         * @brief 태스크로 낸 완료 전달이 아직 돌지 않았으면 이 스레드에서 집어 실행합니다. 이미 누군가 집었으면 아무것도 하지 않습니다.
         * @details 기다리는 쪽(`AsyncReadHandle::waitFor`)이 잠들기 전에 부른다 — 태스크 워커가 모두 읽기를 기다리며 막히면 전달 태스크를 돌릴 워커가 없어
         *          교착했다(기동 직후 텍스처 로드 열다섯, shooter3d dx11). 언리얼 TaskGraph 의 "기다리며 돕기" 와 같은 자리를 이 요청 하나로 좁혔다.
         */
        void claimDelivery( const shared_ptr<AsyncReadRequest>& pRequest );

    private:
        /** @brief 결과를 정한 요청의 완료를 전달합니다. 태스크 매니저가 있으면 그 워커에서, 없으면 이 스레드에서. */
        void deliver( const shared_ptr<AsyncReadRequest>& pRequest );
        /** @brief 완료 콜백을 부르고 요청을 끝난 것으로 표시합니다. */
        void runDelivery( const shared_ptr<AsyncReadRequest>& pRequest );
        /** @brief 새 요청을 @p stopStatus 로 거절하게 하고 큐에 남은 것을 @p queuedStatus 로 끝낸 뒤 백엔드를 깨웁니다(`requestStop` · `stopForBackendFailure`). */
        void stop( AsyncIOStatus stopStatus, AsyncIOStatus queuedStatus );
        /** @brief 가장 급한 `Queued` 요청을 꺼내 진행 중으로 올립니다. 취소로 남은 칸은 버리며 지나간다. 없으면 nullptr 입니다. */
        shared_ptr<AsyncReadRequest> popQueuedLocked() SW_REQUIRES_LOCK( _mutex );

    private:
        mutable mutex _mutex;
        /** @brief 큐에 요청이 들어왔거나 멈춘다 — `waitPop`(스레드 풀 IO 스레드)만 기다린다. 요청별 완료 대기는 요청의 `_doneSignal` 이다. */
        mutable std::condition_variable_any _queueCv;
        /** @brief 끝나지 않은 요청 수가 0 이 됐다 — `waitIdle` 만 기다린다. 0 이 될 때만 알린다. */
        mutable std::condition_variable_any                                        _idleCv;
        array<deque<shared_ptr<AsyncReadRequest>>, PriorityInfo::kCount> _arrQueue SW_GUARDED_BY( _mutex );
        OnceInit<Delegate<void()>>                                                 _wakeDelegate;     ///< 백엔드가 I/O 스레드를 띄우기 전에 한 번 정한다
        TaskSubsystem* const                                                       _pTaskManager;     ///< 생성자에서 받는다(설정의 태스크 매니저)
        const uint32                                                               _maxInFlightCount; ///< 생성자에서 정한다
        uint32 _inFlightCount                                                      SW_GUARDED_BY( _mutex );
        uint32 _outstandingCount                                                   SW_GUARDED_BY( _mutex );
        bool _bStopping                                                            SW_GUARDED_BY( _mutex );
        AsyncIOStatus _stopStatus                                                  SW_GUARDED_BY( _mutex ); ///< 멈춘 뒤 새 요청의 결과(`ShutDown` · `ReadFailed`)
        /** @brief 태스크로 실은 완료 전달 전부입니다. 생성자에서 만든다 — 전달은 여러 I/O 스레드가 내므로 그 뒤에는 원자 `addTask` 만 한다. */
        TaskStageHandle _deliveryStage;
    };
} // namespace sw

namespace sw
{
    /**
     * @class AsyncReadOperationList
     * @brief 플랫폼 백엔드(IOCP · io_uring)가 OS 에 건 읽기 연산을 소유하는 목록입니다. IO 스레드만 만집니다.
     * @details OS 가 완료를 알릴 때까지 연산의 주소가 움직이면 안 되어 하나씩 힙에 둔다. @p TOperation 은 `_pRequest` · `_listIndex` · `_abandonedBytes` 를 가진다.
     *          기반 클래스로 묶지 않는 까닭은 IOCP 연산의 맨 앞이 `OVERLAPPED` 여야 완료 패킷의 포인터에서 연산을 되찾기 때문이다.
     */
    template <class TOperation>
    class AsyncReadOperationList
    {
    public:
        explicit AsyncReadOperationList( AsyncFileIOQueue& queue )
            : _pQueue{ &queue }
            , _listOperation{}
        {
        }

        /** @brief 남은 연산은 OS 가 아직 쥐고 있을 수 있어 지우지 않고 새게 둔다(`abandonAll` 과 같은 규칙, 해제된 메모리에 OS 가 쓰는 것보다 낫다). */
        ~AsyncReadOperationList()
        {
            for ( unique_ptr<TOperation>& pOperation : _listOperation )
            {
                (void)pOperation.release();
            }
        }

        AsyncReadOperationList( const AsyncReadOperationList& )            = delete;
        AsyncReadOperationList& operator=( const AsyncReadOperationList& ) = delete;

        /** @brief 요청 하나의 연산을 만들어 목록에 넣습니다. OS 가 완료를 알릴 때까지 목록이 소유하고 `finish` 가 지웁니다. */
        TOperation* add( shared_ptr<AsyncReadRequest> pRequest )
        {
            unique_ptr<TOperation> pOperation = make_unique<TOperation>();
            pOperation->_pRequest             = std::move( pRequest );
            pOperation->_listIndex            = _listOperation.size();
            _listOperation.push_back( std::move( pOperation ) );
            return _listOperation.back().get();
        }

        /** @brief 연산을 목록에서 빼고 지운 뒤 요청을 @p status 로 끝냅니다. */
        void finish( TOperation* pOperation, AsyncIOStatus status )
        {
            const size_t           index  = pOperation->_listIndex;
            unique_ptr<TOperation> pOwned = std::move( _listOperation[index] );
            if ( index + 1 != _listOperation.size() )
            {
                _listOperation[index]             = std::move( _listOperation.back() );
                _listOperation[index]->_listIndex = index;
            }
            _listOperation.pop_back();
            const shared_ptr<AsyncReadRequest> pRequest = std::move( pOwned->_pRequest );
            pOwned.reset();
            _pQueue->finish( pRequest, status );
        }

        /**
         * @brief OS 가 아직 놓지 않은 연산을 모두 버리고 요청을 `ReadFailed` 로 끝냅니다. 백엔드가 실패한 뒤 시한까지 기다려도 남은 것에 씁니다(IOCP `failPort` · io_uring `failRing`).
         * @details OS 가 나중에 연산(OVERLAPPED · iovec)과 버퍼에 쓸 수 있어 둘 다 지우지 않고 일부러 새게 둔다. 해제된 메모리에 쓰이는 것보다 낫다.
         *          요청을 끝내면 결과 버퍼를 비우므로, 버퍼는 먼저 연산(`_abandonedBytes`)으로 옮긴다(벡터 이동은 버퍼 주소를 바꾸지 않는다).
         */
        void abandonAll()
        {
            for ( unique_ptr<TOperation>& pOperation : _listOperation )
            {
                const shared_ptr<AsyncReadRequest> pRequest = std::move( pOperation->_pRequest );
                pOperation->_abandonedBytes                 = std::move( pRequest->_result._bytes );
                _pQueue->finish( pRequest, AsyncIOStatus::ReadFailed );
                (void)pOperation.release(); // OS 가 아직 쓸 수 있어 일부러 새게 둔다(위 설명)
            }
            _listOperation.clear();
        }

        bool        empty() const { return _listOperation.empty(); }
        size_t      size() const { return _listOperation.size(); }
        TOperation* operator[]( size_t index ) const { return _listOperation[index].get(); }
        TOperation* back() const { return _listOperation.back().get(); }

    private:
        AsyncFileIOQueue*              _pQueue;
        vector<unique_ptr<TOperation>> _listOperation;
    };
} // namespace sw
