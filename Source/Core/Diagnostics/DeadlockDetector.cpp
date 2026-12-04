#include "pch.h"

#include "Core/Diagnostics/DeadlockDetector.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Diagnostics/CallStackCapture.h"
#include "Core/String/StringBuilder.h"

#if defined( SW_DO_CHECKS )
namespace sw
{
    namespace
    {
        /** @brief 잠금 관찰자 함수 표가 부르는 받이입니다. `pUser` 는 검출기다. */
        struct DeadlockDetectorInternal
        {
            static void recordAttempt( void* pUser, void* pLock ) { static_cast<DeadlockDetector*>( pUser )->recordLockAttempt( pLock ); }
            static void recordAcquired( void* pUser, void* pLock ) { static_cast<DeadlockDetector*>( pUser )->recordLockAcquired( pLock ); }
            static void recordReleased( void* pUser, void* pLock ) { static_cast<DeadlockDetector*>( pUser )->recordLockReleased( pLock ); }
        };
    } // namespace

    DeadlockDetector::DeadlockDetector()
        : _bInitialized{ SW_FALSE }
        , _mutex{}
        , _lockObserver{ this, &DeadlockDetectorInternal::recordAttempt, &DeadlockDetectorInternal::recordAcquired, &DeadlockDetectorInternal::recordReleased }
        , _mapThreadState{}
        , _mapLockOwner{}
    {
    }

    DeadlockDetector::~DeadlockDetector()
    {
        shutdown();
    }

    /**
     * @brief 데드락 탐지기를 초기화하고 활성 탐지기로 등록합니다.
     */
    void DeadlockDetector::initialize()
    {
        if ( _bInitialized.exchange( true ) )
            return;

        CallStackCapture::initialize();

        _lockObserverRegistration = mutex::registerLockObserver( &_lockObserver );
    }

    /**
     * @brief 데드락 탐지기를 끄고 전역 등록을 해제합니다.
     */
    void DeadlockDetector::shutdown()
    {
        if ( _bInitialized.exchange( false ) == false )
            return;

        _lockObserverRegistration.reset();
        {
            // 꺼진 탐지기는 표를 쥘 까닭이 없다 — 저장소까지 놓는다(케이스 밖에 사는 테스트 탐지기의 표가 종료 누수 보고에 찍혔다).
            ScopedLock<mutex> lock{ _mutex };
            _mapThreadState = unordered_map<std::thread::id, ThreadState>{};
            _mapLockOwner   = unordered_map<void*, std::thread::id>{};
        }

        CallStackCapture::shutdown();
    }

    /**
     * @brief 락을 얻기 직전에 불려 대기 상태를 기록하고 사이클을 검사합니다.
     */
    void DeadlockDetector::recordLockAttempt( void* pLock )
    {
        if ( _bInitialized.load() == false )
            return;
        const ScopedMemoryTag memoryScope{ kMemoryTag };

        std::thread::id tid = std::this_thread::get_id();
        CallStack       currentStack;
        CallStackCapture::capture( currentStack, 2 );

        ScopedLock<mutex> lock{ _mutex };

        ThreadState& state      = _mapThreadState[tid];
        state._threadID         = tid;
        state._pWaitingLock     = pLock;
        state._waitingCallStack = currentStack;

        // 순환 대기가 생겼는지 바로 검사한다
        if ( hasCycle( tid, pLock ) )
        {
            // hasCycle 안에서 dumpDeadlock() 을 부르고 멈춘다.
        }
    }

    /**
     * @brief 락을 얻었을 때 불려 소유권을 기록합니다.
     */
    void DeadlockDetector::recordLockAcquired( void* pLock )
    {
        if ( _bInitialized.load() == false )
            return;
        const ScopedMemoryTag memoryScope{ kMemoryTag };

        const std::thread::id tid = std::this_thread::get_id();

        ScopedLock<sw::mutex> lock{ _mutex };
        ThreadState&          state = _mapThreadState[tid];

        // `lock()` 은 바로 앞에서 recordLockAttempt 로 이 락을 기다린다고 적어 두므로, 그때 캡처한 스택이 곧 획득 지점의
        // 스택이다. 그래서 다시 캡처하지 않는다. 하지만 `try_lock()` 에는 그 단계가 없다(기다리지 않으니 사이클 검사를 할
        // 이유도 없다). 그 경로에서 앞서 캡처한 스택을 그대로 쓰면 데드락 덤프의 "Acquired at" 이 전혀 다른 락을 잡던 곳을 가리킨다.
        // 탐지기의 유일한 쓸모가 "어디서 잡았는가" 인데 바로 거기서 틀린 정보를 주게 된다. 그래서 기다린 락이 이 락일 때만
        // 재사용하고, 아니면 여기서 캡처한다. (판단에 쓰는 `_mapThreadState` 는 이 락 안에서만 만진다. 밖에서 `operator[]` 로
        // 들여다보는 것 자체가 공유 맵에 대한 쓰기다.)
        if ( state._pWaitingLock == pLock )
        {
            state._mapAcquiredCallStack[pLock] = state._waitingCallStack;
        }
        else
        {
            CallStack acquiredStack;
            CallStackCapture::capture( acquiredStack, 2 );
            state._mapAcquiredCallStack[pLock] = acquiredStack;
        }

        state._threadID = tid;
        state._listHeldLock.push_back( pLock );
        state._pWaitingLock = nullptr;

        _mapLockOwner[pLock] = tid;
    }

