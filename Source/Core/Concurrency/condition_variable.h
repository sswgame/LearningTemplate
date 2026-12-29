/**
 * @file condition_variable.h
 * @brief `sw::unique_lock` 으로 기다리고 시한을 `Duration` 으로 받는 조건 변수(`sw::condition_variable`)입니다.
 * @details `std::condition_variable` 은 `std::unique_lock<std::mutex>` 만 받아 엔진 잠금(`sw::mutex` 의 관찰 · 쥔 수 세기)과 함께 쓸 수 없고, 시한에 `std::chrono` 단위를
 *          요구한다. 이 형식이 `std::condition_variable_any` 를 쓰는 한 곳이라 부르는 쪽은 `Duration` 만 안다(언리얼 `FConditionVariable`).
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Concurrency/scoped_lock.h"

#include <condition_variable>
#include <utility>

namespace sw
{
    /**
     * @class condition_variable
     * @brief 다른 스레드가 상태를 바꿨다고 알릴 때까지 잠금을 놓고 잠듭니다.
     * @details 이유 없이 깰 수 있으므로 조건 없는 `wait` 는 부르는 쪽이 반복문에서 조건을 다시 봅니다.
     */
    class condition_variable
    {
    public:
        condition_variable()                                       = default;
        condition_variable( const condition_variable& )            = delete;
        condition_variable& operator=( const condition_variable& ) = delete;

        /** @brief 기다리는 스레드 하나를 깨웁니다. */
        void notify_one() noexcept { _cv.notify_one(); }
        /** @brief 기다리는 스레드를 모두 깨웁니다. */
        void notify_all() noexcept { _cv.notify_all(); }

        /** @brief @p lock 을 놓고 잠들었다가 깨면 다시 쥡니다. */
        template <class TLock>
        void wait( unique_lock<TLock>& lock )
        {
            _cv.wait( lock );
        }
        /** @brief @p predicate 가 true 가 될 때까지 기다립니다. 조건은 @p lock 을 쥔 채 부릅니다. */
        template <class TLock, class TPredicate>
        void wait( unique_lock<TLock>& lock, TPredicate predicate )
        {
            _cv.wait( lock, std::move( predicate ) );
        }
        /** @brief @p predicate 가 true 가 되거나 @p timeout 이 지날 때까지 기다립니다. 돌아올 때의 조건 값을 돌려줍니다. */
        template <class TLock, class TPredicate>
        bool wait_for( unique_lock<TLock>& lock, Duration timeout, TPredicate predicate )
        {
            return _cv.wait_for( lock, timeout.toChrono(), std::move( predicate ) );
        }

    private:
        std::condition_variable_any _cv;
    };
} // namespace sw
