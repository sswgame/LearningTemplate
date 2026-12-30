/**
 * @file scoped_lock.h
 * @brief 잠금 계약 분석(clang `-Wthread-safety`)이 알아보는 std 모양 잠금 가드입니다 — `sw::scoped_lock` · `sw::unique_lock` · `sw::shared_lock`.
 * @details `std::scoped_lock` · `lock_guard` · `unique_lock` · `shared_lock` 은 MSVC STL 에 능력 주석이 없어 분석이 그 범위를 잠긴 범위로 보지 못한다.
 *          그래서 std 의 이름 · 멤버 · 태그를 그대로 쓰는 자체 가드로 잠그고, `std::` 가드는 직접 쓰지 않는다. 잠금 타입(`sw::mutex` · `sw::spin_lock`)과 함께 쓴다 —
 *          `lock` · `unlock`(공유는 `lock_shared` · `unlock_shared`, 둘 이상을 함께 잡으면 `try_lock` 도)이 있는 타입이면 된다.
 *          std 잠금 구성(`SW_ENABLE_STL_MUTEX`)에서는 `sw::unique_lock` 이 `std::unique_lock` 의 별칭이다 — 그 구성의 `std::condition_variable` 이 그것만 받는다.
 */
#pragma once
#include "Core/Concurrency/ThreadRole.h"

#include <mutex>
#include <tuple>

namespace sw
{
    // ------------------------------------------------------------------------------
    // 1) 잠금 가드 — 분석(-Wthread-safety)이 알아보는 RAII. std::scoped_lock 은 표준 라이브러리에 주석이 없어 분석이 못 본다
    // ------------------------------------------------------------------------------
    /**
     * @brief 생성에서 잠금들을 독점으로 잡고 소멸에서 풉니다(`std::scoped_lock` 자리). `SW_GUARDED_BY` 멤버를 만지는 자리는 이 가드를 씁니다.
     * @details 둘 이상이면 종류가 달라도 교착 없이(`std::lock`) 잡는다. 본문은 팩 전개와 주석 없는 `std::lock` 이라 분석하지 않고
     *          (SW_NO_THREAD_SAFETY_ANALYSIS), 쓰는 쪽은 선언의 주석으로 분석된다.
     */
    template <class... TLock>
    class SW_SCOPED_CAPABILITY scoped_lock
    {
        static_assert( sizeof...( TLock ) > 0, "scoped_lock needs at least one lock - an empty guard protects nothing" );

    public:
        explicit scoped_lock( TLock&... lock ) SW_ACQUIRE_LOCK( lock... ) SW_NO_THREAD_SAFETY_ANALYSIS
            : _tupleLock{ lock... }
        {
            if constexpr ( sizeof...( TLock ) == 1 )
                ( lock.lock(), ... );
            else
                std::lock( lock... );
        }

        ~scoped_lock() SW_RELEASE_LOCK() SW_NO_THREAD_SAFETY_ANALYSIS
        {
            std::apply( []( TLock&... lock ) SW_NO_THREAD_SAFETY_ANALYSIS
            { ( lock.unlock(), ... ); },
                        _tupleLock );
        }

        scoped_lock( const scoped_lock& )            = delete;
        scoped_lock& operator=( const scoped_lock& ) = delete;

    private:
        std::tuple<TLock&...> _tupleLock;
    };

    /**
     * @brief 생성에서 @p TLock 을 공유로 잡고 소멸에서 풉니다(`std::shared_lock` 자리).
     */
    template <class TLock>
    class SW_SCOPED_CAPABILITY shared_lock
    {
    public:
        explicit shared_lock( TLock& lock ) SW_ACQUIRE_SHARED_LOCK( lock )
            : _lock{ lock }
        {
            _lock.lock_shared();
        }

        ~shared_lock() SW_RELEASE_LOCK()
        {
            _lock.unlock_shared();
        }

        shared_lock( const shared_lock& )            = delete;
        shared_lock& operator=( const shared_lock& ) = delete;

    private:
        TLock& _lock;
    };

#if defined( SW_ENABLE_STL_MUTEX )
    template <class TLock>
    using unique_lock = std::unique_lock<TLock>;
#else
    /**
     * @brief 범위 안에서 놓았다 다시 잡을 수 있는 독점 가드입니다(`std::unique_lock` 자리). 조건 변수(`condition_variable::wait`)에 넘기고,
     *        잠금 밖에서 할 일 앞뒤로 `unlock` · `lock` 합니다. 늦게 잡을 때는 `std::defer_lock` 으로 만들고 `lock` · `try_lock` 합니다.
     * @details 옮기거나(이동) 함수 밖으로 돌려줄 수 없다 — 분석이 잠금이 어디 있는지 범위로 따라가게 한다. 가드 자신의 본문은 쥠 여부가 값(`_bOwned`)이라
     *          분석하지 않는다(SW_NO_THREAD_SAFETY_ANALYSIS) — 쓰는 쪽은 선언의 주석으로 분석된다.
     */
    template <class TLock>
    class SW_SCOPED_CAPABILITY unique_lock
    {
    public:
        explicit unique_lock( TLock& lock ) SW_ACQUIRE_LOCK( lock ) SW_NO_THREAD_SAFETY_ANALYSIS
            : _lock{ lock },
              _bOwned{ SW_TRUE }
        {
            _lock.lock();
        }

        unique_lock( TLock& lock, std::defer_lock_t ) SW_EXCLUDES_LOCK( lock ) SW_NO_THREAD_SAFETY_ANALYSIS
            : _lock{ lock },
              _bOwned{ SW_FALSE }
        {
        }

        ~unique_lock() SW_RELEASE_LOCK() SW_NO_THREAD_SAFETY_ANALYSIS
        {
            if ( _bOwned )
                _lock.unlock();
        }

        unique_lock( const unique_lock& )            = delete;
        unique_lock& operator=( const unique_lock& ) = delete;

        void lock() SW_ACQUIRE_LOCK() SW_NO_THREAD_SAFETY_ANALYSIS
        {
            _lock.lock();
            _bOwned = SW_TRUE;
        }

        [[nodiscard]] bool try_lock() SW_TRY_ACQUIRE_LOCK( true ) SW_NO_THREAD_SAFETY_ANALYSIS
        {
            _bOwned = _lock.try_lock();
            return _bOwned;
        }

        void unlock() SW_RELEASE_LOCK() SW_NO_THREAD_SAFETY_ANALYSIS
        {
            _bOwned = SW_FALSE;
            _lock.unlock();
        }

    private:
        TLock& _lock;
        uint8  _bOwned : 1;
    };
#endif
} // namespace sw
