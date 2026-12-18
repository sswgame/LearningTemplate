/**
 * @file mutex.h
 * @brief 엔진의 잠금 타입(`sw::mutex` · `sw::shared_mutex`)과 잠금 가드(`ScopedLock` · `ScopedSharedLock` · `UniqueLock`, `ScopedLock.h`)입니다.
 * @details 잠금은 잎 잠금이다 — 쥔 채 로그 · 콜백 · 장치 · 외부 호출을 하지 않는다(결정 5-3). 그 규칙을 세 겹으로 지킨다.
 *          - 형식: 잠금 타입은 `SW_CAPABILITY` 이고(`ThreadRole.h`), clang 빌드는 `-Wthread-safety` 로 `SW_GUARDED_BY` · `SW_REQUIRES_LOCK` 계약을 컴파일 때 본다.
 *          - 실행(검사 구성): 이 스레드가 쥔 잠금 목록을 두고 로거가 쥔 수(`mutex::getHeldLockDepth`) 0 을 단언한다. 잠금 안의 호출이 남기는 줄은 `ScopedDeferredLog` 이 놓은 뒤로 미룬다 — 호출 그래프를 건너는 위반은 형식이 못 본다.
 *            같은 목록으로 같은 스레드의 다시 잠그기(독점 · 공유 어느 쪽이든)를 그 자리에서 멈춘다. 검출기를 켰는지와 상관없다.
 *          - 교착 검출(배포가 아닌 구성, 시작 인자 `-deadlock-detection` 으로 켠다 — `mutex::enableLockTracking`): 독점 · 공유 잠금의 시도 · 획득 · 해제를 관찰자에 알린다.
 *          `std::mutex` · `std::shared_mutex` 를 직접 쓰면 셋이 모두 꺼지므로 직접 쓰지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/ObserverSlot.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/ScopedLock.h"
#include "Core/Concurrency/ThreadRole.h"
#include "Core/Concurrency/atomic.h"

#include <mutex>
#include <shared_mutex>

namespace sw
{
    /** @brief 잠금을 쥐는 방식입니다. `shared_mutex` 의 공유 잠금만 `Shared` 이고 나머지는 `Exclusive` 입니다. */
    enum class LockAccess : uint8
    {
        Exclusive, ///< 혼자 쥔다(`lock`)
        Shared,    ///< 공유로 여럿이 함께 쥔다(`lock_shared`)
    };

#if defined( SW_DO_CHECKS )
    // ------------------------------------------------------------------------------
    // 1) LockObserver — 잠금 시도 · 획득 · 해제를 듣는 함수 표(교착 검출기 `DeadlockDetector`)
    //    mutex · thread 는 이 표만 안다. 검출기는 컨테이너 · 호출 스택을 쓰므로 위층(Diagnostics)에 있다
    // ------------------------------------------------------------------------------
    /**
     * @brief 대기 사건을 받는 함수 표입니다. `mutex` 의 잠금과 `thread` 의 합류(스레드가 자기 합류 키를 잡고 있다가 끝날 때 놓는다)를 받는다. `mutex::registerLockObserver` 로 겁니다(돌려받은 토큰이 사라지면 뗀다).
     * @details 구현이 검출기 하나뿐이라 가상 인터페이스 대신 함수 포인터 표 + `_pUser` 다(`TaskProfileHook` 과 같은 모양). 배포에는 검출기가 없어 표도 칸도 짓지 않는다.
     *          `mutex` 는 잠금 추적을 켠 실행(`mutex::enableLockTracking`)에서만 부르고, `thread` 는 늘 부른다(시작 · 끝 · 합류는 드물다).
     *          재진입 가드(`MutexReentryGuard`) 안에서 불리므로 구현이 자기 `mutex` 를 잡아도 다시 불리지 않습니다. 키 `pLock` 은 주소로만 쓴다.
     */
    struct LockObserver
    {
        /** @brief 사건 하나를 받는 함수입니다. @p pUser 는 표의 `_pUser` 입니다. */
        using RecordFunc = void ( * )( void* pUser, void* pLock );

        void*      _pUser{ nullptr };           ///< 함수들의 첫 인자로 그대로 넘긴다
        RecordFunc _pRecordAttempt{ nullptr };  ///< 락 획득을 시도하기 직전
        RecordFunc _pRecordAcquired{ nullptr }; ///< 락을 얻은 뒤
        RecordFunc _pRecordReleased{ nullptr }; ///< 락을 풀기 직전
        // 공유 잠금은 주인이 여럿이라 따로 받는다. 비워 두면(합류만 듣는 관찰자) 알리지 않는다.
        RecordFunc _pRecordSharedAttempt{ nullptr };  ///< 공유 락 획득을 시도하기 직전
        RecordFunc _pRecordSharedAcquired{ nullptr }; ///< 공유 락을 얻은 뒤
        RecordFunc _pRecordSharedReleased{ nullptr }; ///< 공유 락을 풀기 직전
    };
