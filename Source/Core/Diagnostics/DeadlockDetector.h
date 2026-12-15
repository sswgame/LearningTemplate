/**
 * @file DeadlockDetector.h
 * @brief 런타임 콜 스택 기반 데드락 사이클 탐지기입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Diagnostics/CallStackCapture.h"
#include "Core/Memory/MemoryTag.h"

#if defined( SW_DO_CHECKS )
namespace sw
{
    // ------------------------------------------------------------------------------
    // 1) DeadlockDetector — 락마다 대기(intended) → 획득(acquired) → 해제(released)를 기록한다
    //    대기 그래프에 사이클이 생기면 dumpDeadlock
    // ------------------------------------------------------------------------------
    /**
     * @brief 스레드별로 기다리는 락과 잡고 있는 락을 추적해 데드락 사이클을 찾습니다. `mutex` · `thread` 에 잠금 관찰자(`LockObserver`)로 걸립니다. 배포에는 짓지 않는다(잠금 관찰자 칸이 없다).
     * @details `thread::join` 은 끝날 스레드의 합류 키를 기다리는 잠금으로 보이므로 "락을 쥔 채 join, 그 스레드는 그 락을 기다림" 도 사이클이다.
     *          공유 잠금은 주인이 여럿이다. 독점 요청은 모든 주인을, 공유 요청은 독점 주인만 기다리는 것으로 본다.
     *          쓰기 우선 잠금(SRWLOCK)에서 기다리는 쓰기 뒤에 선 공유 요청은 아직 모델에 없다 — 같은 스레드의 공유 재잠금은 `shared_mutex` 가 먼저 멈춘다.
     *          사이클을 찾으면 양쪽 스택을 로그에 남기고 단언한다(테스트는 `ScopedAssertCapture` 로 센다).
     */
    class SW_API DeadlockDetector final
    {
    public:
        /** @brief 장부(스레드 · 락 테이블)의 할당 태그입니다 — 부른 스레드가 태그를 붙이기 전(새 스레드의 첫 알림)에도 Unknown 으로 세지 않는다. */
        static constexpr MemoryTag kMemoryTag = MemoryTag::EngineMisc;
        /** @brief 빈 탐지 맵으로 시작합니다. */
        DeadlockDetector();
        /** @brief 스레드 상태 맵을 비웁니다. */
        ~DeadlockDetector();

        /** @brief 복사를 금지합니다. */
        DeadlockDetector( const DeadlockDetector& ) = delete;
        /** @brief 복사 대입을 금지합니다. */
        DeadlockDetector& operator=( const DeadlockDetector& ) = delete;

        /** @brief 탐지를 켜고 자신을 `mutex` 의 잠금 관찰자로 겁니다(이미 다른 탐지기가 걸려 있으면 걸리지 않습니다). */
        void initialize();
        /** @brief 탐지를 끄고 잠금 관찰자에서 뗍니다. */
        void shutdown();

        /**
         * @brief 락 획득을 시도하기 직전에, 이 락을 기다린다고 기록합니다.
         */
        void recordLockAttempt( void* pLock );

        /**
         * @brief 락을 얻은 뒤 보유 목록에 넣고 대기 기록을 지웁니다.
         */
        void recordLockAcquired( void* pLock );

        /**
         * @brief 락을 풀 때 보유 목록과 소유자 맵에서 뺍니다.
         */
        void recordLockReleased( void* pLock );

        /** @brief 공유 락 획득을 시도하기 직전에 기다린다고 기록하고 사이클을 봅니다. 독점 주인만 이 요청을 막는다. */
        void recordSharedLockAttempt( void* pLock );
        /** @brief 공유 락을 얻은 뒤 주인 목록에 넣습니다. */
        void recordSharedLockAcquired( void* pLock );
        /** @brief 공유 락을 풀 때 주인 목록에서 뺍니다. */
        void recordSharedLockReleased( void* pLock );

        /** @brief `mutex` 에 거는 함수 표입니다(`_pUser` 가 이 검출기). 테스트는 걸린 관찰자가 이 표인지 본다. */
        const LockObserver& getLockObserver() const { return _lockObserver; }

    private:
        friend struct DeadlockDetectorTestAccess; ///< 테스트만 스레드 항목 수를 본다. 공개 API 에 진단 조회를 두지 않는다

        /** @brief 스레드 하나가 기다리는 락 · 잡고 있는 락 · 콜 스택입니다. 쥔 것도 기다리는 것도 없으면 항목을 지운다(`recordReleased`). */
        struct ThreadState
        {
            std::thread::id                 _threadID;
            void*                           _pWaitingLock{ nullptr };
            LockAccess                      _waitingAccess{ LockAccess::Exclusive }; ///< `_pWaitingLock` 을 기다리는 방식
            vector<void*>                   _listHeldLock;
            CallStack                       _waitingCallStack;
            unordered_map<void*, CallStack> _mapAcquiredCallStack;
        };

        /** @brief 락 하나의 주인들입니다. 독점이면 하나, 공유면 여럿이다. */
        struct LockOwners
        {
            vector<std::thread::id> _listThreadID;
            LockAccess              _access{ LockAccess::Exclusive };
        };

        void recordAttempt( void* pLock, LockAccess access );
        void recordAcquired( void* pLock, LockAccess access );
        void recordReleased( void* pLock );

        /** @brief startThreadID 가 pLockRequested 를 @p access 로 기다릴 때 대기 사이클이 생기는지 확인합니다. */
        bool hasCycle( std::thread::id startThreadID, void* pLockRequested, LockAccess access );
        /** @brief @p pLock 을 @p access 로 기다리는 쪽을 막는 주인들을 따라가 @p startThreadID 로 돌아오면 true 입니다. 지나온 스레드는 @p inoutPath 에 쌓인다. */
        bool findCycle( std::thread::id startThreadID, void* pLock, LockAccess access, vector<std::thread::id>& inoutPath ) const;
        /** @brief 사이클에 걸린 스레드들의 대기 · 보유 락을 로그로 남깁니다. */
        void dumpDeadlock( const vector<std::thread::id>& listCycle );

    private:
        atomic<bool>                                _bInitialized;
        mutex                                       _mutex;
        const LockObserver                          _lockObserver;             ///< `initialize` 가 거는 함수 표
        mutex::LockObserverSubscription             _lockObserverRegistration; ///< `initialize` 가 건 잠금 관찰자 등록 — `shutdown` 이 푼다
        unordered_map<std::thread::id, ThreadState> _mapThreadState;
        unordered_map<void*, LockOwners>            _mapLockOwner;
    };

} // namespace sw
#endif
