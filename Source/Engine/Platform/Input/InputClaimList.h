/**
 * @file InputClaimList.h
 * @brief 구독을 쥔 동안 남는 값 목록 `InputClaimList` 를 선언합니다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"

namespace sw
{
    /**
     * @class InputClaimList
     * @brief 구독을 쥔 동안 남는 값들의 목록입니다(쥔 차례 — 뒤가 나중). 구독이 풀리면 그 값을 빼고 주인에게 알립니다.
     * @details 값 · 번호 · 구독을 한 자리에 둔다 — 마우스 잠금 · 방아쇠 효과 · 공유 레이어가 넣고 빼는 규칙을 저마다 적지 않는다. 구독이 이 객체를 가리키므로 옮기지 않는다.
     */
    template <typename TValue>
    class InputClaimList
    {
    public:
        /** @param onReleased 구독이 풀려 값 하나를 뺀 뒤 부릅니다. 할 일이 없으면 빈 델리게이트입니다. */
        explicit InputClaimList( Delegate<void()> onReleased )
            : _listClaim{}
            , _onReleased{ std::move( onReleased ) }
            , _lastID{ 0 }
            , _subscriptionTarget{ SW_DELEGATE_METHOD( Subscription::Target<uint64>::ReleaseFunction, &InputClaimList::release, this ) }
        {
        }

        /** @brief 값을 맨 뒤에 넣고 구독을 냅니다. */
        [[nodiscard]] Subscription add( TValue value )
        {
            _listClaim.push_back( Claim{ std::move( value ), ++_lastID } );
            return _subscriptionTarget.makeSubscription( _lastID );
        }
        /** @brief 값을 모두 비우고 낸 구독을 무효로 합니다. 알리지 않습니다. */
        void clear()
        {
            _subscriptionTarget.detachAll();
            _listClaim.clear();
        }
        /** @brief 쥔 것이 없으면 true 입니다. */
        bool isEmpty() const { return _listClaim.empty(); }
        /** @brief 가장 나중에 쥔 값입니다. 없으면 nullptr 입니다. */
        const TValue* findLast() const { return _listClaim.empty() ? nullptr : &_listClaim.back()._value; }
        /** @brief 쥔 차례로 값마다 @p visit 를 부릅니다. */
        template <typename TVisit>
        void forEach( TVisit&& visit )
        {
            for ( Claim& claim : _listClaim )
            {
                visit( claim._value );
            }
        }

    private:
        struct Claim
        {
            TValue _value{};
            uint64 _id{ 0 };
        };

        void release( uint64 id )
        {
            (void)VectorUtil::removeSingleBy<&Claim::_id>( _listClaim, id );
            if ( _onReleased.isBound() )
                _onReleased();
        }

    private:
        vector<Claim>                _listClaim;
        Delegate<void()>             _onReleased;
        uint64                       _lastID;
        Subscription::Target<uint64> _subscriptionTarget; ///< 맨 끝 — 다른 멤버보다 먼저 닫힌다
    };
} // namespace sw
