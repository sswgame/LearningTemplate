/**
 * @file ObserverSlot.h
 * @brief 아래 층이 위 층의 관찰자 · 기록기 하나를 부르는 전역 칸입니다. 거는 쪽은 이동 전용 구독(`Subscription`)을 받고, 구독이 사라지면 칸이 아직 자기 값일 때만 빕니다.
 * @details 할당기(Memory, 층 2)가 프로파일러(Engine)의 할당 관찰자를 부르는 자리처럼, 위 층을 모르는 코드가 포인터 하나를 읽는다. 손으로 쓴 원자 칸은
 *          덮어쓰기 · 말없는 실패 · 앞 값 반환 · bool 반환이 섞여 두 주인이 서로의 등록을 지웠다(테스트 할당 계수기가 Tracy 관찰자를 덮고 nullptr 로 지움).
 *          - `bind` 는 빈 칸에만 건다. 이미 걸려 있으면 이중 등록이라 단언으로 알리고 빈 토큰을 돌려준다(덮어쓰지 않는다).
 *          - `tryBind` 는 이미 걸려 있으면 말없이 빈 토큰이다 — "먼저 건 쪽이 주인" 이 계약인 자리(엔진 기록기가 걸린 뒤 테스트의 지역 기록기)만 쓴다.
 *          - `rebind` 는 앞 값을 갈아 끼운다 — "뒤에 건 쪽이 주인" 인 자리(핫 리로드 순서)만 쓴다. 위험한 쪽이라 이름을 따로 둔다.
 *          - 토큰 해제는 비교 교환이라 그사이 다른 쪽이 건 값을 지우지 않는다.
 *          `sw::Subscription`(Delegate, 층 4)을 쓸 수 없는 층용이라 같은 뜻의 중첩 `Subscription` 을 두고(층 0 — 단언 대화상자 칸도 쓴다), 정적 초기화 순서를 타지 않게 상수 초기화된다(main 전 할당도 읽는다).
 *          언리얼은 `FMallocProfiler` 같은 칸을 손으로 둔다 — 여기서는 칸을 형식 하나로 묶어 계약을 한 벌로 한다.
 */
#pragma once
#include "Core/Base/BuildConfig.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"

#include <type_traits>

namespace sw
{
    /**
     * @class ObserverSlot
     * @tparam T 관찰자 형식(칸은 `T*` 를 든다)
     */
    template <typename T>
    class ObserverSlot final
    {
    public:
        /**
         * @class Subscription
         * @brief 칸에 건 연결 하나의 구독입니다. 이동 전용이고, 소멸 · `reset` 때 칸이 이 값을 들고 있으면 비웁니다. 빈 토큰은 아무것도 하지 않습니다.
         */
        class [[nodiscard]] Subscription final
        {
        public:
            constexpr Subscription() noexcept = default;
            ~Subscription() { reset(); }

            Subscription( const Subscription& )            = delete;
            Subscription& operator=( const Subscription& ) = delete;
            Subscription( Subscription&& other ) noexcept
                : _pSlot{ other._pSlot }
                , _pObserver{ other._pObserver }
            {
                other._pSlot     = nullptr;
                other._pObserver = nullptr;
            }
            Subscription& operator=( Subscription&& other ) noexcept
            {
                if ( this != &other )
                {
                    reset();
                    _pSlot           = other._pSlot;
                    _pObserver       = other._pObserver;
                    other._pSlot     = nullptr;
                    other._pObserver = nullptr;
                }
                return *this;
            }

            /** @brief 칸이 아직 이 값을 들고 있으면 비우고 토큰을 빈 상태로 둡니다. */
            void reset() noexcept
            {
                if ( _pSlot != nullptr )
                    _pSlot->release( _pObserver );
                _pSlot     = nullptr;
                _pObserver = nullptr;
            }

            /** @brief 칸에 걸린 토큰이면 true 입니다(이중 등록 · 빈 관찰자로 받은 토큰은 false). */
            [[nodiscard]] bool isActive() const noexcept { return _pSlot != nullptr; }

        private:
            friend class ObserverSlot;
            constexpr Subscription( ObserverSlot* pSlot, T* pObserver ) noexcept
                : _pSlot{ pSlot }
                , _pObserver{ pObserver }
            {
            }

        private:
            ObserverSlot* _pSlot{ nullptr };
            T*            _pObserver{ nullptr };
        };

