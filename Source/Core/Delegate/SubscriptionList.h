/**
 * @file Core/Delegate/SubscriptionList.h
 * @brief 구독을 내주는 쪽이 멤버로 드는 구독 목록입니다 — 믹스인 상속(`private SubscriptionSource`) 대신 합성으로 씁니다.
 * @details 등록 하나를 가리키는 열쇠(@p TKey)로 구독을 내주고, 구독이 풀리면 생성자로 받은 해제 델리게이트가 그 열쇠로 불린다.
 *          - `SubscriptionList<>`(열쇠 `uint64`): 번호(`IDAllocator`)로 찾는 값 있는 등록(명령 처리기 · 받은 편지함 · 주제 구독).
 *          - `SubscriptionList<T*>`(열쇠 항목 주소): 등록 하나가 항목 하나인 주인(컴포넌트 · 처리기를 빌려 드는 레지스트리). 해제 함수가 그 형식의 포인터를
 *            받으므로 주인이 id 를 주소로 되돌리거나, 종류 여럿을 한 목록에 섞어 id 에 종류 비트를 싣지 않는다(종류마다 목록 하나).
 *            해제 함수는 항목을 역참조하지 않고 주소로만 찾는다(항목이 소멸 중에 구독을 놓는다). 주인은 해제 함수에서 자기 잠금을 잡는다(목록은 잠금을 들지 않는다).
 *          해제 델리게이트가 주인 주소를 들므로 주인은 복사 · 이동하지 않는 객체여야 한다(서브시스템 · 레지스트리). 출처 자체가 값으로 오가는
 *          것(`MulticastDelegate` · `DelegateSlot`)은 `SubscriptionSource` 를 그대로 상속한다 — 이동 생성자가 구독을 새 자리로 데려간다.
 *
 *          class UIScreen
 *          {
 *              void releaseSubscription( uint64 id );
 *              SubscriptionList<> _subscriptions{ SubscriptionList<>::ReleaseFunction::create<&UIScreen::releaseSubscription>( this ) };
 *          };
 *
 *          항목을 `RegistrationList` 에 두는 주인은 `RegistrationList::addSubscribed` 가 이 목록을 안에 들고 대신 낸다.
 */
#pragma once
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"

#include <type_traits>

namespace sw
{
    /**
     * @class SubscriptionListImpl
     * @brief 살아 있는 구독을 들고, 풀린 구독을 주인의 해제 델리게이트로 알리는 목록입니다. 사라지면 남은 구독을 모두 무효화합니다.
     * @details 쓰는 이름은 닫기를 맡는 래퍼의 별칭 `SubscriptionList` 이다.
     * @tparam TKey 등록 열쇠 — `uint64` 번호나 항목 포인터
     */
    template <typename TKey>
    class SubscriptionListImpl : public SubscriptionSource
    {
        static_assert( std::is_same_v<TKey, uint64> || std::is_pointer_v<TKey>, "SubscriptionList keys are uint64 ids or item pointers" );

    public:
        /** @brief 열쇠 @p key 의 구독이 풀렸을 때 부르는 주인의 함수입니다. 목록 잠금은 풀려 있다. */
        using ReleaseFunction = Delegate<void( TKey )>;

        explicit SubscriptionListImpl( const ReleaseFunction& onRelease ) noexcept
            : _onRelease{ onRelease }
        {
        }

        SubscriptionListImpl( const SubscriptionListImpl& )            = delete;
        SubscriptionListImpl& operator=( const SubscriptionListImpl& ) = delete;
        SubscriptionListImpl( SubscriptionListImpl&& )                 = delete;
        SubscriptionListImpl& operator=( SubscriptionListImpl&& )      = delete;

