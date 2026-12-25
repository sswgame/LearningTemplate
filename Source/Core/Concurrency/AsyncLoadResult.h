/**
 * @file AsyncLoadResult.h
 * @brief 다른 스레드가 채우는 비동기 읽기 결과 하나(단계와 값)입니다.
 * @details 워커는 `getValueToFill` 로 값을 채운 뒤 `publish` 로 단계를 release 로 올리고, 주인 스레드는 `getState`(acquire)가 `Pending` 이 아닐 때만 `getValue` 로 값을 만진다.
 *          보통 완료 콜백과 `shared_ptr` 로 나눠 든다. 취소하면 주인 쪽만 놓고, 늦게 끝난 워커는 아무도 보지 않는 결과를 채운다.
 *          단계를 `AsyncLoadState` 로 들어 쓰는 쪽마다 0 · 1 · 2 같은 수를 따로 정하지 않는다(Core/Base 는 atomic 을 볼 수 없어 이 층에 둔다).
 */
#pragma once
#include "Core/Base/AsyncLoadState.h"
#include "Core/Base/Macros.h"
#include "Core/Concurrency/atomic.h"

namespace sw
{
    /**
     * @class AsyncLoadResult
     * @brief 워커가 한 번 채우고 주인 스레드가 가져가는 비동기 결과입니다. @p TValue 는 결과 값(바이트 · 씬 오브젝트 목록)입니다.
     */
    template <typename TValue>
    class AsyncLoadResult
    {
    public:
        /** @brief 워커가 값을 다 채운 뒤 끝난 단계(`Ready` · `Failed`)를 올립니다. 한 번만 부릅니다. */
        void publish( AsyncLoadState state )
        {
            SW_ASSERT( state == AsyncLoadState::Ready || state == AsyncLoadState::Failed );
            _state.store( state, std::memory_order_release );
        }

        /** @brief 지금 단계입니다. `Pending` 이 아니면 워커가 쓴 값이 이 스레드에 보입니다. */
        AsyncLoadState getState() const { return _state.load( std::memory_order_acquire ); }
        /** @brief 워커가 채울 값입니다. `publish` 전에만 씁니다. */
        TValue& getValueToFill()
        {
            SW_ASSERT( _state.load( std::memory_order_relaxed ) == AsyncLoadState::Pending );
            return _value;
        }
        /** @brief 끝난 결과의 값입니다. `getState` 가 `Pending` 이 아닌 것을 본 주인 스레드만 씁니다. */
        TValue& getValue()
        {
            SW_ASSERT( getState() != AsyncLoadState::Pending );
            return _value;
        }
        /** @brief `getValue` 의 읽기 판입니다. */
        const TValue& getValue() const
        {
            SW_ASSERT( getState() != AsyncLoadState::Pending );
            return _value;
        }

    private:
        atomic<AsyncLoadState> _state{ AsyncLoadState::Pending };
        TValue                 _value{};
    };
} // namespace sw
