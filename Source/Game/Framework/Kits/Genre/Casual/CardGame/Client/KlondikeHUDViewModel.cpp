#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/CardGame/Client/KlondikeHUDViewModel.h"

#include "Core/String/StringBuilder.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include "Game/Framework/Kits/Genre/Casual/CardGame/Component/KlondikeGameModeComponent.h"

namespace sw
{
    namespace
    {
        struct KlondikeHUDViewModelInternal
        {
            static constexpr utf8 kPickMark = '>';

            /** @brief 더미 맨 위 카드의 글입니다. 비었으면 `-` 입니다. */
            static string makeTopText( const CardPile& pile )
            {
                return pile.isEmpty() ? string( "-" ) : CardPile::makeStandardCardText( pile.getTop() );
            }

            /** @brief 열 @p column 한 줄의 글입니다. 고른 자리면 앞에 `>`, 뒤집힌 장수가 있으면 `N#`, 이어 앞면 카드를 아래에서 위로 적습니다. */
            static string makeColumnText( const KlondikeState& state, int32 column, int32 selectedSource )
            {
                const bool      bPicked       = selectedSource == KlondikeGameModeComponent::kWasteSource + 1 + column;
                const CardPile& pile          = state._arrTableau[column];
                const int32     faceDownCount = state._arrFaceDownCount[column];
                StringBuilder   text;
                text.append( bPicked ? kPickMark : ' ' ).append( ' ' );
                if ( pile.isEmpty() )
                    return text.append( '-' ).toString();
                if ( faceDownCount > 0 )
                    text.append( faceDownCount ).append( "# " );
                for ( int32 index = faceDownCount; index < pile.getCount(); ++index )
                {
                    text.append( CardPile::makeStandardCardText( pile.getAt( index ) ).c_str() ).append( ' ' );
                }
                return text.toString();
            }

            /** @brief 위 줄의 글입니다: 스톡 장수, 웨이스트 맨 위(고르면 `>`), `|`, 파운데이션 넷의 맨 위. */
            static string makeHeaderText( const KlondikeState& state, int32 selectedSource )
            {
                StringBuilder text;
                text.append( state._stock.getCount() ).append( ' ' );
                text.append( selectedSource == KlondikeGameModeComponent::kWasteSource ? kPickMark : ' ' ).append( makeTopText( state._waste ).c_str() ).append( " |" );
                for ( const CardPile& foundation : state._arrFoundation )
                {
                    text.append( ' ' ).append( makeTopText( foundation ).c_str() );
                }
                return text.toString();
            }

            /** @brief 옮긴 수이고, 판이 끝났으면 결과를 붙인 현지화 메시지입니다(글 위젯이 그릴 때 푼다). */
            static string makeStatusText( int32 moveCount, MatchResult result )
            {
                if ( result == MatchResult::Win )
                    return SW_LOCALIZED_MESSAGE( "Klondike", "Won" ).addInteger( "moves", moveCount ).str();
                if ( result != MatchResult::Ongoing )
                    return SW_LOCALIZED_MESSAGE( "Klondike", "Lost" ).addInteger( "moves", moveCount ).str();
                StringBuilder text;
                text.append( moveCount );
                return text.toString();
            }
        };
    } // namespace

    void KlondikeHUDViewModel::setBoard( const KlondikeGame& game, int32 selectedSource, MatchResult result )
    {
        using Internal             = KlondikeHUDViewModelInternal;
        const KlondikeState& state = game.getState();
        (void)SW_SET_VIEW_MODEL_FIELD( _header, Internal::makeHeaderText( state, selectedSource ) );
        (void)SW_SET_VIEW_MODEL_FIELD( _column0, Internal::makeColumnText( state, 0, selectedSource ) );
        (void)SW_SET_VIEW_MODEL_FIELD( _column1, Internal::makeColumnText( state, 1, selectedSource ) );
        (void)SW_SET_VIEW_MODEL_FIELD( _column2, Internal::makeColumnText( state, 2, selectedSource ) );
        (void)SW_SET_VIEW_MODEL_FIELD( _column3, Internal::makeColumnText( state, 3, selectedSource ) );
        (void)SW_SET_VIEW_MODEL_FIELD( _column4, Internal::makeColumnText( state, 4, selectedSource ) );
        (void)SW_SET_VIEW_MODEL_FIELD( _column5, Internal::makeColumnText( state, 5, selectedSource ) );
        (void)SW_SET_VIEW_MODEL_FIELD( _column6, Internal::makeColumnText( state, 6, selectedSource ) );
        (void)SW_SET_VIEW_MODEL_FIELD( _status, Internal::makeStatusText( state._moveCount, result ) );
    }
} // namespace sw