#endif
} // namespace sw

namespace sw
{
    // ------------------------------------------------------------------------------
    // 2) mutex — std::mutex 래퍼. 잠금 추적을 켠 실행에서 잠금 사이클을 탐지하고 검사 구성에서 쥔 잠금 수를 센다
    // ------------------------------------------------------------------------------
    /**
     * @brief std::mutex 를 감싸 잠금 추적을 켠 실행에서 잠금 사이클을 탐지하고, 검사 구성에서 이 스레드가 쥔 잠금 목록을 둡니다.
     * @details 검사 구성에서 쥔 스레드가 다시 `lock` 하면 그 자리에서 이유를 남기고 멈춘다(`std::mutex` 는 재귀 잠금이 정의되지 않아 그대로 두면 제 자신을 영영 기다린다).
     *          Abseil `absl::Mutex` 의 디버그 교착 검사도 스레드마다 쥔 잠금 목록으로 같은 스레드의 재잠금을 잡는다. 언리얼 `FRWLock`(SRWLOCK)은 이 검사가 없어 그 자리에서 멈춘다.
     */
    class SW_API SW_CAPABILITY( "mutex" ) mutex
    {
    public:
        /** @brief 내부 std::mutex 만 준비합니다. */
        mutex() = default;
        /** @brief 잠금이 풀린 상태에서 파괴해야 합니다. */
        ~mutex() = default;

        /** @brief 복사를 금지합니다. */
        mutex( const mutex& ) = delete;
        /** @brief 복사 대입을 금지합니다. */
        mutex& operator=( const mutex& ) = delete;

        /** @brief 락을 얻을 때까지 기다립니다. 검사 구성에서 이 스레드가 이미 쥐었으면 멈춥니다. */
        void lock() SW_ACQUIRE_LOCK();

        /**
         * @brief 락을 한 번만 시도합니다. 얻으면 true 입니다. 이 스레드가 이미 쥐었으면 검사 구성에서 시도하지 않고 false 입니다.
         * @details 시도는 멈추지 않는다 — 크래시 경로의 `writeWithoutWaiting` 은 크래시한 스레드가 쥐었을지 모르는 장치 잠금을 시도로만 잡는다.
         */
        bool try_lock() SW_TRY_ACQUIRE_LOCK( true );

        /** @brief 잡고 있는 락을 풉니다. */
        void unlock() SW_RELEASE_LOCK();

#if defined( SW_DO_CHECKS )
        /** @brief 잠금 관찰자 등록 토큰입니다. 토큰이 사라지면 관찰자를 뗍니다. */
        using LockObserverSubscription = ObserverSlot<const LockObserver>::Subscription;
        /** @brief 걸린 잠금 관찰자를 잠깐 떼어 두는 범위입니다(테스트가 엔진 검출기를 비우고 자기 관찰자를 걸 때). */
        using LockObserverSuspension = ObserverSlot<const LockObserver>::Suspension;

