/**
 * @file condition_variable.h
 * @brief `sw::unique_lock` 으로 기다리는 조건 변수 `sw::condition_variable`(`sw::mutex` 만) · `sw::condition_variable_any`(아무 잠금)입니다. 멤버는 std 와 같습니다.
 * @details std 쪽을 그대로 쓰면 `std::condition_variable` 은 `std::unique_lock<std::mutex>` 만 받고, `std::condition_variable_any` 는 잠금 위에 제 `std::mutex` 를 하나 더 잠근다(알림마다도).
 *          여기서는 `EventCount` 의 세대 워드 하나에서 잠들어 안쪽 잠금이 없고, 기다리는 스레드가 없으면 알림은 원자 변수 하나를 읽고 끝난다.
 *          세대로 알림을 세는 꼴은 Android bionic `pthread_cond` · Rust 표준 라이브러리의 futex 조건 변수와 같다.
 *          std 잠금 구성(`SW_ENABLE_STL_MUTEX`)에서는 둘 다 std 형식의 별칭이다.
 */
#pragma once
#include "Core/Concurrency/Futex.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/thread.h"
#include "Core/Time/Duration.h"

#include <chrono>

#if defined( SW_ENABLE_STL_MUTEX )
    #include <condition_variable>
#endif

namespace sw
{
#if defined( SW_ENABLE_STL_MUTEX )
    using condition_variable     = std::condition_variable;
    using condition_variable_any = std::condition_variable_any;
#else
    /**
     * @class condition_variable_any
     * @brief 다른 스레드가 상태를 바꿨다고 알릴 때까지 `sw::unique_lock` 의 잠금(종류는 상관없다)을 놓고 잠듭니다.
     * @details 이유 없이 깰 수 있으므로 조건 없는 `wait` 는 부르는 쪽이 반복문에서 조건을 다시 봅니다.
     *          기다리던 `wait` 가 모두 돌아온 뒤에 파괴해야 합니다(깬 스레드가 대기자 수를 내린다. `std` 는 알리기만 하면 파괴할 수 있다).
     */
    class condition_variable_any
    {
    public:
        condition_variable_any()                                           = default;
        condition_variable_any( const condition_variable_any& )            = delete;
        condition_variable_any& operator=( const condition_variable_any& ) = delete;

        /** @brief 기다리는 스레드 하나를 깨웁니다. */
        void notify_one() noexcept { _event.notifyOne(); }
        /** @brief 기다리는 스레드를 모두 깨웁니다. */
        void notify_all() noexcept { _event.notifyAll(); }

        /** @brief @p lock 을 놓고 잠들었다가 깨면 다시 쥡니다. */
        template <class TLock>
        void wait( unique_lock<TLock>& lock )
        {
            sleepUnlocked( lock, 0 );
        }
        /** @brief @p predicate 가 true 가 될 때까지 기다립니다. 조건은 @p lock 을 쥔 채 부릅니다. */
        template <class TLock, class TPredicate>
        void wait( unique_lock<TLock>& lock, TPredicate predicate ) SW_NO_THREAD_SAFETY_ANALYSIS // 조건이 `SW_REQUIRES_LOCK` 을 달 수 있다. 가드의 잠금 이름은 여기서 보이지 않는다
        {
            while ( predicate() == false )
            {
                wait( lock );
            }
        }
        /** @brief @p predicate 가 true 가 되거나 @p timeout 이 지날 때까지 기다립니다. 돌아올 때의 조건 값을 돌려줍니다. `Duration` 은 `toWaitChrono` 로 넘깁니다. */
        template <class TLock, class TPredicate>
        bool wait_for( unique_lock<TLock>& lock, std::chrono::milliseconds timeout, TPredicate predicate ) SW_NO_THREAD_SAFETY_ANALYSIS
        {
            const Duration limit = Duration::fromMilliseconds( timeout.count() );
            const Duration start = readMonotonicTime();
            while ( predicate() == false )
            {
                // 시작 + 시한이 아니라 경과를 뺀다 — 큰 시한에서 합이 넘치지 않는다.
                const Duration remaining = limit - ( readMonotonicTime() - start );
                if ( remaining <= Duration::zero() )
                    return false;
                sleepUnlocked( lock, static_cast<uint32>( remaining.toWaitMilliseconds() ) ); // 올림이라 1 ms 아래도 0(무제한)이 되지 않는다
            }
            return true;
        }

