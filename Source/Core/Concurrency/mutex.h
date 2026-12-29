/**
 * @file mutex.h
 * @brief 엔진의 독점 잠금(`sw::mutex`)과, 잠금 진단의 창구(`LockDiagnostics` — 쥔 잠금 목록 · 관찰자)입니다. 가드는 `scoped_lock.h`, 공유 모드가 있는 잠금은 `spin_lock.h` 입니다.
 * @details 잠금은 잎 잠금이다 — 쥔 채 로그 · 콜백 · 장치 · 외부 호출을 하지 않는다(결정 5-3). 그 규칙을 세 겹으로 지킨다.
 *          - 형식: 잠금 타입은 `SW_CAPABILITY` 이고(`ThreadRole.h`), clang 빌드는 `-Wthread-safety` 로 `SW_GUARDED_BY` · `SW_REQUIRES_LOCK` 계약을 컴파일 때 본다.
 *          - 실행(검사 구성): 이 스레드가 쥔 잠금 목록을 두고 로거가 쥔 수(`LockDiagnostics::getHeldLockDepth`) 0 을 단언한다. 잠금 안의 호출이 남기는 줄은 `ScopedDeferredLog` 이 놓은 뒤로 미룬다 — 호출 그래프를 건너는 위반은 형식이 못 본다.
 *            같은 스레드의 다시 잠그기(독점 · 공유 어느 쪽이든)는 `spin_lock` 이 그 자리에서 멈춘다. 검출기를 켰는지와 상관없다.
 *          - 교착 검출(배포가 아닌 구성, 시작 인자 `-deadlock-detection` 으로 켠다 — `LockDiagnostics::enableLockTracking`): 독점 · 공유 잠금의 시도 · 획득 · 해제를 관찰자에 알린다.
 *          `std::` 잠금을 직접 쓰면 셋이 모두 꺼지므로 직접 쓰지 않는다. std 잠금 구성(`SW_ENABLE_STL_MUTEX`, 배포에서 std 구현과 견줄 때)은 `sw::mutex` ·
 *          `sw::unique_lock` · `sw::condition_variable(_any)` 을 std 별칭으로 바꾼다 — 그 구성의 `mutex` 는 위 셋에 들지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/ObserverSlot.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/ThreadRole.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Concurrency/spin_lock.h"

namespace sw
{
#if defined( SW_DO_CHECKS )
    // ------------------------------------------------------------------------------
    // 1) LockHook — 잠금 시도 · 획득 · 해제를 듣는 함수 표(교착 검출기 `DeadlockDetector`)
    //    mutex · thread 는 이 표만 안다. 검출기는 컨테이너 · 호출 스택을 쓰므로 위층(Diagnostics)에 있다
    // ------------------------------------------------------------------------------
    /**
     * @brief 대기 사건을 받는 함수 표입니다. `spin_lock` · `mutex` 의 잠금과 `thread` 의 합류(스레드가 자기 합류 키를 잡고 있다가 끝날 때 놓는다)를 받는다. `LockDiagnostics::registerLockObserver` 로 겁니다(돌려받은 토큰이 사라지면 뗀다).
     * @details 구현이 검출기 하나뿐이라 가상 인터페이스 대신 함수 포인터 표 + `_pUser` 다(`TaskProfileHook` 과 같은 모양). 배포에는 검출기가 없어 표도 칸도 짓지 않는다.
     *          잠금은 추적을 켠 실행(`LockDiagnostics::enableLockTracking`)에서만 부르고, `thread` 는 늘 부른다(시작 · 끝 · 합류는 드물다).
     *          재진입 가드(`ScopedMutexHookReentry`) 안에서 불리므로 구현이 자기 `mutex` 를 잡아도 다시 불리지 않습니다. 키 `pLock` 은 주소로만 쓴다.
     */
    struct LockHook
    {
        /** @brief 사건 하나를 받는 함수입니다. @p pUser 는 표의 `_pUser`, @p access 는 쥐는 방식입니다(합류 키는 `Exclusive`). */
        using RecordFunction = void ( * )( void* pUser, void* pLock, LockMode access );

        void*          _pUser{ nullptr };           ///< 함수들의 첫 인자로 그대로 넘긴다
        RecordFunction _pRecordAttempt{ nullptr };  ///< 못 얻은 락을 기다리기 직전(바로 얻으면 부르지 않는다)
        RecordFunction _pRecordAcquired{ nullptr }; ///< 락을 얻은 뒤
        RecordFunction _pRecordReleased{ nullptr }; ///< 락을 풀기 직전
    };