        /**
         * @brief 잠금 관찰자를 겁니다. 관찰자는 하나라 이미 걸려 있으면 이중 등록 단언이고 빈 토큰입니다.
         * @param pObserver 돌려준 토큰이 사라질 때까지 살아 있어야 합니다.
         */
        [[nodiscard]] static LockObserverSubscription registerLockObserver( const LockObserver* pObserver );
        /** @brief 걸린 관찰자를 범위 동안 떼어 둡니다. 테스트만 쓴다. 범위가 끝날 때 칸이 비어 있어야 되돌린다. */
        [[nodiscard]] static LockObserverSuspension suspendLockObserver();
        /** @brief 걸린 잠금 관찰자입니다. 없으면 nullptr 입니다. */
        static const LockObserver* getLockObserver();
        /** @brief 걸린 잠금 관찰자의 @p pRecord 에 사건 하나를 재진입 가드 안에서 알립니다. 추적 깃발은 보지 않는다(`thread` 의 시작 · 끝 · 합류는 늘 알린다). 그 칸이 비었으면 알리지 않습니다. */
        static void notifyLockObserver( LockObserver::RecordFunc LockObserver::* pRecord, void* pLock );
#endif

        /**
         * @brief `mutex` · `shared_mutex` 의 독점 · 공유 잠금을 관찰자에 알리기 시작합니다. 시작할 때 한 번 부르고 끄지 않는다 — 켜기 전에 쥔 잠금은 탐지기가 모른다.
         * @details 기동 인자 `-deadlock-detection` 이면 코어 범위의 첫 서브시스템(`DiagnosticsSubsystem`)이 부른다(언리얼 Development 의 실행 인자 스위치와 같다).
         *          꺼진 실행의 잠금 비용은 이 깃발의 relaxed 읽기 하나다. 배포 구성에는 없다(아무 일도 하지 않는다).
         */
        static void enableLockTracking();

        /**
         * @brief 이 스레드가 지금 쥔 `mutex` · `shared_mutex` 수입니다(공유 잠금 포함). 검사 구성만 세고 배포 구성은 늘 0 입니다.
         * @details 관찰자(교착 검출기)의 훅 안에서는 0 입니다 — 검출기의 보고는 잠금 진단 자체라 잎 규칙 밖이다. 로거가 0 을 단언합니다.
         */
        static uint32 getHeldLockDepth();

    private:
        friend class shared_mutex;

        // 쥔 잠금 목록은 Engine 이미지의 TU 하나(`mutex.cpp`)에 있다 — 헤더에 두면 모듈 DLL 마다 따로 생겨 다른 모듈이 잡은 잠금을 못 본다.
#if defined( SW_DO_CHECKS )
        /** @brief 이 스레드가 @p pLock 을 이미 쥐었으면 이유를 남기고 멈춥니다. 기다리는 잠그기 앞에서 부른다(뒤면 검사 전에 제 자신을 기다린다). */
        static void requireNotHeld( const void* pLock, LockAccess requested );
        /** @brief 이 스레드가 @p pLock 을 쥐었는지입니다(어느 방식이든). 시도 잠그기가 정의되지 않은 재시도 대신 false 를 돌려주려고 본다. */
        static bool isHeldByThisThread( const void* pLock );
        /** @brief 얻은 @p pLock 을 이 스레드의 목록에 넣습니다. 목록이 차면 멈춥니다. */
        static void recordHeld( const void* pLock, LockAccess access );
        /** @brief 푸는 @p pLock 을 목록에서 뺍니다. 쥐지 않았거나 다른 방식으로 쥔 것을 풀면 멈춥니다. */
        static void recordReleased( const void* pLock, LockAccess access );
#else
        static void           requireNotHeld( const void* /*pLock*/, LockAccess /*requested*/ ) {}
        static constexpr bool isHeldByThisThread( const void* /*pLock*/ ) { return false; }
        static void           recordHeld( const void* /*pLock*/, LockAccess /*access*/ ) {}
        static void           recordReleased( const void* /*pLock*/, LockAccess /*access*/ ) {}
#endif

