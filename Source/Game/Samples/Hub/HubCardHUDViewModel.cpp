#include "pch.h"

#include "Game/Samples/Hub/HubCardHUDViewModel.h"

#include "Core/Base/Macros.h"
#include "Core/Container/vector.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Localization/LocalizedText.h"

#include "Game/Samples/Hub/HubCardTableComponent.h"

namespace sw
{
    namespace
    {
        struct HubCardHUDInternal
        {
            /** @brief 색의 표 키입니다(`SheddingCardColor` 차례 — 와일드는 색이 없다). */
            static constexpr const utf8* kArrColorKey[] = { SW_LOCKEYREF( "HubCard", "Red" ), SW_LOCKEYREF( "HubCard", "Yellow" ), SW_LOCKEYREF( "HubCard", "Green" ), SW_LOCKEYREF( "HubCard", "Blue" ) };
            /** @brief 숫자가 아닌 값의 표 키입니다(`SheddingCardValue::Skip` 부터 차례). */
            static constexpr const utf8* kArrValueKey[] = { SW_LOCKEYREF( "HubCard", "Skip" ), SW_LOCKEYREF( "HubCard", "Reverse" ), SW_LOCKEYREF( "HubCard", "DrawTwo" ), SW_LOCKEYREF( "HubCard", "Wild" ), SW_LOCKEYREF( "HubCard", "WildDrawFour" ) };
            static constexpr uint32      kFirstKeyValue = static_cast<uint32>( SheddingCardValue::Skip );
            // shortcut: 맞고 · 포커 카드는 문자열 표 없이 기호로 적는다(맞고는 월 + 종류 첫 글자 G Y T P = 광 · 열끗 · 띠 · 피, 포커는 숫자 + 무늬 c d h s). 카드 이름을 말로 보일 때 표 키로 올린다.
            static constexpr utf8 kArrHwatuKindMark[] = { 'G', 'Y', 'T', 'P' };
            static constexpr utf8 kArrPokerSuitMark[] = { 'c', 'd', 'h', 's' };

            /** @brief 셰딩 카드 하나의 화면 글입니다(그릴 때 지금 언어로 풀린다). */
            static string makeSheddingCardText( const CardPile& deck, uint16 cardID )
            {
                const Card& card = deck.getAt( cardID ); // 번호는 받을 때 덱 안인지 봤다(`readSeatView`)
                if ( card._suit >= SW_COUNT_OF( kArrColorKey ) )
                    return string( kArrValueKey[card._rank - kFirstKeyValue] ); // 와일드
                LocalizedMessage message = SW_LOCALIZED_MESSAGE( "HubCard", "Card" ).addKey( "color", kArrColorKey[card._suit] );
                if ( card._rank < kFirstKeyValue )
                    return message.addInteger( "value", card._rank ).str();
                return message.addKey( "value", kArrValueKey[card._rank - kFirstKeyValue] ).str();
            }

            static string makeMatgoCardText( const CardPile& deck, uint16 cardID )
            {
                const Card&   card = deck.getAt( cardID );
                StringBuilder text;
                text.append( static_cast<int32>( card._rank ) ).append( kArrHwatuKindMark[card._suit] );
                return text.toString();
            }

            static string makePokerCardText( const CardPile& deck, uint16 cardID )
            {
                const Card&   card = deck.getAt( cardID );
                StringBuilder text;
                switch ( card._rank )
                {
                    case StandardRank::kAce:
                        text.append( 'A' );
                        break;
                    case StandardRank::kJack:
                        text.append( 'J' );
                        break;
                    case StandardRank::kQueen:
                        text.append( 'Q' );
                        break;
                    case StandardRank::kKing:
                        text.append( 'K' );
                        break;
                    default:
                        text.append( static_cast<int32>( card._rank ) );
                        break;
                }
                text.append( kArrPokerSuitMark[card._suit] );
                return text.toString();
            }

            /** @brief 종류에 맞는 덱입니다(카드 번호가 덱의 칸 번호다). */
            static void makeDeck( HubCardGameKind kind, CardPile& outDeck )
            {
                switch ( kind )
                {
                    case HubCardGameKind::Shedding:
                        SheddingCardGame::makeDeck( outDeck );
                        break;
                    case HubCardGameKind::Matgo:
                        HwatuDeck::makeDeck( outDeck );
                        break;
                    case HubCardGameKind::Poker:
                        CardPile::makeStandardDeck( outDeck );
                        break;
                }
            }

            static string makeCardText( HubCardGameKind kind, const CardPile& deck, uint16 cardID )
            {
                switch ( kind )
                {
                    case HubCardGameKind::Shedding:
                        return makeSheddingCardText( deck, cardID );
                    case HubCardGameKind::Matgo:
                        return makeMatgoCardText( deck, cardID );
                    case HubCardGameKind::Poker:
                        return makePokerCardText( deck, cardID );
                }
                return string();
            }

            /** @brief 맞고의 점수와 포커의 칩 · 팟 줄입니다. 셰딩 카드 게임은 수가 없다. */
            static string makeStatusText( const HubCardSeatView& view )
            {
                StringBuilder text;
                switch ( view._gameKind )
                {
                    case HubCardGameKind::Shedding:
                        break;
                    case HubCardGameKind::Matgo:
                        text.append( view._myValue ).append( " : " ).append( view._opponentValue );
                        break;
                    case HubCardGameKind::Poker:
                        text.append( view._myValue ).append( " : " ).append( view._opponentValue ).append( " / " ).append( view._pot );
                        break;
                }
                return text.toString();
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    void HubCardHUDViewModel::setTable( bool bSeated, const HubCardSeatView& view, bool bMyTurn )
    {
        using Internal = HubCardHUDInternal;
        (void)SW_SET_VIEW_MODEL_FIELD( _tableVisibility, toHUDVisibility( bSeated ) );
        (void)SW_SET_VIEW_MODEL_FIELD( _turnVisibility, toHUDVisibility( bMyTurn ) );
        if ( bSeated == false )
            return;
        CardPile deck;
        Internal::makeDeck( view._gameKind, deck );
        vector<string> listHand;
        listHand.reserve( view._listHandCardID.size() );
        for ( const uint16 cardID : view._listHandCardID )
        {
            listHand.push_back( Internal::makeCardText( view._gameKind, deck, cardID ) );
        }
        // 셰딩 카드 게임은 버린 더미의 맨 위 한 장, 맞고와 포커는 바닥과 보드의 카드 전부다.
        vector<string> listTable;
        if ( view._gameKind == HubCardGameKind::Shedding )
            listTable.push_back( Internal::makeCardText( view._gameKind, deck, view._topCardID ) );
        for ( const uint16 cardID : view._listTableCardID )
        {
            listTable.push_back( Internal::makeCardText( view._gameKind, deck, cardID ) );
        }
        (void)SW_SET_VIEW_MODEL_FIELD( _hand, LocalizedMessage::join( " ", listHand ) );
        (void)SW_SET_VIEW_MODEL_FIELD( _tableCards, LocalizedMessage::join( " ", listTable ) );
        (void)SW_SET_VIEW_MODEL_FIELD( _opponentCount, view._opponentCardCount );
        (void)SW_SET_VIEW_MODEL_FIELD( _status, Internal::makeStatusText( view ) );
    }
} // namespace sw
