/**
 * @file condition_variable.h
 * @brief `sw::unique_lock` 으로 기다리고 시한을 `Duration` 으로 받는 조건 변수(`sw::condition_variable`)입니다.
 * @details `std::condition_variable` 은 `std::unique_lock<std::mutex>` 만 받아 엔진 잠금과 함께 쓸 수 없고, `std::condition_variable_any` 는 엔진 잠금 위에 제 `std::mutex` 를 하나 더
 *          잠근다(알림마다도). 여기서는 `EventCount` 의 세대 워드 하나에서 잠들어 안쪽 잠금이 없고, 기다리는 스레드가 없으면 알림은 원자 변수 하나를 읽고 끝난다.
 *          세대로 알림을 세는 꼴은 Android bionic `pthread_cond` · Rust 표준 라이브러리의 futex 조건 변수와 같다.
 */
#pragma once
#include "Core/Concurrency/Futex.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Time/Duration.h"

namespace sw
{
    /**
     * @class condition_variable
     * @brief 다른 스레드가 상태를 바꿨다고 알릴 때까지 잠금을 놓고 잠듭니다.
     * @details 이유 없이 깰 수 있으므로 조건 없는 `wait` 는 부르는 쪽이 반복문에서 조건을 다시 봅니다.
     *          기다리던 `wait` 가 모두 돌아온 뒤에 파괴해야 합니다(깬 스레드가 대기자 수를 내린다. `std` 는 알리기만 하면 파괴할 수 있다).
     */
    class condition_variable
    {
    public:
        condition_variable()                                       = default;
        condition_variable( const condition_variable& )            = delete;
        condition_variable& operator=( const condition_variable& ) = delete;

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
        /** @brief @p predicate 가 true 가 되거나 @p timeout 이 지날 때까지 기다립니다. 돌아올 때의 조건 값을 돌려줍니다. */
        template <class TLock, class TPredicate>
        bool wait_for( unique_lock<TLock>& lock, Duration timeout, TPredicate predicate ) SW_NO_THREAD_SAFETY_ANALYSIS
        {
            const Duration start = readMonotonicTime();
            while ( predicate() == false )
            {
                // 시작 + 시한이 아니라 경과를 뺀다 — "사실상 무제한" 인 큰 시한에서 합이 넘친다.
                const Duration remaining = timeout - ( readMonotonicTime() - start );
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
} // namespace sw