        /**
         * @class Suspension
         * @brief 걸린 관찰자를 잠깐 떼어 두었다가 소멸할 때 되돌리는 범위입니다 — 테스트가 호스트(엔진)의 등록을 비우고 자기 관찰자를 걸 때만 씁니다.
         * @details 호스트의 토큰은 그대로 두고 칸만 비운다. 소멸 때 칸이 비어 있어야 한다 — 그 사이 건 등록을 먼저 풀지 않았으면 단언한다(되돌릴 자리를 덮지 않는다).
         */
        class [[nodiscard]] Suspension final
        {
        public:
            explicit Suspension( ObserverSlot& slot ) noexcept
                : _pSlot{ &slot }
                , _pSuspended{ slot._pObserver.exchange( nullptr, std::memory_order_acq_rel ) }
            {
            }
            ~Suspension()
            {
                if ( _pSuspended == nullptr )
                    return;
                T*         pExpected = nullptr;
                const bool bRestored = _pSlot->_pObserver.compare_exchange_strong( pExpected, _pSuspended, std::memory_order_acq_rel, std::memory_order_relaxed );
                SW_LOW_LEVEL_ASSERT( bRestored, "ObserverSlot suspension ended while another observer is bound - release it before the suspension ends" );
            }

            Suspension( const Suspension& )            = delete;
            Suspension& operator=( const Suspension& ) = delete;

        private:
            ObserverSlot* _pSlot;
            T*            _pSuspended;
        };

        constexpr ObserverSlot() noexcept = default;
        ~ObserverSlot()                   = default;

        ObserverSlot( const ObserverSlot& )            = delete;
        ObserverSlot& operator=( const ObserverSlot& ) = delete;
        ObserverSlot( ObserverSlot&& )                 = delete;
        ObserverSlot& operator=( ObserverSlot&& )      = delete;

        /** @brief 빈 칸에 @p pObserver 를 겁니다. 이미 걸려 있으면 이중 등록 결함이라 단언으로 알리고 빈 토큰입니다. nullptr 이면 빈 토큰입니다. */
        Subscription bind( T* pObserver ) noexcept
        {
            Subscription registration = tryBind( pObserver );
            SW_LOW_LEVEL_ASSERT( pObserver == nullptr || registration.isActive(), "ObserverSlot is already bound - release the earlier registration before binding another observer" );
            return registration;
        }

        /** @brief 빈 칸이면 @p pObserver 를 겁니다. 이미 걸려 있으면 말없이 빈 토큰입니다(먼저 건 쪽이 주인인 자리용 — 부르는 쪽이 `isActive` 를 본다). */
        Subscription tryBind( T* pObserver ) noexcept
        {
            if ( pObserver == nullptr )
                return {};
            T* pExpected = nullptr;
            if ( _pObserver.compare_exchange_strong( pExpected, pObserver, std::memory_order_acq_rel, std::memory_order_relaxed ) == false )
                return {};
            return Subscription{ this, pObserver };
        }

        /**
         * @brief 앞 값이 있어도 @p pObserver 로 갈아 끼웁니다. nullptr 이면 빈 토큰입니다.
         * @details 뒤에 건 쪽이 먼저 걸리고 앞 쪽이 늦게 풀리는 자리(핫 리로드 순서 — 태스크 프로파일 훅)만 쓴다. 앞 토큰의 해제는 비교 교환이라 새 값을 지우지 않는다.
         *          같은 값을 두 번 건 토큰은 서로를 구별하지 않는다(먼저 풀린 쪽이 칸을 비운다).
         */
        Subscription rebind( T* pObserver ) noexcept
        {
            if ( pObserver == nullptr )
                return {};
            _pObserver.store( pObserver, std::memory_order_release );
            return Subscription{ this, pObserver };
        }

        /** @brief 지금 걸린 관찰자입니다. 없으면 nullptr 입니다. 어느 스레드에서나 읽습니다. */
        [[nodiscard]] T* get() const noexcept { return _pObserver.load( std::memory_order_acquire ); }

    private:
        void release( T* pObserver ) noexcept
        {
            T* pExpected = pObserver;
            (void)_pObserver.compare_exchange_strong( pExpected, nullptr, std::memory_order_acq_rel, std::memory_order_relaxed );
        }

    private:
        atomic<T*> _pObserver{ nullptr };
    };

    /** @brief 배포에 없는 개발 칸(`ObserverSlot<build::PresentInDev<T>>`)입니다. 저장이 없고 `get` 은 컴파일 때 nullptr 이다(`build::AbsentInShipping`). */
    template <typename T>
    class ObserverSlot<build::AbsentInShipping<T>> final
    {
    public:
        class [[nodiscard]] Subscription final
        {
        public:
            void               reset() noexcept {}
            [[nodiscard]] bool isActive() const noexcept { return false; }
        };
        class [[nodiscard]] Suspension final
        {
        public:
            explicit Suspension( ObserverSlot& ) noexcept {}
        };

