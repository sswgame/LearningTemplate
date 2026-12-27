#include "pch.h"

#include "Game/Samples/Hub/CardTable/HubCardTableComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/SecureRandom.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Time/IClock.h"

#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/GameMode/Interface/IHUDViewModelBinder.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Samples/Hub/CardTable/HubCardHUDViewModel.h"

#include "Foundation/Network/Message/NetMessageRouter.h"
#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct HubCardTableComponentInternal
        {
            static constexpr int32 kPokerStartingStack = 100; ///< 포커 방마다 두 자리가 같은 칩으로 시작한다(방 하나가 한 판이다)
            static constexpr int32 kPokerDeckCardCount = StandardSuit::kCount * StandardRank::kKing;

            /** @brief 섞기의 비밀 키입니다(운영체제 난수 16 바이트). */
            static SipHashKey makeShuffleKey()
            {
                return SipHashKey{ SecureRandom::nextUint64(), SecureRandom::nextUint64() };
            }

            /** @brief 받은 모습의 카드 번호가 그 종류의 덱 안이어야 하는 상한(미포함)입니다. */
            static int32 getDeckCardCount( HubCardGameKind kind )
            {
                switch ( kind )
                {
                    case HubCardGameKind::Shedding:
                        return SheddingCardGame::kDeckCardCount;
                    case HubCardGameKind::Matgo:
                        return HwatuDeck::kCardCount;
                    case HubCardGameKind::Poker:
                        return kPokerDeckCardCount;
                }
                return 0;
            }

            static uint8 makeChoiceBit( uint8 actionKind ) { return static_cast<uint8>( 1u << actionKind ); }

            /** @brief 방에 받아들인 행동을 차례로 판에 적용합니다. 풀 수 없는 바이트나 규칙 밖 행동이 있으면 false 입니다. */
            template <typename TGame>
            [[nodiscard]] static bool replayRecords( const TurnRoom& room, TGame& game )
            {
                for ( const TurnAction& turn : room._listAction )
                {
                    CardAction action;
                    if ( CardAction::decodeAction( turn._buffer, action ) == false || game.applyAction( turn._seat, action ) == false )
                        return false;
                }
                return true;
            }

            /** @brief 남의 차례에도 낼 수 있는 행동입니다 — 셰딩 카드 게임의 마지막 카드 선언뿐이다. */
            static bool isOutOfTurnAllowed( const TurnRoom& room, const CardAction& action )
            {
                return HubCardTurnPolicy::getKindOfRoom( room._roomID ) == HubCardGameKind::Shedding && action._kind == static_cast<uint8>( SheddingCardActionKind::CallLastCard );
            }

            static int32 getCurrentSeat( const SheddingCardGame& game ) { return game.getCurrentPlayer(); }
            static int32 getCurrentSeat( const MatgoGame& game ) { return game.getCurrentPlayer(); }
            /** @brief 끝난 포커 판은 차례가 없다(-1) — 방의 차례 칸은 0 이상이다. */
            static int32 getCurrentSeat( const PokerTable& game ) { return MathUtil::max( game.getCurrentSeat(), 0 ); }

            /** @brief 이긴 자리입니다. 두는 중이면 -1, 승자 없이 끝났으면 `kDrawSeat` 입니다. */
            static int32 getWinnerSeat( const SheddingCardGame& game ) { return game.getWinner(); }
            static int32 getWinnerSeat( const MatgoGame& game )
            {
                if ( game.getPhase() != MatgoPhase::Finished )
                    return constant::invalid_index::kInt32;
                return game.getWinner() >= 0 ? game.getWinner() : HubCardTurnPolicy::kDrawSeat; // 나가리는 승자가 없다
            }
            /** @brief 포커는 판이 끝나면 칩을 가장 많이 번 자리가 이긴다(같으면 승자 없음). */
            static int32 getWinnerSeat( const PokerTable& game )
            {
                if ( game.getStreet() != PokerStreet::HandOver )
                    return constant::invalid_index::kInt32;
                const MaxIndexResult best = VectorUtil::findMaxIndex(
                    game.getSeatCount(),
                    [&game]( int32 seat )
                { return game.getSeat( seat )._won - game.getSeat( seat )._contributed; },
                    []( int32 )
                { return true; } );
                const int32 winner = best.findUniqueIndex();
                return winner < 0 ? HubCardTurnPolicy::kDrawSeat : winner;
            }

            /** @brief 자리 @p seat 가 볼 모습의 게임별 칸을 채웁니다. 낼 수 있는지는 판의 사본에 행동을 적용해 규칙 하나(`applyAction`)가 정한다. */
            static void fillView( const SheddingCardGame& game, int32 seat, HubCardSeatView& outView )
            {
                outView._gameKind = HubCardGameKind::Shedding;
                for ( const Card& card : game.getHand( seat ).getCards() )
                {
                    outView._listHandCardID.push_back( card._id );
                    CardAction play;
                    play._kind             = static_cast<uint8>( SheddingCardActionKind::Play );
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

            static void fillView( const MatgoGame& game, int32 seat, HubCardSeatView& outView )
            {
                outView._gameKind     = HubCardGameKind::Matgo;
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
                    outView._choiceMask = static_cast<uint8>( makeChoiceBit( static_cast<uint8>( MatgoActionKind::Go ) ) | makeChoiceBit( static_cast<uint8>( MatgoActionKind::Stop ) ) );
            }

            static void fillView( const PokerTable& game, int32 seat, HubCardSeatView& outView )
            {
                outView._gameKind      = HubCardGameKind::Poker;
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
                for ( uint8 kind = 0; kind <= static_cast<uint8>( PokerActionKind::AllIn ); ++kind )
                {
                    CardAction action;
                    action._kind     = kind;
                    action._amount   = outView._raiseAmount;
                    PokerTable trial = game;
                    if ( trial.applyAction( seat, action ) )
                        outView._choiceMask = static_cast<uint8>( outView._choiceMask | makeChoiceBit( kind ) );
                }
            }
        };
    } // namespace

    HubCardTurnPolicy::HubCardTurnPolicy()
        : _shuffleKey{}
    {
    }

    bool HubCardTurnPolicy::replay( const TurnRoom& room, SheddingCardGame& outGame ) const
    {
        SheddingCardRules settings;
        settings._playerCount = kSeatCount;
        if ( outGame.initializeSecret( settings, _shuffleKey, room._generation ) == false ) // 방 번호로 섞으면 다시 쓴 방의 판이 지난 판과 같다
            return false;
        return HubCardTableComponentInternal::replayRecords( room, outGame );
    }

    bool HubCardTurnPolicy::replay( const TurnRoom& room, MatgoGame& outGame ) const
    {
        MatgoRules settings   = MatgoRules::makeMatgo();
        settings._playerCount = kSeatCount;
        if ( outGame.initializeSecret( settings, _shuffleKey, room._generation ) == false )
            return false;
        return HubCardTableComponentInternal::replayRecords( room, outGame );
    }

    bool HubCardTurnPolicy::replay( const TurnRoom& room, PokerTable& outGame ) const
    {
        const vector<int32> listStack( static_cast<size_t>( kSeatCount ), HubCardTableComponentInternal::kPokerStartingStack );
        if ( outGame.initialize( PokerRules{}, listStack ) == false || outGame.startHandSecret( _shuffleKey, room._generation ) == false )
            return false;
        return HubCardTableComponentInternal::replayRecords( room, outGame );
    }

    template <typename TFunction>
    bool HubCardTurnPolicy::visitReplay( const TurnRoom& room, TFunction&& visit ) const
    {
        switch ( getKindOfRoom( room._roomID ) )
        {
            case HubCardGameKind::Shedding:
            {
                SheddingCardGame game;
                return replay( room, game ) && visit( game );
            }
            case HubCardGameKind::Matgo:
            {
                MatgoGame game;
                return replay( room, game ) && visit( game );
            }
            case HubCardGameKind::Poker:
            {
                PokerTable game;
                return replay( room, game ) && visit( game );
            }
        }
        return false; // 구간 밖 방 번호 — `canCreateRoom` 이 그런 방을 만들지 못하게 한다
    }

    bool HubCardTurnPolicy::canCreateRoom( uint32 roomID, uint64 principalID ) const
    {
        const bool bInRange = kFirstRoomID <= roomID && roomID <= kMaxRoomID;
        return bInRange && ITurnGame::canCreateRoom( roomID, principalID );
    }

    bool HubCardTurnPolicy::isActionAllowed( const TurnRoom& room, int32 seat, const vector<uint8>& actionBuffer ) const
    {
        // 클라이언트가 보낸 바이트다 — 형식 · 차례 · 손패 · 규칙을 모두 판이 본다. 한 판의 행동은 백 안팎이라 다시 돌린다.
        CardAction action;
        if ( CardAction::decodeAction( actionBuffer, action ) == false )
            return false;
        const bool bOutOfTurn = seat != room._currentSeat && HubCardTableComponentInternal::isOutOfTurnAllowed( room, action ) == false;
        if ( bOutOfTurn )
            return false; // 남의 차례에 퍼붓는 행동마다 판을 다시 돌리지 않는다
        return visitReplay( room, [&]( auto& game )
        { return HubCardTableComponentInternal::getWinnerSeat( game ) < 0 && game.applyAction( seat, action ); } );
    }

    void HubCardTurnPolicy::applyAction( TurnRoom& room, int32 /*seat*/, const vector<uint8>& /*actionBuffer*/ ) const
    {
        int32      currentSeat = room._currentSeat;
        const bool bReplayed   = visitReplay( room, [&currentSeat]( auto& game ) // 받은 행동은 이미 목록에 있다
        {
            currentSeat = HubCardTableComponentInternal::getCurrentSeat( game );
            return true;
        } );
        if ( bReplayed )
            room._currentSeat = currentSeat;
    }

    bool HubCardTurnPolicy::isRoomFinished( const TurnRoom& room ) const
    {
        return visitReplay( room, []( auto& game )
        { return HubCardTableComponentInternal::getWinnerSeat( game ) >= 0; } );
    }

    bool HubCardTurnPolicy::writeSeatView( const TurnRoom& room, int32 seat, vector<uint8>& outView ) const
    {
        return visitReplay( room, [&]( auto& game )
        {
            HubCardSeatView view;
            view._currentSeat = HubCardTableComponentInternal::getCurrentSeat( game );
            view._winner      = HubCardTableComponentInternal::getWinnerSeat( game );
            HubCardTableComponentInternal::fillView( game, seat, view );
            BitWriter writer;
            if ( LayoutSerializer::write( view, writer ) == false )
                return false; // 칸 범위 밖 — 오류 로그가 남았다
            outView = writer.getBytes();
            return true;
        } );
    }

    bool HubCardTurnPolicy::readSeatView( const vector<uint8>& bytes, HubCardSeatView& outView )
    {
        HubCardSeatView view;
        if ( LayoutSerializer::read( bytes.data(), static_cast<int32>( bytes.size() ), view ) != LayoutReadResult::Ok )
            return false;
        const int32 deckCardCount = HubCardTableComponentInternal::getDeckCardCount( view._gameKind );
        bool        bInDeck       = view._topCardID < deckCardCount;
        for ( const vector<uint16>* pList : { &view._listHandCardID, &view._listPlayableCardID, &view._listTableCardID } )
        {
            for ( const uint16 cardID : *pList )
            {
                bInDeck = bInDeck && cardID < deckCardCount;
            }
        }
        if ( bInDeck )
            outView = std::move( view );
        return bInDeck;
    }

    CardAction HubCardTurnPolicy::chooseAction( const HubCardSeatView& view, bool bAlternate )
    {
        CardAction chosen;
        switch ( view._gameKind )
        {
            case HubCardGameKind::Shedding:
            {
                chosen._kind = static_cast<uint8>( SheddingCardActionKind::Draw );
                if ( bAlternate == false && view._listPlayableCardID.empty() == false )
                {
                    chosen._kind     = static_cast<uint8>( SheddingCardActionKind::Play );
                    chosen._cardID   = view._listPlayableCardID.front();
                    chosen._targetID = static_cast<uint16>( SheddingCardColor::Red );
                    chosen._amount   = view._listHandCardID.size() == 2 ? 1 : 0; // 한 장을 남기면 선언한다
                }
                break;
            }
            case HubCardGameKind::Matgo:
            {
                if ( view.hasChoice( static_cast<uint8>( MatgoActionKind::Go ) ) )
                {
                    chosen._kind = static_cast<uint8>( bAlternate ? MatgoActionKind::Stop : MatgoActionKind::Go );
                    break;
                }
                chosen._kind = static_cast<uint8>( MatgoActionKind::Play );
                if ( view._listPlayableCardID.empty() == false )
                    chosen._cardID = view._listPlayableCardID.front();
                else if ( view._listHandCardID.empty() == false )
                    chosen._cardID = view._listHandCardID.front(); // 내 차례가 아니다 — 서버가 거절한다
                break;
            }
            case HubCardGameKind::Poker:
            {
                const bool bCallOnly = view.hasChoice( static_cast<uint8>( PokerActionKind::Check ) ) == false && view.hasChoice( static_cast<uint8>( PokerActionKind::Call ) );
                chosen._kind         = static_cast<uint8>( bAlternate ? PokerActionKind::Fold : ( bCallOnly ? PokerActionKind::Call : PokerActionKind::Check ) );
                break;
            }
        }
        return chosen;
    }

    HubCardTableComponent::HubCardTableComponent( GameObject& owner )
        : Component{ owner }
        , _server{}
        , _client{}
        , _policy{}
        , _routerSubscription{}
        , _listEventScratch{}
        , _view{}
        , _hudViewModel{}
        , _roomID{ HubCardTurnPolicy::getFirstRoomID( HubCardGameKind::Shedding ) }
        , _gameKind{ HubCardGameKind::Shedding }
        , _role{ NetSessionRole::None }
        , _bStartTried{ SW_FALSE }
        , _bHUDShown{ SW_FALSE }
        , _bActionPending{ SW_FALSE }
        , _bAutoPlay{ SW_FALSE }
    {
    }

    HubCardTableComponent::~HubCardTableComponent() = default;

    HubCardTableComponent* HubCardTableComponent::findClientTable( GameObjectManager& manager )
    {
        return manager.getComponentRegistry().findUnique<HubCardTableComponent>( []( const HubCardTableComponent& table )
        { return table.isClient(); } );
    }

    void HubCardTableComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        updateHUD(); // HUD 문서는 첫 프레임부터 접힌 채여야 한다 — 앉기 전에도 건다
    }

    void HubCardTableComponent::onEndPlay()
    {
        stopRole();
        IHUDViewModelBinder::release( getOwner(), _hudViewModel );
        Component::onEndPlay();
    }

    void HubCardTableComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        // 소켓으로 보내는 일이라 틱 워커에서 돌지 않는다.
        context.deferPostTickOnComponent( *this, []( HubCardTableComponent& table )
        {
            const SceneNetContext* const pLink = SceneNetContextSubsystem::findBoundFor( table );
            if ( pLink == nullptr )
            {
                table.stopRole();
                table.updateHUD();
                return;
            }
            if ( table._role != NetSessionRole::None && table._routerSubscription.isActive() == false )
                table.stopRole(); // 틱 사이에 세션이 닫히고 새로 열렸다 — 새 세션에 다시 건다
            table.startRole( *pLink );
            if ( table._role == NetSessionRole::Server )
            {
                table._server.update( game::getSubsystem<DeterministicRunSubsystem>().getClock().now() );
                table.pollServerEvents();
            }
            else if ( table._role == NetSessionRole::Client )
            {
                table._client.update();
                table.pollClientEvents();
            }
            table.updateHUD();
        } );
    }

    void HubCardTableComponent::startRole( const SceneNetContext& link )
    {
        const bool bServer    = link._role == NetPeerRole::Server;
        const bool bNoAccount = bServer && link._bTicketRequired == SW_FALSE; // 계정 없는 세션(개발 · 리슨 호스트)에는 탁자를 세우지 않는다
        if ( _bStartTried == SW_TRUE || bNoAccount )
            return;
        _bStartTried = SW_TRUE;
        if ( bServer )
        {
            TurnRelayDesc config;
            config._seatCount         = HubCardTurnPolicy::kSeatCount;
            config._maxRoomCount      = static_cast<int32>( HubCardTurnPolicy::kMaxRoomID );
            config._maxActionsPerRoom = kMaxActionsPerRoom;
            _policy.setShuffleKey( HubCardTableComponentInternal::makeShuffleKey() );
            if ( _server.initialize( link._pPeers, config, &_policy ) )
                _routerSubscription = link._pRouter->registerHandler( &_server );
        }
        else
        {
            _client.initialize( link._pPeers );
            _routerSubscription = link._pRouter->registerHandler( &_client );
        }
        if ( _routerSubscription.isActive() == false )
        {
            SW_LOG_ERROR_ID( "Hub.CardTableNotStarted", "[Hub] the card table did not start - the turn relay was refused or its message range is already handled" );
            return;
        }
        _role = bServer ? NetSessionRole::Server : NetSessionRole::Client;
        if ( _role == NetSessionRole::Client && _client.getSeat() >= 0 )
            _client.join( _roomID ); // 끊겼다 돌아왔다 — 받은 토큰으로 제자리에 앉고 놓친 행동을 받는다
    }

    void HubCardTableComponent::stopRole()
    {
        _routerSubscription.reset();
        _role        = NetSessionRole::None;
        _bStartTried = SW_FALSE;
    }

    void HubCardTableComponent::pollServerEvents()
    {
        _listEventScratch.clear();
        _server.pollEvents( _listEventScratch );
        for ( const TurnRelayEvent& event : _listEventScratch )
        {
            if ( event._kind == TurnRelayEvent::Kind::Joined )
                SW_LOG_INFO_ID( "Hub.CardSeatTaken", "[Hub] seat %# of card table %# is taken", event._seat, event._roomID );
            else if ( event._kind == TurnRelayEvent::Kind::SeatReturned )
                SW_LOG_INFO_ID( "Hub.CardSeatReturned", "[Hub] seat %# of card table %# is back after losing its connection", event._seat, event._roomID );
            else if ( event._kind == TurnRelayEvent::Kind::RoomClosed )
                SW_LOG_INFO_ID( "Hub.CardRoomClosed", "[Hub] card table %# is closed (%# tables left)", event._roomID, _server.getRoomCount() );
        }
    }

    void HubCardTableComponent::pollClientEvents()
    {
        bool bViewChanged = false;
        _listEventScratch.clear();
        _client.pollEvents( _listEventScratch );
        for ( const TurnRelayEvent& event : _listEventScratch )
        {
            const bool bDenied     = event._kind == TurnRelayEvent::Kind::Denied;
            const bool bRoomFull   = bDenied && event._reason == TurnRejectReason::RoomFull;
            const bool bRoomClosed = event._kind == TurnRelayEvent::Kind::RoomClosed || ( bDenied && event._reason == TurnRejectReason::RoomClosed );
            if ( event._kind == TurnRelayEvent::Kind::ActionRejected )
            {
                ++_rejectedCount;
                _bActionPending = SW_FALSE;
                SW_LOG_INFO_ID( "Hub.CardsRejected", "[Hub] the card table refused the action (reason %#)", static_cast<int32>( event._reason ) );
            }
            else if ( bRoomFull && _roomID < HubCardTurnPolicy::getLastRoomID( _gameKind ) )
            {
                ++_roomID; // 찬 탁자다 — 같은 종류의 다음 탁자에 앉는다
                _client.join( _roomID );
            }
            else if ( bRoomClosed )
            {
                clearTable();
                SW_LOG_INFO_ID( "Hub.CardsTableClosed", "[Hub] the card table was cleared - sit down again for a new game" );
            }
            else if ( event._kind == TurnRelayEvent::Kind::Denied )
            {
                SW_LOG_WARNING_ID( "Hub.CardsNoSeat", "[Hub] no seat at the card tables (reason %#)", static_cast<int32>( event._reason ) );
            }
            else if ( event._kind == TurnRelayEvent::Kind::ViewChanged )
            {
                _bActionPending = SW_FALSE;
                bViewChanged    = HubCardTurnPolicy::readSeatView( event._buffer, _view );
                if ( bViewChanged == false )
                    SW_LOG_ERROR_ID( "Hub.CardsViewUnreadable", "[Hub] the card table view from the server is unreadable (%# bytes) - the hand keeps its last state", static_cast<uint32>( event._buffer.size() ) );
            }
        }
        // 새 모습마다 한 번만 보낸다 — 답이 오기 전에 또 보내면 서버가 둘째를 거절한다
        const bool bAutoTurn = bViewChanged && _bAutoPlay == SW_TRUE && getMyTurnValue() != 0;
        if ( bAutoTurn )
            (void)requestPlay( false );
    }

    void HubCardTableComponent::updateHUD()
    {
        IHUDViewModelBinder* const pBinder = game::findSubsystem<IHUDViewModelBinder>();
        if ( pBinder == nullptr )
            return;
        const bool bSeated = _role == NetSessionRole::Client && _client.getSeat() >= 0 && _client.isStarted() && _client.getView().empty() == false;
        if ( _hudViewModel == nullptr )
            _hudViewModel = make_unique<HubCardHUDViewModel>();
        _bHUDShown = pBinder->bindHUDViewModel( getOwner(), _hudViewModel.get() ) && bSeated ? SW_TRUE : SW_FALSE; // 같은 뷰모델이면 아무 일도 하지 않는다
        _hudViewModel->setTable( bSeated, _view, bSeated && getMyTurnValue() != 0 );
    }

    bool HubCardTableComponent::requestSeat( HubCardGameKind kind )
    {
        if ( _role != NetSessionRole::Client )
            return false;
        const bool bSeated       = _client.getSeat() >= 0;
        const bool bStillPlaying = bSeated && ( _view._winner < 0 || requestLeave() == false );
        if ( bStillPlaying )
            return false;
        _gameKind = kind;
        _roomID   = HubCardTurnPolicy::getFirstRoomID( kind );
        _client.join( _roomID );
        return true;
    }

    bool HubCardTableComponent::requestLeave()
    {
        if ( _role != NetSessionRole::Client || _client.getSeat() < 0 )
            return false;
        _client.leave();
        clearTable();
        return true;
    }

    void HubCardTableComponent::clearTable()
    {
        _view           = HubCardSeatView{};
        _roomID         = HubCardTurnPolicy::getFirstRoomID( _gameKind );
        _bAutoPlay      = SW_FALSE;
        _bActionPending = SW_FALSE;
    }

    bool HubCardTableComponent::requestPlay( bool bAlternate )
    {
        return submitAction( HubCardTurnPolicy::chooseAction( _view, bAlternate ) );
    }

    bool HubCardTableComponent::requestChoice( const hashed_string& choice )
    {
        optional<uint8> actionKind;
        if ( _view._gameKind == HubCardGameKind::Matgo )
        {
            const optional<MatgoActionKind> kind = tryParseEnum<MatgoActionKind>( choice.c_str() );
            if ( kind.has_value() )
                actionKind = static_cast<uint8>( *kind );
        }
        else if ( _view._gameKind == HubCardGameKind::Poker )
        {
            const optional<PokerActionKind> kind = tryParseEnum<PokerActionKind>( choice.c_str() );
            if ( kind.has_value() )
                actionKind = static_cast<uint8>( *kind );
        }
        if ( actionKind.has_value() == false || _view.hasChoice( *actionKind ) == false )
            return false;
        CardAction action;
        action._kind   = *actionKind;
        action._amount = _view._raiseAmount;
        return submitAction( action );
    }

    bool HubCardTableComponent::requestAutoPlay()
    {
        if ( _role != NetSessionRole::Client || _client.getSeat() < 0 )
            return false;
        _bAutoPlay       = SW_TRUE;
        const bool bWait = getMyTurnValue() == 0 || _bActionPending == SW_TRUE; // 다음 모습이 오면 둔다(`pollClientEvents`)
        return bWait || requestPlay( false );
    }

    bool HubCardTableComponent::submitAction( const CardAction& action )
    {
        const bool bClientStarted = _role == NetSessionRole::Client && _client.isStarted();
        const bool bHasHand       = _client.getSeat() >= 0 && _client.getView().empty() == false;
        if ( bClientStarted == false || bHasHand == false )
            return false;
        vector<uint8> buffer;
        CardAction::encodeAction( action, buffer );
        const bool bSent = _client.submitAction( buffer ) != IDAllocator<uint32>::kInvalid;
        _bActionPending  = bSent ? SW_TRUE : _bActionPending;
        return bSent;
    }

    int32 HubCardTableComponent::getMyTurnValue() const
    {
        const bool bPlaying = _role == NetSessionRole::Client && _client.isStarted() && _client.getView().empty() == false;
        return bPlaying && _view._winner < 0 && _view._currentSeat == _client.getSeat() ? 1 : 0;
    }
} // namespace sw
