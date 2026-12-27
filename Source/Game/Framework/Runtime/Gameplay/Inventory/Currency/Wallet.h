/**
 * @file Wallet.h
 * @brief 통화를 여러 개 가진 지갑입니다. 가게(`ShopCatalog.h`)와 따로 둔다 — 지갑만 쓰는 게임 모드 · 키트가 가게 카탈로그 · 인벤토리 · 조건식 헤더를 끌어오지 않게.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;

    /** @brief 지갑의 통화 하나입니다. */
    REFLECT()
    struct WalletBalance
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _currency{};
        PROPERTY()
        int64 _amount{ 0 };
    };

    /** @brief 지갑의 변화 하나입니다. 화면의 "+20 Gold" 같은 표시에 씁니다. */
    struct WalletEvent
    {
        hashed_string _currency{};
        int64         _delta{ 0 };   ///< 더한 값(쓰면 음수)
        int64         _balance{ 0 }; ///< 바뀐 뒤 잔액
    };

    /**
     * @class Wallet
     * @brief 통화 여러 개(이름 → int64)를 담습니다. 통화 이름은 데이터이므로 장르마다 정합니다("Gold", "Credits", "Souls", "Tickets").
     * @details 잔액이 음수(빚)가 되는 것은 `charge` 로만 가능하다. 쓰기는 `trySpend` 로 하고, 잔액이 모자라거나 빚이 있으면 아무것도 바꾸지 않는다(0 을 쓰는 것은 빚이 있어도 된다). 통화 순서는 처음 만난 순서이다. 화면과 세이브가 같은 순서를 쓰도록 결정적으로 정한 것이다.
     */
    REFLECT( ReadValidate = validateRead )
    class SW_GAME_API Wallet
    {
    public:
        REFLECT_BODY();

        static constexpr StateFormatDesc kStateFormat{ "WALT" };

        /** @brief @p amount 를 더하고 true 를 반환합니다. 0 이하이면 그대로 두고 false 이고, 통화가 비었거나 잔액이 int64 를 넘으면 오류 로그를 남기고 false 입니다(반환값을 보지 않는 부르는 쪽도 지급이 버려진 것을 안다). */
        bool add( const hashed_string& currency, int64 amount );
        /** @brief 잔액이 @p amount 이상이면 빼고 true 를 반환합니다. 모자라면 그대로 두고 false 를 반환합니다. */
        [[nodiscard]] bool trySpend( const hashed_string& currency, int64 amount );
        /**
         * @brief 값 목록 @p listCost 를 모두 낼 수 있을 때만 모두 빼고 true 를 반환합니다. 한 줄이라도 모자라면 아무것도 바꾸지 않습니다.
         * @details 줄의 통화 칸 · 양 칸을 멤버 포인터로 받는다 — `wallet.trySpendAll<&RTSResourceAmount::_resource, &RTSResourceAmount::_amount>( def._listCost )`.
         *          줄마다 `canAfford` 를 보고 줄마다 `trySpend` 하면 같은 통화가 두 줄일 때 앞 줄만 빠진다.
         */
        template <auto CurrencyMember, auto AmountMember, typename TList>
        [[nodiscard]] bool trySpendAll( const TList& listCost )
        {
            if ( canAffordAll<CurrencyMember, AmountMember>( listCost ) == false )
                return false;
            bool bAllSpent = true;
            for ( const typename TList::value_type& cost : listCost )
            {
                bAllSpent = trySpend( cost.*CurrencyMember, static_cast<int64>( cost.*AmountMember ) ) && bAllSpent;
            }
            return bAllSpent;
        }
        /** @brief @p amount 를 거절 없이 뺍니다. 0 보다 커야 합니다. 운영비나 급여처럼 미룰 수 없는 지출에 쓰며, 잔액이 음수(빚)가 될 수 있습니다. 빚이 있으면 `trySpend` 는 거절됩니다. 빚이 int64 를 넘으면(오류 로그) 빼지 않고 false 입니다. */
        bool charge( const hashed_string& currency, int64 amount );
        /** @brief 잔액을 @p amount 로 설정합니다. 세이브 불러오기와 치트에 씁니다. 이벤트는 내지 않습니다. */
        void setBalance( const hashed_string& currency, int64 amount );
        void clear();
        /** @brief 쌓인 변화를 넘겨 주고 비웁니다. */
        void pollEvents( vector<WalletEvent>& outListEvent );
        /**
         * @brief 통화마다 이름과 잔액을 처음 만난 순서로 씁니다(리플렉션 상태 칸).
         *        `writeState` 가 쓴 바이트로 모두 복원합니다. 알림은 없습니다. 통화 이름이 비어 있으면 false 를 반환하고 상태는 바뀌지 않습니다. 음수 잔액(빚)도 그대로 복원합니다.
         */
        SW_DECLARE_STATE_IO();
        /** @brief 읽기 검사입니다. 이름이 빈 통화를 거절한다(이름 칸은 범위로 적을 수 없다). 지갑을 칸으로 든 형식의 상태 읽기도 이 검사를 탄다. */
        void validateRead( ValidationContext& context ) const;
        /** @brief 상태를 읽은 뒤 처리기(`SW_SERIALIZE_POST_READ`)가 부릅니다. 읽기 전 알림을 버리고 판을 올린다. */
        void finishStateRead();

        int64 getBalance( const hashed_string& currency ) const;
        /** @brief @p amount 를 더해도 잔액이 int64 를 넘지 않으면 true 입니다. 거래가 `add` 의 넘침 오류 로그 없이 먼저 묻습니다. */
        bool canAdd( const hashed_string& currency, int64 amount ) const;
        bool canAfford( const hashed_string& currency, int64 amount ) const { return isCovered( getBalance( currency ), amount ); }
        /** @brief 값 목록 @p listCost 를 모두 낼 수 있으면 true 입니다(`trySpendAll` 이 받는 목록). 같은 통화가 여러 줄이면 합으로 보고, 통화가 비었거나 양이 음수인 줄이 있으면 false 입니다. */
        template <auto CurrencyMember, auto AmountMember, typename TList>
        [[nodiscard]] bool canAffordAll( const TList& listCost ) const
        {
            for ( const typename TList::value_type& cost : listCost )
            {
                const hashed_string& currency = cost.*CurrencyMember;
                if ( currency.empty() )
                    return false;
                int64 total = 0;
                for ( const typename TList::value_type& other : listCost )
                {
                    const int64 amount = static_cast<int64>( other.*AmountMember );
                    if ( amount < 0 )
                        return false;
                    if ( other.*CurrencyMember == currency )
                        total += amount;
                }
                if ( canAfford( currency, total ) == false )
                    return false;
            }
            return true;
        }
        /** @brief 잔액 @p balance 로 @p amount 를 낼 수 있는지입니다. 공짜는 빚(음수 잔액)이 있어도 됩니다. 지갑 없이 잔액만 받은 쪽(상점 화면)도 이 판정을 씁니다. */
        static bool                  isCovered( int64 balance, int64 amount ) { return amount == 0 || amount <= balance; }
        const vector<WalletBalance>& getBalances() const { return _listBalance; }
        uint32                       getRevision() const { return _revision; }

    private:
        WalletBalance& getOrCreateBalance( const hashed_string& currency );

    private:
        PROPERTY( RuntimeState )
        vector<WalletBalance> _listBalance{};
        PROPERTY( Transient )
        NotificationBuffer<WalletEvent> _eventBuffer{};
        PROPERTY( Transient )
        uint32 _revision{ 0 };
    };
} // namespace sw
