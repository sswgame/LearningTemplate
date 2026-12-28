#include "pch.h"

#include "Game/Samples/Hub/CardTable/HubCardTableComponent.h"

#include "Core/Base/Constants.h"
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
#include "Game/Samples/Hub/CardTable/HubCardGameInfo.h"
#include "Game/Samples/Hub/CardTable/HubCardHUDViewModel.h"

#include "Foundation/Network/Message/NetMessageRouter.h"

namespace sw
{
    namespace
    {
        struct HubCardTableComponentInternal
        {
            static constexpr int32 kPokerStartingStack = 100; ///< 포커 방마다 두 자리가 같은 칩으로 시작한다(방 하나가 한 판이다)

            /** @brief 섞기의 비밀 키입니다(운영체제 난수 16 바이트). */
            static SipHashKey makeShuffleKey()
            {
                return SipHashKey{ SecureRandom::nextUint64(), SecureRandom::nextUint64() };
            }

            /** @brief 방에 받아들인 행동을 차례로 판에 적용합니다. 풀 수 없는 바이트나 규칙 밖 행동이 있으면 false 입니다. */
            template <typename TGame>
            [[nodiscard]] static bool replayRecords( const TurnRoom& room, TGame& game )
            {
                for ( const TurnAction& turn : room._actions )
                {
                    CardAction action;
                    if ( CardAction::decodeAction( turn._buffer, action ) == false || game.applyAction( turn._seat, action ) == false )
                        return false;
                }
                return true;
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
        const vector<int32> stacks( static_cast<size_t>( kSeatCount ), HubCardTableComponentInternal::kPokerStartingStack );
        if ( outGame.initialize( PokerRules{}, stacks ) == false || outGame.startHandSecret( _shuffleKey, room._generation ) == false )
            return false;
        return HubCardTableComponentInternal::replayRecords( room, outGame );
    }

    bool HubCardTurnPolicy::canCreateRoom( uint32 roomID, uint64 principalID ) const
    {
        const bool bInRange = kFirstRoomID <= roomID && roomID <= kMaxRoomID;
        return bInRange && ITurnGame::canCreateRoom( roomID, principalID );
    }

    bool HubCardTurnPolicy::isActionAllowed( const TurnRoom& room, int32 seat, const vector<uint8>& actionBuffer ) const
    {
        // 클라이언트가 보낸 바이트다 — 형식 · 차례 · 손패 · 규칙을 모두 판이 본다. 한 판의 행동은 백 안팎이라 다시 돌린다.
        CardAction                   action;
        const HubCardGameInfo* const pInfo = HubCardGameInfo::find( getTypeOfRoom( room._roomID ) );
        if ( pInfo == nullptr || CardAction::decodeAction( actionBuffer, action ) == false )
            return false;
        const bool bOutOfTurn = seat != room._currentSeat && pInfo->_isOutOfTurnAllowed( action ) == false;
        if ( bOutOfTurn )
            return false; // 남의 차례에 퍼붓는 행동마다 판을 다시 돌리지 않는다
        return pInfo->_isActionAllowed( *this, room, seat, action );
    }

    void HubCardTurnPolicy::applyAction( TurnRoom& room, int32 /*seat*/, const vector<uint8>& /*actionBuffer*/ ) const
    {
        const HubCardGameInfo* const pInfo = HubCardGameInfo::find( getTypeOfRoom( room._roomID ) );
        if ( pInfo == nullptr )
            return;
        const optional<HubCardTurnState> state = pInfo->_computeTurnState( *this, room ); // 받은 행동은 이미 목록에 있다
        if ( state.has_value() )
            room._currentSeat = state->_currentSeat;
    }

    bool HubCardTurnPolicy::isRoomFinished( const TurnRoom& room ) const
    {
        const HubCardGameInfo* const pInfo = HubCardGameInfo::find( getTypeOfRoom( room._roomID ) );
        if ( pInfo == nullptr )
            return false;
        const optional<HubCardTurnState> state = pInfo->_computeTurnState( *this, room );
        return state.has_value() && state->_winner >= 0;
    }

    bool HubCardTurnPolicy::writeSeatView( const TurnRoom& room, int32 seat, vector<uint8>& outView ) const
    {
        const HubCardGameInfo* const pInfo = HubCardGameInfo::find( getTypeOfRoom( room._roomID ) );
        HubCardSeatView              view;
        if ( pInfo == nullptr || pInfo->_fillSeatView( *this, room, seat, view ) == false )
            return false;
        BitWriter writer;
        if ( LayoutSerializer::write( view, writer ) == false )
            return false; // 칸 범위 밖 — 오류 로그가 남았다
        outView = writer.getBytes();
        return true;
    }

