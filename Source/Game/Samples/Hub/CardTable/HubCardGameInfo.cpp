#include "pch.h"

#include "Game/Samples/Hub/CardTable/HubCardGameInfo.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include "Game/Framework/Kits/Genre/Casual/CardGame/Matgo/MatgoGame.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct HubCardGameInfoInternal
        {
            /** @brief 카드 번호(색 · 값) 하나와 그 표 키입니다. */
            struct CardKey
            {
                uint8       _number;
                const utf8* _pKey;
            };
            /** @brief 색의 표 키입니다(와일드는 색이 없어 줄이 없다). */
            static constexpr CardKey kArrColorKey[] = {
                {   static_cast<uint8>( SheddingCardColor::Red ), SW_LOCKEYREF( "HubCard",    "Red" )},
                {static_cast<uint8>( SheddingCardColor::Yellow ), SW_LOCKEYREF( "HubCard", "Yellow" )},
                { static_cast<uint8>( SheddingCardColor::Green ), SW_LOCKEYREF( "HubCard",  "Green" )},
                {  static_cast<uint8>( SheddingCardColor::Blue ), SW_LOCKEYREF( "HubCard",   "Blue" )},
            };
            /** @brief 숫자가 아닌 값의 표 키입니다(숫자 카드는 줄이 없다). */
            static constexpr CardKey kArrValueKey[] = {
                {        static_cast<uint8>( SheddingCardValue::Skip ), SW_LOCKEYREF( "HubCard",         "Skip" )},
                {     static_cast<uint8>( SheddingCardValue::Reverse ), SW_LOCKEYREF( "HubCard",      "Reverse" )},
                {     static_cast<uint8>( SheddingCardValue::DrawTwo ), SW_LOCKEYREF( "HubCard",      "DrawTwo" )},
                {        static_cast<uint8>( SheddingCardValue::Wild ), SW_LOCKEYREF( "HubCard",         "Wild" )},
                {static_cast<uint8>( SheddingCardValue::WildDrawFour ), SW_LOCKEYREF( "HubCard", "WildDrawFour" )},
            };
            // shortcut: 맞고 카드는 문자열 표 없이 기호로 적는다(월 + 종류 첫 글자 G Y T P = 광 · 열끗 · 띠 · 피). 포커는 `CardPile::makeStandardCardText`. 카드 이름을 말로 보일 때 표 키로 올린다.
            static constexpr CardKey kArrHwatuTypeMark[] = {
                {static_cast<uint8>( HwatuType::Gwang ), "G"},
                { static_cast<uint8>( HwatuType::Yeol ), "Y"},
                {  static_cast<uint8>( HwatuType::Tti ), "T"},
                {   static_cast<uint8>( HwatuType::Pi ), "P"},
            };
            static constexpr int32 kPokerDeckCardCount = Card::kSuitCount * Card::kKing;

            /** @brief 표 @p arrRow 에서 번호 @p number 의 키를 찾습니다. 줄이 없으면 nullptr 입니다. */
            template <size_t N>
            static const utf8* findCardKey( const CardKey ( &arrRow )[N], uint8 number )
            {
                for ( const CardKey& row : arrRow )
                {
                    if ( row._number == number )
                        return row._pKey;
                }
                return nullptr;
            }
            static uint8 makeChoiceBit( uint8 actionType ) { return static_cast<uint8>( 1u << actionType ); }

            // ---------------------------------------------------------------- 셰딩 카드 게임
            static void   makeSheddingDeck( CardPile& outDeck ) { SheddingCardGame::makeDeck( outDeck ); } // 내보낸 함수의 주소는 상수식이 아니라 감싼다
            static string makeSheddingCardText( const CardPile& deck, uint16 cardID )
            {
                const Card&       card      = deck.getAt( cardID ); // 번호는 받을 때 덱 안인지 봤다(`readSeatView`)
                const utf8* const pColorKey = findCardKey( kArrColorKey, card._suit );
                const utf8* const pValueKey = findCardKey( kArrValueKey, card._rank );
                if ( pColorKey == nullptr && pValueKey != nullptr )
                    return string( pValueKey ); // 와일드
                LocalizedMessage message = SW_LOCALIZED_MESSAGE( "HubCard", "Card" ).addKey( "color", pColorKey );
                if ( pValueKey == nullptr )
                    return message.addInteger( "value", card._rank ).str();
                return message.addKey( "value", pValueKey ).str();
            }
            static string makeNoStatusText( const HubCardSeatView& ) { return string(); }
            /** @brief 셰딩 카드 게임의 마지막 카드 선언뿐이다. */
            static bool            isLastCardCall( const CardAction& action ) { return action._type == static_cast<uint8>( SheddingCardActionType::CallLastCard ); }
            static optional<uint8> parseNoChoice( const utf8* ) { return {}; }
            static CardAction      chooseSheddingAction( const HubCardSeatView& view, bool bAlternate )
            {
                CardAction chosen;
                chosen._type = static_cast<uint8>( SheddingCardActionType::Draw );
                if ( bAlternate == false && view._listPlayableCardID.empty() == false )
                {
                    chosen._type     = static_cast<uint8>( SheddingCardActionType::Play );
                    chosen._cardID   = view._listPlayableCardID.front();
                    chosen._targetID = static_cast<uint16>( SheddingCardColor::Red );
                    chosen._amount   = view._listHandCardID.size() == 2 ? 1 : 0; // 한 장을 남기면 선언한다
                }
                return chosen;
            }
            static int32 computeCurrentSeat( const SheddingCardGame& game ) { return game.getCurrentPlayer(); }
            static int32 computeWinnerSeat( const SheddingCardGame& game ) { return game.getWinner(); }
            static void  fillView( const SheddingCardGame& game, int32 seat, HubCardSeatView& outView )
            {
                outView._gameType = HubCardGameType::Shedding;
                for ( const Card& card : game.getHand( seat ).getCards() )
                {
                    outView._listHandCardID.push_back( card._id );
                    CardAction play;
                    play._type             = static_cast<uint8>( SheddingCardActionType::Play );
                    play._cardID           = card._id;
                    play._targetID         = static_cast<uint16>( SheddingCardColor::Red );
                    SheddingCardGame trial = game;
                    if ( trial.applyAction( seat, play ) )
                        outView._listPlayableCardID.push_back( card._id );
                }
                outView._topCardID         = game.getTopCard()._id;
                outView._opponentCardCount = game.getHand( HubCardTurnPolicy::kSeatCount - 1 - seat ).getCount();
                outView._color             = game.getCurrentColor();
            }

            // ---------------------------------------------------------------- 맞고
            static void   makeMatgoDeck( CardPile& outDeck ) { HwatuDeck::makeDeck( outDeck ); }
            static string makeMatgoCardText( const CardPile& deck, uint16 cardID )
            {
                const Card&   card = deck.getAt( cardID );
                StringBuilder text;
                text.append( static_cast<int32>( card._rank ) ).append( findCardKey( kArrHwatuTypeMark, card._suit ) );
                return text.toString();
            }
            static string makeMatgoStatusText( const HubCardSeatView& view )
            {
                StringBuilder text;
                text.append( view._myValue ).append( " : " ).append( view._opponentValue );
                return text.toString();
            }
            static bool isNeverOutOfTurn( const CardAction& ) { return false; }
            template <typename TChoice>
            static optional<uint8> parseChoice( const utf8* pName )
            {
                const optional<TChoice> type = EnumNameCache::tryParseEnum<TChoice>( pName );
                if ( type.has_value() == false )
                    return {};
                return static_cast<uint8>( *type );
            }
            static CardAction chooseMatgoAction( const HubCardSeatView& view, bool bAlternate )
            {
                CardAction chosen;
                if ( view.hasChoice( static_cast<uint8>( MatgoActionType::Go ) ) )
                {
                    chosen._type = static_cast<uint8>( bAlternate ? MatgoActionType::Stop : MatgoActionType::Go );
                    return chosen;
                }
                chosen._type = static_cast<uint8>( MatgoActionType::Play );
                if ( view._listPlayableCardID.empty() == false )
                    chosen._cardID = view._listPlayableCardID.front();
                else if ( view._listHandCardID.empty() == false )
                    chosen._cardID = view._listHandCardID.front(); // 내 차례가 아니다 — 서버가 거절한다
                return chosen;
            }
            static int32 computeCurrentSeat( const MatgoGame& game ) { return game.getCurrentPlayer(); }
            static int32 computeWinnerSeat( const MatgoGame& game )
            {
                if ( game.getPhase() != MatgoPhase::Finished )
                    return constant::InvalidIndex::kInt32;
                return game.getWinner() >= 0 ? game.getWinner() : HubCardTurnPolicy::kDrawSeat; // 나가리는 승자가 없다
            }
            static void fillView( const MatgoGame& game, int32 seat, HubCardSeatView& outView )
            {
                outView._gameType     = HubCardGameType::Matgo;
                const int32 otherSeat = HubCardTurnPolicy::kSeatCount - 1 - seat;
                const bool  bMyTurn   = game.getCurrentPlayer() == seat;
                const bool  bPlaying  = bMyTurn && game.getPhase() == MatgoPhase::Play;
                for ( const Card& card : game.getPlayer( seat )._hand.getCards() )
                {
                    outView._listHandCardID.push_back( card._id );
                    if ( bPlaying == false )
                        continue;
                    MatgoGame trial = game;
                    if ( trial.playCard( seat, card._id ) )
                        outView._listPlayableCardID.push_back( card._id );
                }
                for ( const Card& card : game.getFloor().getCards() )
                {
                    outView._listTableCardID.push_back( card._id );
                }
                outView._opponentCardCount = game.getPlayer( otherSeat )._hand.getCount();
                outView._myValue           = game.computePlayerScore( seat )._total;
                outView._opponentValue     = game.computePlayerScore( otherSeat )._total;
                if ( bMyTurn && game.getPhase() == MatgoPhase::GoStopChoice )
                    outView._choiceMask = static_cast<uint8>( makeChoiceBit( static_cast<uint8>( MatgoActionType::Go ) ) | makeChoiceBit( static_cast<uint8>( MatgoActionType::Stop ) ) );
            }

            // ---------------------------------------------------------------- 포커
            static void   makePokerDeck( CardPile& outDeck ) { CardPile::makeStandardDeck( outDeck ); }
            static string makePokerCardText( const CardPile& deck, uint16 cardID ) { return CardPile::makeStandardCardText( deck.getAt( cardID ) ); }
            static string makePokerStatusText( const HubCardSeatView& view )
            {
                StringBuilder text;
                text.append( view._myValue ).append( " : " ).append( view._opponentValue ).append( " / " ).append( view._pot );
                return text.toString();
            }
            static CardAction choosePokerAction( const HubCardSeatView& view, bool bAlternate )
            {
                CardAction chosen;
                const bool bCallOnly = view.hasChoice( static_cast<uint8>( PokerActionType::Check ) ) == false && view.hasChoice( static_cast<uint8>( PokerActionType::Call ) );
                chosen._type         = static_cast<uint8>( bAlternate ? PokerActionType::Fold : ( bCallOnly ? PokerActionType::Call : PokerActionType::Check ) );
                return chosen;
            }
            /** @brief 끝난 포커 판은 차례가 없다(-1) — 방의 차례 칸은 0 이상이다. */
            static int32 computeCurrentSeat( const PokerTable& game ) { return MathUtil::max( game.getCurrentSeat(), 0 ); }
            /** @brief 포커는 판이 끝나면 칩을 가장 많이 번 자리가 이긴다(같으면 승자 없음). */
            static int32 computeWinnerSeat( const PokerTable& game )
            {
                if ( game.getStreet() != PokerStreet::HandOver )
                    return constant::InvalidIndex::kInt32;
                const VectorUtil::MaxIndexResult best = VectorUtil::findMaxIndex(
                    game.getSeatCount(),
                    [&game]( int32 seat )
                { return game.getSeat( seat )._won - game.getSeat( seat )._contributed; },
                    []( int32 )
                { return true; } );
                const int32 winner = best.findUniqueIndex();
                return winner < 0 ? HubCardTurnPolicy::kDrawSeat : winner;
            }
            static void fillView( const PokerTable& game, int32 seat, HubCardSeatView& outView )
            {
                outView._gameType      = HubCardGameType::Poker;
                const PokerSeat& mine  = game.getSeat( seat );
                const PokerSeat& other = game.getSeat( HubCardTurnPolicy::kSeatCount - 1 - seat );
                for ( const Card& hole : mine._arrHole )
                {
                    if ( hole.isValid() )
                        outView._listHandCardID.push_back( hole._id );
                }
                for ( const Card& card : game.getBoard().getCards() )
                {
                    outView._listTableCardID.push_back( card._id );
                }
                outView._opponentCardCount = other._arrHole[0].isValid() ? static_cast<int32>( other._arrHole.size() ) : 0; // 상대의 홀 카드는 장수만 간다(쇼다운에도 보이지 않는다)
                outView._myValue           = mine._stack;
                outView._opponentValue     = other._stack;
                outView._pot               = game.computePotTotal();
                outView._raiseAmount       = game.getMinRaiseTo();
                if ( game.getCurrentSeat() != seat )
                    return;
                for ( uint8 type = 0; type < static_cast<uint8>( PokerActionType::Count ); ++type )
                {
                    CardAction action;
                    action._type     = type;
                    action._amount   = outView._raiseAmount;
                    PokerTable trial = game;
                    if ( trial.applyAction( seat, action ) )
                        outView._choiceMask = static_cast<uint8>( outView._choiceMask | makeChoiceBit( type ) );
                }
            }

            // ---------------------------------------------------------------- 판 다시 돌리기
            template <typename TGame>
            static bool isActionAllowed( const HubCardTurnPolicy& policy, const TurnRoom& room, int32 seat, const CardAction& action )
            {
                TGame game;
                return policy.replay( room, game ) && computeWinnerSeat( game ) < 0 && game.applyAction( seat, action );
            }
            template <typename TGame>
            static optional<HubCardGameInfo::TurnState> computeTurnState( const HubCardTurnPolicy& policy, const TurnRoom& room )
            {
                TGame game;
                if ( policy.replay( room, game ) == false )
                    return {};
                return HubCardGameInfo::TurnState{ computeCurrentSeat( game ), computeWinnerSeat( game ) };
            }
            template <typename TGame>
            static bool fillSeatView( const HubCardTurnPolicy& policy, const TurnRoom& room, int32 seat, HubCardSeatView& outView )
            {
                TGame game;
                if ( policy.replay( room, game ) == false )
                    return false;
                outView._currentSeat = computeCurrentSeat( game );
                outView._winner      = computeWinnerSeat( game );
                fillView( game, seat, outView );
                return true;
            }
        };
    } // namespace

    const HubCardGameInfo* HubCardGameInfo::find( HubCardGameType type )
    {
        using Internal                                                        = HubCardGameInfoInternal;
        static constexpr EnumArray<HubCardGameType, HubCardGameInfo> kArrInfo = EnumArray<HubCardGameType, HubCardGameInfo>::makeKeyed( {
            {HubCardGameType::Shedding,
             { SheddingCardGame::kDeckCardCount, true, &Internal::makeSheddingDeck, &Internal::makeSheddingCardText, &Internal::makeNoStatusText, &Internal::isLastCardCall,
             &Internal::parseNoChoice, &Internal::chooseSheddingAction, &Internal::isActionAllowed<SheddingCardGame>, &Internal::computeTurnState<SheddingCardGame>,
             &Internal::fillSeatView<SheddingCardGame> }},
            {   HubCardGameType::Matgo,
             { HwatuDeck::kCardCount, false, &Internal::makeMatgoDeck, &Internal::makeMatgoCardText, &Internal::makeMatgoStatusText, &Internal::isNeverOutOfTurn,
             &Internal::parseChoice<MatgoActionType>, &Internal::chooseMatgoAction, &Internal::isActionAllowed<MatgoGame>, &Internal::computeTurnState<MatgoGame>,
             &Internal::fillSeatView<MatgoGame> }       },
            {   HubCardGameType::Poker,
             { Internal::kPokerDeckCardCount, false, &Internal::makePokerDeck, &Internal::makePokerCardText, &Internal::makePokerStatusText, &Internal::isNeverOutOfTurn,
             &Internal::parseChoice<PokerActionType>, &Internal::choosePokerAction, &Internal::isActionAllowed<PokerTable>, &Internal::computeTurnState<PokerTable>,
             &Internal::fillSeatView<PokerTable> }      },
        } );
        return static_cast<size_t>( type ) < kEnumCount<HubCardGameType> ? &kArrInfo[type] : nullptr;
    }
} // namespace sw