        static void notifyLockAttempt( void* pLock, LockAccess access );
        static void notifyAcquired( void* pLock, LockAccess access );
        static void notifyReleased( void* pLock, LockAccess access );

        // 잠금 타입 여섯 입구(mutex · shared_mutex 의 독점 · 공유)가 같은 순서로 부른다: 재잠금 검사 · 알림 → 원시 잠금 → 알림 · 목록 넣기, 풀기는 목록 빼기 · 알림 → 원시 풀기.
        /** @brief 기다리는 잠그기 앞입니다(재잠금 검사 뒤 시도 알림). */
        static void trackLockAttempt( void* pLock, LockAccess access )
        {
            requireNotHeld( pLock, access );
            notifyLockAttempt( pLock, access );
        }
        /** @brief 얻은 뒤입니다(얻음 알림 뒤 목록 넣기). */
        static void trackLockAcquired( void* pLock, LockAccess access )
        {
            notifyAcquired( pLock, access );
            recordHeld( pLock, access );
        }
        /** @brief 원시 풀기 앞입니다(목록 빼기 뒤 풀림 알림). */
        static void trackLockReleased( void* pLock, LockAccess access )
        {
            recordReleased( pLock, access );
            notifyReleased( pLock, access );
        }

#if defined( SW_DO_CHECKS )
        /** @brief 잠금을 관찰자에 알릴지입니다. 정의는 Engine 이미지의 `mutex.cpp` 하나다(모듈이 따로 갖지 않게 내보낸 클래스의 정적 멤버로 둔다). */
        static atomic<bool> _s_bLockTracking;
#endif

        std::mutex _mutex;
    };

    // ------------------------------------------------------------------------------
    // 3) shared_mutex — std::shared_mutex 래퍼. 독점 · 공유 잠금 모두 mutex 와 같이 알리고 쥔 잠금 목록에 넣는다
    // ------------------------------------------------------------------------------
    /**
     * @brief std::shared_mutex 를 감쌉니다. 독점 · 공유 잠금을 `mutex` 와 같이 관찰자에 알리고 쥔 잠금 목록에 넣습니다.
     * @details 검사 구성에서 같은 스레드가 쥔 채 다시 잠그면(쓰기 중 공유 · 쓰기, 공유 중 쓰기 · 공유) 그 자리에서 멈춘다. 공유 중 공유도 막는다 —
     *          기다리는 쓰기가 있으면 새 공유 요청이 그 뒤에 서서(SRWLOCK · pthread 쓰기 우선) 다른 스레드의 쓰기 대기와 맞물려 가끔만 멈춘다.
     *          공유 잠금은 주인이 여럿이라 관찰자의 공유 칸으로 따로 알린다(검출기가 주인 목록으로 받는다).
     */
    class SW_CAPABILITY( "shared_mutex" ) shared_mutex
    {
    public:
        /** @brief 내부 std::shared_mutex 만 준비합니다. */
        shared_mutex() = default;
        /** @brief 잠금이 풀린 상태에서 파괴해야 합니다. */
        ~shared_mutex() = default;

        /** @brief 복사를 금지합니다. */
        shared_mutex( const shared_mutex& ) = delete;
        /** @brief 복사 대입을 금지합니다. */
        shared_mutex& operator=( const shared_mutex& ) = delete;

        /** @brief 독점 락을 얻을 때까지 기다립니다. 검사 구성에서 이 스레드가 이미 쥐었으면(어느 방식이든) 멈춥니다. */
        void lock() SW_ACQUIRE_LOCK();
        /** @brief 독점 락을 한 번만 시도합니다. 얻으면 true 입니다. 이 스레드가 이미 쥐었으면 검사 구성에서 false 입니다(`mutex::try_lock` 과 같다). */
        bool try_lock() SW_TRY_ACQUIRE_LOCK( true );
        /** @brief 독점 락을 풉니다. */
        void unlock() SW_RELEASE_LOCK();