#endif

    // ------------------------------------------------------------------------------
    // 2) LockDiagnostics — 스레드가 쥔 잠금 목록 · 잠금 관찰자. `spin_lock` 이 채우고 `sw::mutex` 는 그 위에 있어 함께 든다
    // ------------------------------------------------------------------------------
    /**
     * @class LockDiagnostics
     * @brief 잠금 진단의 창구입니다. 검사 구성에서 이 스레드가 쥔 잠금 수 · 잠금 관찰자(교착 검출기)를 다룹니다.
     * @details `mutex` 의 정적 함수가 아닌 까닭: std 잠금 구성(`SW_ENABLE_STL_MUTEX`)의 `mutex` 는 `std::mutex` 별칭이라 멤버를 둘 수 없다.
     */
    class SW_API LockDiagnostics
    {
    public:
#if defined( SW_DO_CHECKS )
        /** @brief 잠금 관찰자 등록 토큰입니다. 토큰이 사라지면 관찰자를 뗍니다. */
        using LockObserverSubscription = ObserverSlot<const LockHook>::Subscription;
        /** @brief 걸린 잠금 관찰자를 잠깐 떼어 두는 범위입니다(테스트가 엔진 검출기를 비우고 자기 관찰자를 걸 때). */
        using LockObserverSuspension = ObserverSlot<const LockHook>::Suspension;

        /**
         * @brief 잠금 관찰자를 겁니다. 관찰자는 하나라 이미 걸려 있으면 이중 등록 단언이고 빈 토큰입니다.
         * @param pObserver 돌려준 토큰이 사라질 때까지 살아 있어야 합니다.
         */
        [[nodiscard]] static LockObserverSubscription registerLockObserver( const LockHook* pObserver );
        /** @brief 걸린 관찰자를 범위 동안 떼어 둡니다. 테스트만 쓴다. 범위가 끝날 때 칸이 비어 있어야 되돌린다. */
        [[nodiscard]] static LockObserverSuspension suspendLockObserver();
        /** @brief 걸린 잠금 관찰자입니다. 없으면 nullptr 입니다. */
        static const LockHook* getLockHook();
        /** @brief 걸린 잠금 관찰자의 @p pRecord 에 사건 하나를 재진입 가드 안에서 알립니다. 추적 깃발은 보지 않는다(`thread` 의 시작 · 끝 · 합류는 늘 알린다). 그 칸이 비었으면 알리지 않습니다. */
        static void notifyLockObserver( LockHook::RecordFunction LockHook::* pRecord, void* pLock, LockMode access );
#endif

        /**
         * @brief `spin_lock` · `mutex` 의 독점 · 공유 잠금을 관찰자에 알리기 시작합니다. 시작할 때 한 번 부르고 끄지 않는다 — 켜기 전에 쥔 잠금은 탐지기가 모른다.
         * @details 기동 인자 `-deadlock-detection` 이면 코어 범위의 첫 서브시스템(`DiagnosticsSubsystem`)이 부른다(언리얼 Development 의 실행 인자 스위치와 같다).
         *          꺼진 실행의 비용은 잠그기 · 풀기마다 깃발(`spin_lock::_s_bLockTracking`)의 relaxed 읽기 하나다. 배포 구성에는 없다(아무 일도 하지 않는다).
         */
        static void enableLockTracking();

        /**
         * @brief 이 스레드가 지금 쥔 `mutex` 와 `spin_lock`(독점 · 공유)의 수입니다. 검사 구성만 세고 배포 구성은 늘 0 입니다(std 잠금 구성의 `mutex` 는 세지 않는다).
         * @details 관찰자(교착 검출기)의 훅 안에서는 0 입니다 — 검출기의 보고는 잠금 진단 자체라 잎 규칙 밖이다. 로거가 0 을 단언합니다.
         */
        static uint32 getHeldLockDepth();

    private:
        friend class spin_lock; ///< 쥔 것을 이 목록에 넣고 뺀다

        // 쥔 잠금 목록은 Engine 이미지의 TU 하나(`mutex.cpp`)에 있다 — 헤더에 두면 모듈 DLL 마다 따로 생겨 다른 모듈이 잡은 잠금을 못 본다.
#if defined( SW_DO_CHECKS )
        /** @brief 이 스레드의 목록에 있는 @p pLock 의 쥔 방식입니다. 쥐지 않았으면 nullptr 입니다. */
        static const LockMode* findHeldMode( const void* pLock );
        /** @brief 얻은 @p pLock 을 이 스레드의 목록에 넣습니다. 목록이 차면 멈춥니다. */
        static void recordHeld( const void* pLock, LockMode access );
        /** @brief 푸는 @p pLock 을 목록에서 뺍니다. 쥐지 않았거나 다른 방식으로 쥔 것을 풀면 멈춥니다. */
        static void recordReleased( const void* pLock, LockMode access );
#endif
    };

    // ------------------------------------------------------------------------------
    // 3) mutex — std::mutex 모양의 독점 잠금. 속은 spin_lock(짧게 돌다가 Futex 로 잠든다)이고, std 잠금 구성에서는 std::mutex 의 별칭이다
    // ------------------------------------------------------------------------------