    bool HubCardTurnPolicy::readSeatView( const vector<uint8>& bytes, HubCardSeatView& outView )
    {
        HubCardSeatView view;
        if ( LayoutSerializer::read( bytes.data(), static_cast<int32>( bytes.size() ), view ) != LayoutReadResult::Ok )
            return false;
        const HubCardGameInfo* const pInfo = HubCardGameInfo::find( view._gameType );
        if ( pInfo == nullptr )
            return false;
        const int32 deckCardCount = pInfo->_deckCardCount;
        bool        bInDeck       = view._topCardID < deckCardCount;
        for ( const vector<uint16>* pList : { &view._handCardIDs, &view._playableCardIDs, &view._tableCardIDs } )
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
        const HubCardGameInfo* const pInfo = HubCardGameInfo::find( view._gameType );
        return pInfo != nullptr ? pInfo->_chooseAction( view, bAlternate ) : CardAction{};
    }

    HubCardTableComponent::HubCardTableComponent( GameObject& owner )
        : Component{ owner }
        , _server{}
        , _client{}
        , _policy{}
        , _routerSubscription{}
        , _eventScratchList{}
        , _view{}
        , _hudViewModel{}
        , _roomID{ HubCardTurnPolicy::getFirstRoomID( HubCardGameType::Shedding ) }
        , _gameType{ HubCardGameType::Shedding }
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
        _eventScratchList.clear();
        _server.pollEvents( _eventScratchList );
        for ( const TurnRelayEvent& event : _eventScratchList )
        {
            if ( event._type == TurnRelayEvent::Type::Joined )
                SW_LOG_INFO_ID( "Hub.CardSeatTaken", "[Hub] seat %# of card table %# is taken", event._seat, event._roomID );
            else if ( event._type == TurnRelayEvent::Type::SeatReturned )
                SW_LOG_INFO_ID( "Hub.CardSeatReturned", "[Hub] seat %# of card table %# is back after losing its connection", event._seat, event._roomID );
            else if ( event._type == TurnRelayEvent::Type::RoomClosed )
                SW_LOG_INFO_ID( "Hub.CardRoomClosed", "[Hub] card table %# is closed (%# tables left)", event._roomID, _server.getRoomCount() );
        }
    }

    void HubCardTableComponent::pollClientEvents()
    {
        bool bViewChanged = false;
        _eventScratchList.clear();
        _client.pollEvents( _eventScratchList );
        for ( const TurnRelayEvent& event : _eventScratchList )
        {
            const bool bDenied     = event._type == TurnRelayEvent::Type::Denied;
            const bool bRoomFull   = bDenied && event._reason == TurnRejectReason::RoomFull;
            const bool bRoomClosed = event._type == TurnRelayEvent::Type::RoomClosed || ( bDenied && event._reason == TurnRejectReason::RoomClosed );
            if ( event._type == TurnRelayEvent::Type::ActionRejected )
            {
                ++_rejectedCount;
                _bActionPending = SW_FALSE;
                SW_LOG_INFO_ID( "Hub.CardsRejected", "[Hub] the card table refused the action (reason %#)", static_cast<int32>( event._reason ) );
            }
            else if ( bRoomFull && _roomID < HubCardTurnPolicy::getLastRoomID( _gameType ) )
            {
                ++_roomID; // 찬 탁자다 — 같은 종류의 다음 탁자에 앉는다
                _client.join( _roomID );
            }
            else if ( bRoomClosed )
            {
                clearTable();
                SW_LOG_INFO_ID( "Hub.CardsTableClosed", "[Hub] the card table was cleared - sit down again for a new game" );
            }
            else if ( event._type == TurnRelayEvent::Type::Denied )
            {
                SW_LOG_WARNING_ID( "Hub.CardsNoSeat", "[Hub] no seat at the card tables (reason %#)", static_cast<int32>( event._reason ) );
            }
            else if ( event._type == TurnRelayEvent::Type::ViewChanged )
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

    bool HubCardTableComponent::requestSeat( HubCardGameType type )
    {
        if ( _role != NetSessionRole::Client )
            return false;
        const bool bSeated       = _client.getSeat() >= 0;
        const bool bStillPlaying = bSeated && ( _view._winner < 0 || requestLeave() == false );
        if ( bStillPlaying )
            return false;
        _gameType = type;
        _roomID   = HubCardTurnPolicy::getFirstRoomID( type );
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
        _roomID         = HubCardTurnPolicy::getFirstRoomID( _gameType );
        _bAutoPlay      = SW_FALSE;
        _bActionPending = SW_FALSE;
    }

    bool HubCardTableComponent::requestPlay( bool bAlternate )
    {
        return submitAction( HubCardTurnPolicy::chooseAction( _view, bAlternate ) );
    }

    bool HubCardTableComponent::requestChoice( const hashed_string& choice )
    {
        const HubCardGameInfo* const pInfo      = HubCardGameInfo::find( _view._gameType );
        const optional<uint8>        actionType = pInfo != nullptr ? pInfo->_parseChoice( choice.c_str() ) : optional<uint8>{};
        if ( actionType.has_value() == false || _view.hasChoice( *actionType ) == false )
            return false;
        CardAction action;
        action._type   = *actionType;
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
