/**
 * @file DelegateSlot.h
 * @brief 주인이 하나뿐인 콜백 칸입니다. 거는 쪽이 `Subscription` 을 받아 쥐고, 놓으면 칸이 빕니다.
 * @details `setXxxHook( delegate )` 처럼 칸 하나를 대입하는 setter 는 나중에 쓴 쪽이 앞의 것을 말없이 덮어쓰고, 떼는 쪽은 `{}` 를 대입하다가
 *          남이 건 것까지 지운다. 이 칸은 비어 있을 때만 걸리고(이미 차 있으면 단언 — 주인이 둘이라는 결함) 건 구독이 풀릴 때만 빈다.
 *          칸 자체가 먼저 사라지면 구독은 무효가 되어 아무것도 풀지 않는다(`SubscriptionSource`).
 *          "뒤에 건 쪽이 주인" 인 자리(핫 리로드에서 새 인스턴스가 옛 인스턴스보다 먼저 건다)만 `rebind` 로 갈아 끼운다(`ObserverSlot::rebind` 와 같은 뜻).
 *          칸에는 델리게이트나 창구 포인터(`IReloadableModuleClient*` 처럼 메서드가 여럿인 상향 호출)를 담는다.
 *          여러 쪽이 함께 들어야 하는 알림은 이것이 아니라 `MulticastDelegate` 를 쓴다.
 * @note 스레드: 거는 쪽 · 부르는 쪽이 같은 스레드여야 합니다. 다른 스레드가 잠금 없이 읽는 훅(렌더 스레드의 Present 훅 · 태스크 프로파일 훅)은 이 칸으로 바꾸지 않습니다 —
 *       구독이 풀리는 쓰기가 읽기와 겹칠 수 있다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Subscription.h"

namespace sw
{
    /**
     * @class DelegateSlotImpl
     * @brief 델리게이트(@p TDelegate — `Delegate<…>` 이나 그 별칭) 또는 창구 포인터 하나를 담는 칸입니다. `bind` 가 구독을 돌려주고, 그 구독이 풀리면 칸이 빕니다.
     * @details 쓰는 이름은 닫기를 맡는 래퍼의 별칭 `DelegateSlot` 이다.
     */
    template <typename TDelegate>
    class DelegateSlotImpl : public SubscriptionSource
    {
    public:
        using delegate_type = TDelegate;

        DelegateSlotImpl()                                     = default;
        DelegateSlotImpl( const DelegateSlotImpl& )            = delete;
        DelegateSlotImpl& operator=( const DelegateSlotImpl& ) = delete;
        /**
         * @brief 칸과 그 구독을 함께 옮깁니다(구독이 새 자리를 가리킨다). 칸을 담은 객체가 옮겨질 때 쓴다. 원본은 빈 칸이 된다.
         * @details 기본 이동이면 창구 포인터 칸은 원본에 값이 남아, 구독이 떠난 원본이 `isBound` 로 차 있다고 답하고 옛 창구를 부를 수 있었다.
         */
        DelegateSlotImpl( DelegateSlotImpl&& other ) noexcept
            : SubscriptionSource( static_cast<SubscriptionSource&&>( other ) )
            , _delegate{ std::exchange( other._delegate, delegate_type{} ) }
            , _bindingID{ other._bindingID }
        {
        }
        DelegateSlotImpl& operator=( DelegateSlotImpl&& other ) noexcept
        {
            if ( this != &other )
            {
                SubscriptionSource::operator=( static_cast<SubscriptionSource&&>( other ) );
                _delegate  = std::exchange( other._delegate, delegate_type{} );
                _bindingID = other._bindingID;
            }
            return *this;
        }

        /** @brief 칸에 @p delegate 를 겁니다. 칸이 이미 차 있으면 부른 쪽의 결함이라 단언합니다(주인이 둘이다). */
        [[nodiscard]] Subscription bind( delegate_type delegate )
        {
            SW_ASSERT( isBound() == false );
            _delegate = std::move( delegate );
            return issueSubscription( ++_bindingID );
        }

        /**
         * @brief 앞 값이 있어도 @p delegate 로 갈아 끼웁니다. 앞 구독은 무효가 되어 나중에 풀려도 새 값을 지우지 않습니다.
         * @details 뒤에 건 쪽이 주인인 자리만 쓴다. 이중 등록 결함을 단언으로 잡지 못하므로 `bind` 가 기본이다.
         */
        [[nodiscard]] Subscription rebind( delegate_type delegate )
        {
            detachSubscription( _bindingID );
            _delegate = std::move( delegate );
            return issueSubscription( ++_bindingID );
        }

        /** @brief 칸을 비우고 지금 구독을 무효로 만듭니다(주인이 내려가는 중이라 더 부르지 않을 때). */
        void clear()
        {
            detachSubscription( _bindingID );
            _delegate = delegate_type{};
        }

        /** @brief 칸이 차 있으면 true 입니다. */
        bool isBound() const
        {
            if constexpr ( std::is_pointer_v<delegate_type> )
                return _delegate != nullptr;
            else
                return _delegate.isBound();
        }
        /** @brief 걸린 델리게이트입니다(비어 있으면 묶이지 않은 델리게이트). */
        const delegate_type& get() const { return _delegate; }

    protected:
        /** @brief 닫기는 래퍼(`SubscriptionSourceOf`)가 먼저 한다. */
        ~DelegateSlotImpl() override = default;

        void releaseSubscription( uint64 id ) override
        {
            // 지금 건 것의 구독만 칸을 비운다(훑기가 비운 뒤 다시 건 것을 앞 구독이 지우지 않게).
            if ( id == _bindingID )
                _delegate = delegate_type{};
        }

    private:
        delegate_type _delegate{};
        uint64        _bindingID{ 0 }; ///< 지금 칸을 쥔 구독의 번호
    };

    template <typename TDelegate>
    using DelegateSlot = SubscriptionSourceOf<DelegateSlotImpl<TDelegate>>;
} // namespace sw