        /** @brief 공유 락을 얻을 때까지 기다립니다. 검사 구성에서 이 스레드가 이미 쥐었으면(어느 방식이든) 멈춥니다. */
        void lock_shared() SW_ACQUIRE_SHARED_LOCK();
        /** @brief 공유 락을 한 번만 시도합니다. 얻으면 true 입니다. 이 스레드가 이미 쥐었으면 검사 구성에서 false 입니다. */
        bool try_lock_shared() SW_TRY_ACQUIRE_SHARED_LOCK( true );
        /** @brief 공유 락을 풉니다. */
        void unlock_shared() SW_RELEASE_SHARED_LOCK();

    private:
        std::shared_mutex _mutex;
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 이 범위에서 쓰는 로그를 잎 잠금 규칙(`mutex::getHeldLockDepth`)에서 뺍니다.
     * @details 잠금 진단(교착 검출기)과 단언 · 아래 층의 보고 · 크래시 경로는 잠금을 쥔 채 쓸 수밖에 없다. 다른 곳은 쓰지 않는다 — 로그를 잠금 밖으로 옮기거나 `ScopedDeferredLog` 로 미룬다.
     */
    class SW_API ScopedLeafLockExemption
    {
    public:
        ScopedLeafLockExemption();
        ~ScopedLeafLockExemption();
        ScopedLeafLockExemption( const ScopedLeafLockExemption& )            = delete;
        ScopedLeafLockExemption& operator=( const ScopedLeafLockExemption& ) = delete;
    };
} // namespace sw

namespace sw
{
#if defined( SW_DO_CHECKS )
    /**
     * @brief 이 스레드가 잠금 관찰자 훅 안에 있는 동안 서는 재진입 가드입니다. 바깥 가드가 선 동안 잡는 잠금은 관찰자를 다시 부르지 않습니다.
     * @details 훅 표시는 Engine 이미지의 `mutex.cpp` 에 하나 있고 이 형식의 내보낸 함수로만 만진다. 헤더의 `inline thread_local` 은 Windows 에서 DLL 마다
     *          따로 생긴다. 그러면 모듈 DLL 에 인라인된 `lock` 이 세운 표시를 검출기(Engine)가 보지 못하고, 검출기가 자기 `_mutex` 를 잡을 때 훅을 다시 타 스스로 멈춘다.
     */
    class SW_API MutexReentryGuard
    {
    public:
        MutexReentryGuard();
        ~MutexReentryGuard();

        // 복사본이 먼저 소멸하면 바깥 가드가 살아 있는데 훅 표시를 지워 관찰자가 다시 불린다 — 가드는 복사하지 않는다.
        MutexReentryGuard( const MutexReentryGuard& )            = delete;
        MutexReentryGuard& operator=( const MutexReentryGuard& ) = delete;

        explicit operator bool() const { return _bEntered; }

        /** @brief 이 스레드가 지금 관찰자 훅 안인지입니다. */
        static bool isInHook();

    private:
        uint8 _bEntered : 1;
    };

    inline void mutex::notifyLockObserver( LockObserver::RecordFunc LockObserver::* pRecord, void* pLock )
    {
        MutexReentryGuard guard;
        if ( static_cast<bool>( guard ) == false )
            return;
        const LockObserver* const pObserver = getLockObserver();
        if ( pObserver != nullptr && pObserver->*pRecord != nullptr )
            ( pObserver->*pRecord )( pObserver->_pUser, pLock );
    }

    inline void mutex::notifyLockAttempt( void* pLock, LockAccess access )
    {
        if ( _s_bLockTracking.load( std::memory_order_relaxed ) )
            notifyLockObserver( access == LockAccess::Shared ? &LockObserver::_pRecordSharedAttempt : &LockObserver::_pRecordAttempt, pLock );
    }

