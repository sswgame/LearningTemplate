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
            static void recordSharedAttempt( void* pUser, void* pLock ) { static_cast<DeadlockDetector*>( pUser )->recordSharedLockAttempt( pLock ); }
            static void recordSharedAcquired( void* pUser, void* pLock ) { static_cast<DeadlockDetector*>( pUser )->recordSharedLockAcquired( pLock ); }
            static void recordSharedReleased( void* pUser, void* pLock ) { static_cast<DeadlockDetector*>( pUser )->recordSharedLockReleased( pLock ); }

            /** @brief 대기 사슬을 따라 내려갈 스레드 수 상한입니다. 탐색은 잠금을 잡으려는 스레드의 스택에서 재귀하므로 스레드 수만큼 깊어지면 스택이 넘친다. */
            static constexpr size_t kMaxWaitChainDepth = 256;
        };
    } // namespace

    DeadlockDetector::DeadlockDetector()
        : _bInitialized{ SW_FALSE }
        , _mutex{}
        , _lockObserver{ this,
                         &DeadlockDetectorInternal::recordAttempt,
                         &DeadlockDetectorInternal::recordAcquired,
                         &DeadlockDetectorInternal::recordReleased,
                         &DeadlockDetectorInternal::recordSharedAttempt,
                         &DeadlockDetectorInternal::recordSharedAcquired,
                         &DeadlockDetectorInternal::recordSharedReleased }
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
            _mapLockOwner   = unordered_map<void*, LockOwners>{};
        }

        CallStackCapture::shutdown();
    }

    void DeadlockDetector::recordLockAttempt( void* pLock )
    {
        recordAttempt( pLock, LockAccess::Exclusive );
    }

    void DeadlockDetector::recordLockAcquired( void* pLock )
    {
        recordAcquired( pLock, LockAccess::Exclusive );
    }

    void DeadlockDetector::recordLockReleased( void* pLock )
    {
        recordReleased( pLock );
    }

    void DeadlockDetector::recordSharedLockAttempt( void* pLock )
    {
        recordAttempt( pLock, LockAccess::Shared );
    }

    void DeadlockDetector::recordSharedLockAcquired( void* pLock )
    {
        recordAcquired( pLock, LockAccess::Shared );
    }

    void DeadlockDetector::recordSharedLockReleased( void* pLock )
    {
        recordReleased( pLock );
    }

    /**
     * @brief 락을 얻기 직전에 불려 대기 상태를 기록하고 사이클을 검사합니다.
     */
    void DeadlockDetector::recordAttempt( void* pLock, LockAccess access )
    {
        if ( _bInitialized.load() == false )
            return;
        const ScopedMemoryTag memoryScope{ kMemoryTag };

        std::thread::id tid = std::this_thread::get_id();
        CallStack       currentStack;
        CallStackCapture::capture( currentStack, 3 );

        ScopedLock<mutex> lock{ _mutex };

        ThreadState& state      = _mapThreadState[tid];
        state._threadID         = tid;
        state._pWaitingLock     = pLock;
        state._waitingAccess    = access;
        state._waitingCallStack = currentStack;

        // 순환 대기가 생겼는지 바로 검사한다
        if ( hasCycle( tid, pLock, access ) )
        {
            // hasCycle 안에서 dumpDeadlock() 을 부르고 멈춘다.
        }
    }

    /**
     * @brief 락을 얻었을 때 불려 소유권을 기록합니다.
     */
    void DeadlockDetector::recordAcquired( void* pLock, LockAccess access )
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
            CallStackCapture::capture( acquiredStack, 3 );
            state._mapAcquiredCallStack[pLock] = acquiredStack;
        }

        state._threadID = tid;
        state._listHeldLock.push_back( pLock );
        state._pWaitingLock = nullptr;

        LockOwners& owners = _mapLockOwner[pLock];
        owners._access     = access;
        owners._listThreadID.push_back( tid );
    }

    /**
     * @brief 락을 풀었을 때 불려 소유권을 반납합니다.
     */
    void DeadlockDetector::recordReleased( void* pLock )
    {
        if ( _bInitialized.load() == false )
            return;
        const ScopedMemoryTag memoryScope{ kMemoryTag };

        std::thread::id tid = std::this_thread::get_id();

        ScopedLock<mutex> lock{ _mutex };
        const auto        stateIt = _mapThreadState.find( tid );
        if ( stateIt != _mapThreadState.end() )
        {
            ThreadState& state = stateIt->second;
            VectorUtil::removeSingle( state._listHeldLock, pLock );
            state._mapAcquiredCallStack.erase( pLock );
            // 쥔 것도 기다리는 것도 없는 스레드는 항목을 지운다. 끝난 스레드의 항목이 쌓이지 않고, 다시 쓰인 스레드 ID 가 옛 스택을 물려받지 않는다.
            if ( state._listHeldLock.empty() && state._pWaitingLock == nullptr )
                _mapThreadState.erase( stateIt );
        }

        const auto ownersIt = _mapLockOwner.find( pLock );
        if ( ownersIt == _mapLockOwner.end() )
            return;
        VectorUtil::removeSingle( ownersIt->second._listThreadID, tid );
        if ( ownersIt->second._listThreadID.empty() )
            _mapLockOwner.erase( ownersIt );
    }

    /**
     * @brief 대기 그래프(wait-for graph)에서 시작 스레드부터 막는 주인들을 따라가며 순환이 있는지 판정합니다.
     */
    bool DeadlockDetector::hasCycle( std::thread::id startThreadID, void* pLockRequested, LockAccess access )
    {
        vector<std::thread::id> listPath;
        listPath.push_back( startThreadID );
        if ( findCycle( startThreadID, pLockRequested, access, listPath ) == false )
            return false;
        dumpDeadlock( listPath );
        return true;
    }

    bool DeadlockDetector::findCycle( std::thread::id startThreadID, void* pLock, LockAccess access, vector<std::thread::id>& inoutPath ) const
    {
        const auto ownersIt = _mapLockOwner.find( pLock );
        // 이 락을 가진 스레드가 없거나, 공유 요청이 공유 주인들만 만났으면 기다리지 않는다
        if ( ownersIt == _mapLockOwner.end() )
            return false;
        if ( access == LockAccess::Shared && ownersIt->second._access == LockAccess::Shared )
            return false;

        for ( const std::thread::id ownerThread : ownersIt->second._listThreadID )
        {
            if ( ownerThread == startThreadID || VectorUtil::contains( inoutPath, ownerThread ) )
            {
                // 대기 체인이 시작 스레드로 돌아왔거나 체인 안에서 순환이 생겼다. 교착 상태가 확정됐다.
                inoutPath.push_back( ownerThread );
                return true;
            }

            const auto stateIt = _mapThreadState.find( ownerThread );
            if ( stateIt == _mapThreadState.end() || stateIt->second._pWaitingLock == nullptr )
                continue; // 이 주인은 다른 락을 기다리지 않는다 — 언젠가 푼다
            // shortcut: 상한보다 긴 사슬 끝의 사이클은 보고하지 않는다. 스레드 수백이 한 줄로 막히는 실행이 생기면 반복 탐색으로 바꾼다.
            if ( inoutPath.size() >= DeadlockDetectorInternal::kMaxWaitChainDepth )
                continue;

            inoutPath.push_back( ownerThread );
            if ( findCycle( startThreadID, stateIt->second._pWaitingLock, stateIt->second._waitingAccess, inoutPath ) )
                return true;
            inoutPath.pop_back();
        }
        return false;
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
