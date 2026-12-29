/**
 * @file HubCardGameInfo.h
 * @brief 카드 탁자의 게임 종류마다의 덱 · 화면 글 · 행동 고르기 · 판 돌리기입니다. 종류를 더할 때는 `HubCardGameType` 의 열거 줄과 이 표의 줄 하나를 더합니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Game/Samples/Hub/CardTable/HubCardTableComponent.h"

namespace sw
{
    class CardPile;

    /** @brief 게임 종류 하나의 줄입니다. */
    struct HubCardGameInfo
    {
        /** @brief 방의 행동을 다시 돌린 판의 차례와 승자입니다. */
        struct TurnState
        {
            int32 _currentSeat{ 0 };
            int32 _winner{ 0 }; ///< `HubCardSeatView::_winner` 와 같은 뜻
        };

        int32 _deckCardCount; ///< 받은 모습의 카드 번호가 안이어야 하는 상한(미포함)
        bool  _bShowsTopCard; ///< 탁자에 `_topCardID` 한 장도 보인다
        void ( *_makeDeck )( CardPile& outDeck );
        /** @brief 카드 하나의 화면 글입니다(그릴 때 지금 언어로 풀린다). 번호는 덱 안이어야 합니다. */
        string ( *_makeCardText )( const CardPile& deck, uint16 cardID );
        /** @brief 점수 · 칩 · 팟 줄입니다. */
        string ( *_makeStatusText )( const HubCardSeatView& view );
        /** @brief 남의 차례에도 낼 수 있는 행동이면 true 입니다. */
        bool ( *_isOutOfTurnAllowed )( const CardAction& action );
        /** @brief 카드를 내지 않는 행동의 이름을 행동 종류로 바꿉니다. 이 게임에 없는 이름이면 비었습니다. */
        optional<uint8> ( *_parseChoice )( const utf8* pName );
        /** @brief 모습에서 고를 행동입니다(`HubCardTurnPolicy::chooseAction`). */
        CardAction ( *_chooseAction )( const HubCardSeatView& view, bool bAlternate );
        /** @brief 방을 다시 돌린 판이 끝나지 않았고 @p action 을 받으면 true 입니다. */
        bool ( *_isActionAllowed )( const HubCardTurnPolicy& policy, const TurnRoom& room, int32 seat, const CardAction& action );
        /** @brief 방을 다시 돌린 차례와 승자입니다. 다시 돌릴 수 없으면 비었습니다. */
        optional<TurnState> ( *_computeTurnState )( const HubCardTurnPolicy& policy, const TurnRoom& room );
        /** @brief 방을 다시 돌려 자리 @p seat 가 볼 모습을 채웁니다. */
        bool ( *_fillSeatView )( const HubCardTurnPolicy& policy, const TurnRoom& room, int32 seat, HubCardSeatView& outView );

        /** @brief @p type 의 줄입니다. 종류 밖 값(바깥 바이트 · 구간 밖 방 번호)이면 nullptr 입니다. */
        [[nodiscard]] static const HubCardGameInfo* find( HubCardGameType type );
    };
} // namespace sw