    inline void mutex::notifyAcquired( void* pLock, LockAccess access )
    {
        if ( _s_bLockTracking.load( std::memory_order_relaxed ) )
            notifyLockObserver( access == LockAccess::Shared ? &LockObserver::_pRecordSharedAcquired : &LockObserver::_pRecordAcquired, pLock );
    }

    inline void mutex::notifyReleased( void* pLock, LockAccess access )
    {
        if ( _s_bLockTracking.load( std::memory_order_relaxed ) )
            notifyLockObserver( access == LockAccess::Shared ? &LockObserver::_pRecordSharedReleased : &LockObserver::_pRecordReleased, pLock );
    }
#else
    inline void mutex::notifyLockAttempt( void* /*pLock*/, LockAccess /*access*/ )
    {
    }
    inline void mutex::notifyAcquired( void* /*pLock*/, LockAccess /*access*/ )
    {
    }
    inline void mutex::notifyReleased( void* /*pLock*/, LockAccess /*access*/ )
    {
    }
#endif

    // 잠금 타입 자신의 구현은 주석 없는 원시 잠금(std::mutex)을 부르므로 분석하지 않는다(SW_NO_THREAD_SAFETY_ANALYSIS).
    // 재잠금 검사는 기다리는 잠그기 앞, 목록 넣기는 얻은 뒤, 목록 빼기는 풀기 앞이다.
    SW_NO_THREAD_SAFETY_ANALYSIS inline void mutex::lock()
    {
        trackLockAttempt( this, LockAccess::Exclusive );
        _mutex.lock();
        trackLockAcquired( this, LockAccess::Exclusive );
    }

    SW_NO_THREAD_SAFETY_ANALYSIS inline bool mutex::try_lock()
    {
        if ( isHeldByThisThread( this ) || _mutex.try_lock() == false )
            return false;
        trackLockAcquired( this, LockAccess::Exclusive );
        return true;
    }

    SW_NO_THREAD_SAFETY_ANALYSIS inline void mutex::unlock()
    {
        trackLockReleased( this, LockAccess::Exclusive );
        _mutex.unlock();
    }

    SW_NO_THREAD_SAFETY_ANALYSIS inline void shared_mutex::lock()
    {
        mutex::trackLockAttempt( this, LockAccess::Exclusive );
        _mutex.lock();
        mutex::trackLockAcquired( this, LockAccess::Exclusive );
    }

    SW_NO_THREAD_SAFETY_ANALYSIS inline bool shared_mutex::try_lock()
    {
        if ( mutex::isHeldByThisThread( this ) || _mutex.try_lock() == false )
            return false;
        mutex::trackLockAcquired( this, LockAccess::Exclusive );
        return true;
    }

    SW_NO_THREAD_SAFETY_ANALYSIS inline void shared_mutex::unlock()
    {
        mutex::trackLockReleased( this, LockAccess::Exclusive );
        _mutex.unlock();
    }

    SW_NO_THREAD_SAFETY_ANALYSIS inline void shared_mutex::lock_shared()
    {
        mutex::trackLockAttempt( this, LockAccess::Shared );
        _mutex.lock_shared();
        mutex::trackLockAcquired( this, LockAccess::Shared );
    }

    SW_NO_THREAD_SAFETY_ANALYSIS inline bool shared_mutex::try_lock_shared()
    {
        if ( mutex::isHeldByThisThread( this ) || _mutex.try_lock_shared() == false )
            return false;
        mutex::trackLockAcquired( this, LockAccess::Shared );
        return true;
    }

    SW_NO_THREAD_SAFETY_ANALYSIS inline void shared_mutex::unlock_shared()
    {
        mutex::trackLockReleased( this, LockAccess::Shared );
        _mutex.unlock_shared();
    }
} // namespace sw