#if defined( SW_ENABLE_STL_MUTEX )
    using mutex = std::mutex;
#else
    /**
     * @brief `std::mutex` 와 모양(`lock` · `try_lock` · `unlock`, 상수 초기화)이 같은 독점 잠금입니다. 검사 구성에서 이 스레드가 쥔 잠금 목록에 듭니다(`LockDiagnostics`).
     * @details 잠그는 일과 진단(쥔 잠금 목록 · 재잠금 · 관찰자)은 `spin_lock` 하나가 한다(배포 4 바이트, 다툼 없으면 원자 연산 하나). `spin_lock` 과 다른 것은 공유 모드가 없고
     *          `std::mutex` 모양이라는 점이다. 구간 안에서 다른 형식을 부르는 잠금은 이것을 쓴다.
     *          Abseil `absl::Mutex` 의 디버그 교착 검사도 스레드마다 쥔 잠금 목록으로 같은 스레드의 재잠금을 잡는다.
     */
    class SW_API SW_CAPABILITY( "mutex" ) mutex
    {
    public:
        /** @brief 해제 상태로 둡니다. */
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

    private:
        spin_lock _lock; ///< 첫 멤버다 — 주소가 `mutex` 와 같아 교착 검출기 · 쥔 목록의 키가 하나다
    };
#endif

    /**
     * @brief 이 범위에서 쓰는 로그를 잎 잠금 규칙(`LockDiagnostics::getHeldLockDepth`)에서 뺍니다.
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

#if defined( SW_DO_CHECKS )
    /**
     * @brief 이 스레드가 잠금 관찰자 훅 안에 있는 동안 서는 재진입 가드입니다. 바깥 가드가 선 동안 잡는 잠금은 관찰자를 다시 부르지 않습니다.
     * @details 훅 표시는 Engine 이미지의 `mutex.cpp` 에 하나 있고 이 형식의 내보낸 함수로만 만진다. 헤더의 `inline thread_local` 은 Windows 에서 DLL 마다
     *          따로 생긴다. 그러면 모듈 DLL 에 인라인된 `lock` 이 세운 표시를 검출기(Engine)가 보지 못하고, 검출기가 자기 `_mutex` 를 잡을 때 훅을 다시 타 스스로 멈춘다.
     */
    class SW_API ScopedMutexHookReentry
    {
    public:
        ScopedMutexHookReentry();
        ~ScopedMutexHookReentry();

        // 복사본이 먼저 소멸하면 바깥 가드가 살아 있는데 훅 표시를 지워 관찰자가 다시 불린다 — 가드는 복사하지 않는다.
        ScopedMutexHookReentry( const ScopedMutexHookReentry& )            = delete;
        ScopedMutexHookReentry& operator=( const ScopedMutexHookReentry& ) = delete;

        explicit operator bool() const { return _bEntered; }

        /** @brief 이 스레드가 지금 관찰자 훅 안인지입니다. */
        static bool isInHook();

    private:
        uint8 _bEntered : 1;
    };

    inline void LockDiagnostics::notifyLockObserver( LockHook::RecordFunction LockHook::* pRecord, void* pLock, LockMode access )
    {
        ScopedMutexHookReentry guard;
        if ( static_cast<bool>( guard ) == false )
            return;
        const LockHook* const pObserver = getLockHook();
        if ( pObserver != nullptr && pObserver->*pRecord != nullptr )
            ( pObserver->*pRecord )( pObserver->_pUser, pLock, access );
    }

#endif

#if defined( SW_ENABLE_STL_MUTEX ) == false
    // 진단(쥔 목록 · 재잠금 · 관찰자)은 `_lock` 이 한다. 주석 있는 `_lock` 을 부르지만 선언한 능력은 이 객체라 분석하지 않는다.
    SW_NO_THREAD_SAFETY_ANALYSIS inline void mutex::lock()
    {
        _lock.lock();
    }

    SW_NO_THREAD_SAFETY_ANALYSIS inline bool mutex::try_lock()
    {
        return _lock.try_lock();
    }

    SW_NO_THREAD_SAFETY_ANALYSIS inline void mutex::unlock()
    {
        _lock.unlock();
    }
#endif
} // namespace sw
