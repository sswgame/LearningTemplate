#include "pch.h"

#include "Game/Samples/Hub/CardTable/HubCardHUDViewModel.h"

#include "Core/Container/vector.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include "Game/Samples/Hub/CardTable/HubCardGameInfo.h"

namespace sw
{
    void HubCardHUDViewModel::setTable( bool bSeated, const HubCardSeatView& view, bool bMyTurn )
    {
        (void)setShown( _tableVisibility, bSeated );
        (void)setShown( _turnVisibility, bMyTurn );
        const HubCardGameInfo* const pInfo = HubCardGameInfo::find( view._gameType );
        if ( bSeated == false || pInfo == nullptr )
            return;
        CardPile deck;
        pInfo->_makeDeck( deck );
        vector<string> hands;
        hands.reserve( view._handCardIDs.size() );
        for ( const uint16 cardID : view._handCardIDs )
        {
            hands.push_back( pInfo->_makeCardText( deck, cardID ) );
        }
        // 셰딩 카드 게임은 버린 더미의 맨 위 한 장, 맞고와 포커는 바닥과 보드의 카드 전부다.
        vector<string> tables;
        if ( pInfo->_bShowsTopCard )
            tables.push_back( pInfo->_makeCardText( deck, view._topCardID ) );
        for ( const uint16 cardID : view._tableCardIDs )
        {
            tables.push_back( pInfo->_makeCardText( deck, cardID ) );
        }
        (void)set( _hand, LocalizedMessage::join( " ", hands ) );
        (void)set( _tableCards, LocalizedMessage::join( " ", tables ) );
        (void)set( _opponentCount, view._opponentCardCount );
        (void)set( _status, pInfo->_makeStatusText( view ) );
    }
} // namespace sw