        /** @brief 등록 @p key 를 소유하는 구독을 만듭니다. 항목 열쇠는 해제 함수 없이 내주지 않는다(풀릴 때 부를 곳이 없다). */
        [[nodiscard]] Subscription issue( const TKey key ) noexcept
        {
            if constexpr ( std::is_pointer_v<TKey> )
                SW_ASSERT( _onRelease.isBound() );
            return issueSubscription( toID( key ) );
        }
        /** @brief @p subscription 이 이 목록이 내준 살아 있는 구독이면 그 열쇠, 아니면 0(nullptr)입니다. */
        [[nodiscard]] TKey findIssued( const Subscription& subscription ) const noexcept { return fromID( findIssuedID( subscription ) ); }
        /** @brief 등록 @p key 의 구독 하나를 무효화합니다(해제 델리게이트는 부르지 않는다 — 한 번 쓰고 끝난 등록). */
        void detach( const TKey key ) noexcept { detachSubscription( toID( key ) ); }
        /** @brief 살아 있는 구독을 모두 무효화합니다(해제 델리게이트는 부르지 않는다 — 주인이 등록을 따로 비운다). */
        void detachAll() noexcept { detachAllSubscriptions(); }

    protected:
        /** @brief 닫기는 래퍼가 먼저 한다 — 다른 스레드에서 진행 중인 해제 델리게이트가 끝날 때까지 기다린다(주인이 이 목록을 맨 끝 멤버로 두면 주인의 다른 멤버보다 먼저 닫힌다). */
        ~SubscriptionListImpl() override = default;

    private:
        static uint64 toID( const TKey key ) noexcept
        {
            if constexpr ( std::is_pointer_v<TKey> )
                return static_cast<uint64>( reinterpret_cast<uintptr_t>( key ) );
            else
                return key;
        }
        static TKey fromID( const uint64 id ) noexcept
        {
            if constexpr ( std::is_pointer_v<TKey> )
                return reinterpret_cast<TKey>( static_cast<uintptr_t>( id ) );
            else
                return id;
        }

        void releaseSubscription( const uint64 id ) override
        {
            if ( _onRelease.isBound() )
                _onRelease( fromID( id ) );
        }

    private:
        ReleaseFunction _onRelease;
    };

    template <typename TKey = uint64>
    using SubscriptionList = SubscriptionSourceOf<SubscriptionListImpl<TKey>>;

    /**
     * @class SubscriptionCounterImpl
     * @brief 내준 구독 가운데 살아 있는 수만 세는 출처입니다. 까닭마다 자기 구독을 쥐는 멈춤 표(`CharacterControllerComponent::suspend`)가 씁니다.
     * @details 등록마다 값이 없어 열쇠를 가르지 않는다(모든 구독이 같은 id). 수는 원자라 다른 스레드(물리 스텝)가 잠금 없이 읽는다.
     *          쓰는 이름은 별칭 `SubscriptionCounter` 이고, 주인은 이것을 맨 끝 멤버로 둔다(먼저 닫혀 진행 중인 해제가 끝난다).
     */
    class SubscriptionCounterImpl : public SubscriptionSource
    {
    public:
        SubscriptionCounterImpl() noexcept = default;

        SubscriptionCounterImpl( const SubscriptionCounterImpl& )            = delete;
        SubscriptionCounterImpl& operator=( const SubscriptionCounterImpl& ) = delete;
        SubscriptionCounterImpl( SubscriptionCounterImpl&& )                 = delete;
        SubscriptionCounterImpl& operator=( SubscriptionCounterImpl&& )      = delete;

        /** @brief 수를 하나 올리고, 놓으면 내리는 구독을 줍니다. */
        [[nodiscard]] Subscription issue() noexcept
        {
            _liveCount.fetch_add( 1, std::memory_order_relaxed );
            return issueSubscription( kHeldID );
        }
        /** @brief 살아 있는 구독이 하나라도 있으면 true 입니다. 아무 스레드에서 읽어도 된다. */
        bool hasLiveSubscription() const noexcept { return _liveCount.load( std::memory_order_relaxed ) > 0; }

    protected:
        ~SubscriptionCounterImpl() override = default;

    private:
        static constexpr uint64 kHeldID = 1; ///< 모든 구독의 id — 0 은 빈 구독의 id 라 피한다

        void releaseSubscription( const uint64 /*id*/ ) override { _liveCount.fetch_sub( 1, std::memory_order_relaxed ); }

    private:
        atomic<uint32> _liveCount{ 0 };
    };

    using SubscriptionCounter = SubscriptionSourceOf<SubscriptionCounterImpl>;
} // namespace sw