    /**
     * @brief 락을 풀었을 때 불려 소유권을 반납합니다.
     */
    void DeadlockDetector::recordLockReleased( void* pLock )
    {
        if ( _bInitialized.load() == false )
            return;
        const ScopedMemoryTag memoryScope{ kMemoryTag };

        std::thread::id tid = std::this_thread::get_id();

        ScopedLock<mutex> lock{ _mutex };
        ThreadState&      state = _mapThreadState[tid];

        VectorUtil::removeSingle( state._listHeldLock, pLock );
        state._mapAcquiredCallStack.erase( pLock );

        _mapLockOwner.erase( pLock );
    }

    /**
     * @brief 대기 그래프(wait-for graph)에서 시작 스레드부터 대기 체인을 따라가며 순환이 있는지 판정합니다.
     */
    bool DeadlockDetector::hasCycle( std::thread::id startThreadID, void* pLockRequested )
    {
        vector<std::thread::id> listPath;
        std::thread::id         currentThread = startThreadID;
        void*                   pCurrentLock  = pLockRequested;

        while ( true )
        {
            listPath.push_back( currentThread );

            auto ownerIt = _mapLockOwner.find( pCurrentLock );
            if ( ownerIt == _mapLockOwner.end() )
            {
                // 이 락을 가진 스레드가 없으면 데드락이 아니다
                return false;
            }

            std::thread::id ownerThread = ownerIt->second;
            if ( ownerThread == startThreadID || VectorUtil::contains( listPath, ownerThread ) )
            {
                // 대기 체인이 시작 스레드로 돌아왔거나 체인 안에서 순환이 생겼다. 교착 상태가 확정됐다.
                listPath.push_back( ownerThread );
                dumpDeadlock( listPath );
                return true;
            }

            auto stateIt = _mapThreadState.find( ownerThread );
            if ( stateIt == _mapThreadState.end() || stateIt->second._pWaitingLock == nullptr )
            {
                // 락을 가진 스레드가 다른 락을 기다리지 않으므로 체인이 끝난다
                return false;
            }

            // 락을 가진 스레드가 기다리는 다음 락으로 따라간다
            currentThread = ownerThread;
            pCurrentLock  = stateIt->second._pWaitingLock;
        }
    }

    /**
     * @brief 교착 상태에 걸린 모든 스레드와 락의 콜 스택을 자세히 출력하고 디버거에서 멈춥니다.
     */
    void DeadlockDetector::dumpDeadlock( const vector<std::thread::id>& listCycle )
    {
        const ScopedLeafLockExemption             exemption; // 검출기의 보고는 잠금 상태 자체를 알리는 글이라 잎 잠금 규칙 밖이다
        StringBuilder<constant::buffer::kMax8192> builder;
        builder.append( "\n=======================================================\n" );
        builder.append( "[FATAL ERROR] DEADLOCK DETECTED!\n" );
        builder.append( "=======================================================\n" );
        builder.appendFormat( "Cycle size: %# threads involved.\n\n", static_cast<int32>( listCycle.size() ) );

        for ( size_t cycleIndex = 0; cycleIndex < listCycle.size(); ++cycleIndex )
        {
            std::thread::id tid   = listCycle[cycleIndex];
            ThreadState&    state = _mapThreadState[tid];

            uint32 tidHash = static_cast<uint32>( std::hash<std::thread::id>{}( tid ) );
            builder.appendFormat( "Thread [%#] is waiting for lock at address: %#\n", tidHash,
                                  reinterpret_cast<uintptr_t>( state._pWaitingLock ) );
            builder.append( "  Waiting Call Stack:\n" );
            builder.append( CallStackCapture::symbolize( state._waitingCallStack ) );
            builder.append( "\n" );

            builder.appendFormat( "  But it currently holds %# locks:\n", static_cast<int32>( state._listHeldLock.size() ) );
            for ( void* pHeld : state._listHeldLock )
            {
                builder.appendFormat( "    - Lock at address: %#\n", reinterpret_cast<uintptr_t>( pHeld ) );
                builder.append( "    - Acquired at Call Stack:\n" );
                builder.append( CallStackCapture::symbolize( state._mapAcquiredCallStack[pHeld] ) );
                builder.append( "\n" );
            }
            builder.append( "-------------------------------------------------------\n" );
        }

        SW_LOG_ERROR_ID( "Deadlock.Detected", "%#", builder.c_str() );
        SW_ASSERT( false && "deadlock detected - see the log above" ); // 테스트는 단언 가로채기로 센다
    }

} // namespace sw
#endif