        Subscription                      bind( T* ) noexcept { return {}; }
        Subscription                      tryBind( T* ) noexcept { return {}; }
        Subscription                      rebind( T* ) noexcept { return {}; }
        [[nodiscard]] static constexpr T* get() noexcept { return nullptr; }
    };

    namespace internal
    {
#if defined( SW_DO_CHECKS )
        /**
         * @brief 단언 대화상자 함수의 형식입니다(검사 구성만). 거는 쪽은 등록 토큰을 받고, 토큰이 사라지면 대화상자가 떨어진다.
         * @details 대화상자는 하나다. 이미 걸려 있으면 이중 등록 단언이고 빈 토큰이다(예전 `setAssertDialog` 는 말없이 덮어써 앞 주인이 떼면서 뒤 주인의 대화상자를 지웠다).
         */
        using AssertDialogSignature = std::remove_pointer_t<AssertDialogFunction>;
        /** @brief 대화상자를 거는 칸 형식입니다. */
        using AssertDialogSlot = ObserverSlot<AssertDialogSignature>;
        /** @brief 대화상자 등록 토큰입니다. 토큰이 사라지면 대화상자를 떼고, 이후 단언은 늘 멈춘다. */
        using AssertDialogSubscription = AssertDialogSlot::Subscription;
#endif

        /**
         * @brief 로그보다 아래 층의 보고(`SW_LOW_LEVEL_*`)를 받는 보고자 함수의 형식입니다. 로그(`Logger.cpp`)가 기동 때 걸고 프로세스 끝까지 쥔다.
         * @details 보고자는 하나다. 이미 걸려 있으면 이중 등록 단언이고 빈 토큰이다. 예전 `setLowLevelReporter` 는 앞 보고자를 돌려주는 교환이라, 부르는 쪽이 짝을 잊거나
         *          순서가 엇갈리면 로그의 보고자를 말없이 지웠다. 테스트가 잠깐 자기 보고자를 걸 때는 `suspendLowLevelReporter` 로 로그의 것을 떼어 둔다.
         */
        using LowLevelReporterSignature = std::remove_pointer_t<LowLevelReporterFunction>;
        /** @brief 보고자를 거는 칸 형식입니다. */
        using LowLevelReporterSlot = ObserverSlot<LowLevelReporterSignature>;
        /** @brief 보고자 등록 토큰입니다. 토큰이 사라지면 보고자를 떼고, 이후 보고는 stderr 로 간다. */
        using LowLevelReporterSubscription = LowLevelReporterSlot::Subscription;
        /** @brief 걸린 보고자를 범위 동안 떼어 두는 범위입니다(테스트만). */
        using LowLevelReporterSuspension = LowLevelReporterSlot::Suspension;

        /**
         * @struct LowLevelObserverUtil
         * @brief `AssertUtil` 의 대화상자와 `LowLevelReportUtil` 의 보고자를 겁니다. 정의는 `Macros.cpp` 다.
         * @details `Macros.h` 가 칸 형식을 include 하면 이 헤더가 다시 `Macros.h` 를 읽는 고리가 생겨 거는 함수는 여기에 둔다.
         */
        struct LowLevelObserverUtil
        {
#if defined( SW_DO_CHECKS )
            /**
             * @brief 대화상자를 겁니다. 걸 때 "항상 무시" 로 기억한 자리를 잊습니다. 대화상자는 하나라 이미 걸려 있으면 이중 등록 단언이고 빈 토큰입니다.
             * @param pfnDialog nullptr 이면 빈 토큰입니다.
             */
            [[nodiscard]] SW_API static AssertDialogSubscription registerAssertDialog( AssertDialogFunction pfnDialog ) noexcept;
#endif
            /** @brief 보고자를 겁니다. 보고자는 하나라 이미 걸려 있으면 이중 등록 단언이고 빈 토큰입니다. nullptr 이면 빈 토큰입니다. */
            [[nodiscard]] SW_API static LowLevelReporterSubscription registerLowLevelReporter( LowLevelReporterFunction pfnReporter ) noexcept;

        private:
            friend struct LowLevelObserverUtilTestAccess; ///< 테스트만 비공개 멤버를 본다

            /** @brief 걸린 보고자를 범위 동안 떼어 둡니다. 테스트만 쓴다. 범위가 끝날 때 칸이 비어 있어야 되돌린다. */
            [[nodiscard]] SW_API static LowLevelReporterSuspension suspendLowLevelReporter() noexcept;
        };
    } // namespace internal
} // namespace sw