    private:
        /**
         * @brief 세대를 읽고 @p lock 을 놓은 뒤 그 세대인 동안 잠들고 다시 쥡니다. @p timeoutMilli 가 0 이면 무제한입니다.
         * @details 세대는 잠금을 쥔 채 읽는다. 상태를 바꾸는 쪽은 그 잠금을 얻은 뒤에 바꾸고 알리므로 그 알림은 읽은 세대보다 뒤이고, 놓기와 잠들기 사이에 와도 잠들지 않는다(알림 누락 없음).
         */
        template <class TLock>
        void sleepUnlocked( unique_lock<TLock>& lock, uint32 timeoutMilli ) SW_NO_THREAD_SAFETY_ANALYSIS
        {
            const uint32 epoch = _event.prepareWait();
            lock.unlock();
            _event.commitWait( epoch, timeoutMilli );
            lock.lock();
        }

        /** @brief 단조 시계의 지금입니다. 시계(`MonotonicClock`)가 위층(Core/Time)이라 구현은 .cpp 에 둔다. */
        [[nodiscard]] SW_API static Duration readMonotonicTime() noexcept;

    private:
        EventCount _event;
    };

    /**
     * @class condition_variable
     * @brief `std::condition_variable` 처럼 `unique_lock<mutex>` 만 받는 조건 변수입니다. 다른 잠금은 `condition_variable_any` 를 씁니다 — std 잠금 구성에서도 그대로 컴파일된다.
     */
    class condition_variable : private condition_variable_any
    {
    public:
        using condition_variable_any::notify_all;
        using condition_variable_any::notify_one;

        /** @copydoc condition_variable_any::wait */
        void wait( unique_lock<mutex>& lock ) { condition_variable_any::wait( lock ); }
        /** @copydoc condition_variable_any::wait */
        template <class TPredicate>
        void wait( unique_lock<mutex>& lock, TPredicate predicate )
        {
            condition_variable_any::wait( lock, predicate );
        }
        /** @copydoc condition_variable_any::wait_for */
        template <class TPredicate>
        bool wait_for( unique_lock<mutex>& lock, std::chrono::milliseconds timeout, TPredicate predicate )
        {
            return condition_variable_any::wait_for( lock, timeout, predicate );
        }
    };
#endif

    /**
     * @struct WindowMessageWait
     * @brief 창을 가진 스레드가 다른 스레드를 조건 변수로 기다릴 때 씁니다. 기다리는 동안 그 창에 온 보낸 메시지를 처리합니다(`ThreadUtil::dispatchSentWindowMessages`).
     */
    struct WindowMessageWait
    {
        /** @brief @p predicate 가 true 가 될 때까지 기다립니다. 조건은 @p lock 을 쥔 채, 메시지 처리는 놓은 채 합니다. 알림은 바로 받고, 메시지만 1 ms 마다 본다(조건 변수는 메시지로 깨지 않는다). */
        template <class TConditionVariable, class TLock, class TPredicate>
        static void wait( TConditionVariable& conditionVariable, unique_lock<TLock>& lock, TPredicate predicate ) SW_NO_THREAD_SAFETY_ANALYSIS
        {
#if defined( SW_PLATFORM_WINDOWS )
            while ( conditionVariable.wait_for( lock, std::chrono::milliseconds{ 1 }, predicate ) == false )
            {
                lock.unlock();
                ThreadUtil::dispatchSentWindowMessages();
                lock.lock();
            }
#elif defined( SW_PLATFORM_POSIX )
            conditionVariable.wait( lock, predicate );
#else
    #error "Unsupported platform"
#endif
        }
    };
} // namespace sw
