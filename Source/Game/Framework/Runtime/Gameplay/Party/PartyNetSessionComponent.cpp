#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Party/PartyNetSessionComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Subsystem/NetObjectTableSubsystem.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"

#include "Game/Framework/Runtime/Gameplay/Party/CoopGroupComponent.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Message/NetMessageRouter.h"
#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    namespace
    {
        struct PartyNetSessionComponentInternal
        {
            /** @brief 표식을 선 위의 꼴로 바꿉니다. */
            static PartyNetMark makeNetMark( const CoopPing& mark, GameObjectManager& manager )
            {
                const GameObject* const pTarget = mark._target.isValid() ? manager.resolveGameObject( mark._target ) : nullptr;
                PartyNetMark            netMark;
                netMark._position = manager.getWorldOrigin().toAbsolute( mark._position );
                netMark._targetID = pTarget != nullptr ? manager.getSubsystem<NetObjectTableSubsystem>().findID( *pTarget ) : NetObjectID{ 0 };
                netMark._type     = mark._type;
                return netMark;
            }

            static vector<PartyNetSeat> gatherSeats( const CoopGroupComponent& group )
            {
                vector<PartyNetSeat> listSeat( group.getSeatCount() );
                for ( uint32 seat = 0; seat < group.getSeatCount(); ++seat )
                {
                    const PartyComponent* const pParty = group.findParty( seat );
                    if ( pParty == nullptr )
                        continue;
                    for ( const PartyMember& member : pParty->getMembers() )
                    {
                        PartyNetMember wire;
                        wire._name    = string( member.getID().view() );
                        wire._order   = member._order;
                        wire._bActive = member._bActive;
                        wire._bPosted = member._bPosted;
                        wire._post    = member._post;
                        listSeat[seat]._listMember.push_back( wire );
                    }
                }
                return listSeat;
            }
        };
    } // namespace

    PartyReplicationServer::PartyReplicationServer()
        : _listEvent{}
        , _listSent{}
        , _listJoining{}
        , _listSentMark{}
        , _listSentRaising{}
        , _writer{}
        , _pPeers{ nullptr }
    {
    }

    void PartyReplicationServer::initialize( INetPeers* pPeers )
    {
        _pPeers = pPeers;
        _listEvent.clear();
        _listSent.clear();
        _listJoining.clear();
        _listSentMark.clear();
        _listSentRaising.clear();
    }

    NetHandleResult PartyReplicationServer::receive( NetMessageKey<PartyNetMarkRequestMessage>, const NetMessageContext& context, const PartyNetMark& body )
    {
        Event event;
        event._mark         = body;
        event._connectionID = context._connectionID;
        event._type         = EventType::Mark;
        if ( _listEvent.size() < kMaxQueuedCommand )
            _listEvent.push_back( std::move( event ) );
        return NetHandleResult::Handled;
    }

    NetHandleResult PartyReplicationServer::receive( NetMessageKey<PartyNetCommandMessage>, const NetMessageContext& context, const PartyNetCommand& body )
    {
        Event event;
        event._command      = body;
        event._connectionID = context._connectionID;
        event._type         = EventType::Command;
        if ( _listEvent.size() < kMaxQueuedCommand )
            _listEvent.push_back( std::move( event ) ); // 넘치면 버린다(입력 속도 상한은 표가 건다)
        return NetHandleResult::Handled;
    }

    NetHandleResult PartyReplicationServer::receive( NetMessageKey<PartyNetRaisingRequestMessage>, const NetMessageContext& context, const RaisingNetRequest& body )
    {
        Event event;
        event._raising      = body;
        event._connectionID = context._connectionID;
        event._type         = EventType::Raising;
        if ( _listEvent.size() < kMaxQueuedCommand )
            _listEvent.push_back( std::move( event ) );
        return NetHandleResult::Handled;
    }

    void PartyReplicationServer::onPeerEnteredWorld( int32 connectionID )
    {
        Event event;
        event._connectionID = connectionID;
        event._type         = EventType::Entered;
        _listEvent.push_back( event );
    }

    void PartyReplicationServer::onPeerLeftWorld( int32 connectionID )
    {
        Event event;
        event._connectionID = connectionID;
        event._type         = EventType::Left;
        _listEvent.push_back( event );
    }

    void PartyReplicationServer::apply( CoopGroupComponent& group, const Event& event )
    {
        if ( event._type == EventType::Entered || event._type == EventType::Left )
            (void)VectorUtil::removeSingleBy<&SentRaising::_connectionID>( _listSentRaising, event._connectionID ); // 다시 들어온 연결은 처음부터 받는다
        if ( event._type == EventType::Entered )
        {
            if ( group.join( event._connectionID, _pPeers->getConnectionPrincipal( event._connectionID ) ).has_value() == false )
                SW_LOG_INFO_ID( "PartyNet.NoSeat", "연결 %#이(가) 앉을 협동 파티 자리가 없어 편성을 바꾸지 못합니다", event._connectionID );
            VectorUtil::addUnique( _listJoining, event._connectionID );
            return;
        }
        if ( event._type == EventType::Left )
        {
            group.leave( event._connectionID );
            (void)VectorUtil::removeSingle( _listJoining, event._connectionID );
            return;
        }
        if ( event._type == EventType::Mark )
        {
            GameObjectManager* const pManager = group.findMutableManager();
            if ( pManager == nullptr )
                return;
            GameObjectHandle target{};
            if ( event._mark._targetID != 0 )
            {
                const GameObject* const pTarget = pManager->getSubsystem<NetObjectTableSubsystem>().findObject( event._mark._targetID );
                if ( pTarget == nullptr )
                    return; // 서버가 모르는 대상 번호
                target = pTarget->getHandle();
            }
            // 거절은 조용히 버린다. 태그할 수 있는 대상인지 · 거리는 `placePing` 가 서버의 자리로 판정한다.
            (void)group.placePing( event._connectionID, event._mark._type, pManager->getWorldOrigin().toLocal( event._mark._position ), target );
            return;
        }
        const optional<uint32> seat = group.findSeatOf( event._connectionID );
        if ( event._type == EventType::Raising )
        {
            RaisingComponent* const pRaising = seat.has_value() ? group.findRaising( *seat ) : nullptr;
            if ( pRaising != nullptr )
                (void)pRaising->executeRequest( event._raising ); // 거절은 바뀌지 않은 상태로 보인다
            return;
        }
        const PartyComponent* const pParty = seat.has_value() ? group.findParty( *seat ) : nullptr;
        if ( pParty == nullptr )
            return;
        PartyCommand command;
        command._type   = event._command._type;
        command._bValue = event._command._bValue;
        command._point  = event._command._point;
        if ( event._command._memberName.empty() == false )
        {
            const CharacterDef* const pDef = pParty->findDefinitionByName( event._command._memberName );
            if ( pDef == nullptr )
                return; // 영입 대상이 아닌 이름
            command._memberID = pDef->_id;
        }
        (void)group.executeFrom( event._connectionID, command ); // 거절은 조용히 버린다(클라이언트는 받은 상태로 돌아온다)
    }

    void PartyReplicationServer::update( CoopGroupComponent& group )
    {
        GameObjectManager* const pManager = group.findMutableManager();
        if ( _pPeers == nullptr || pManager == nullptr )
            return;
        for ( const Event& event : _listEvent )
        {
            apply( group, event );
        }
        _listEvent.clear();
        sendRaising( group );
        // 팀 표식은 자리에 앉은 연결에만 보낸다. 새로 들어온 연결 때문에 `_listJoining` 을 보므로 편성 보내기보다 먼저 돈다.
        vector<CoopPing> listMark     = group.collectMarks();
        const bool       bMarkChanged = ( listMark == _listSentMark ) == false;
        vector<int32>    listMarkTarget;
        if ( bMarkChanged )
            _pPeers->collectInWorld( listMarkTarget );
        else if ( listMark.empty() == false )
            listMarkTarget = _listJoining;
        PartyMarkStateBody markBody;
        if ( listMarkTarget.empty() == false )
        {
            for ( const CoopPing& mark : listMark )
            {
                markBody._listMark.push_back( PartyNetSessionComponentInternal::makeNetMark( mark, *pManager ) );
            }
        }
        for ( const int32 connectionID : listMarkTarget )
        {
            if ( group.findSeatOf( connectionID ).has_value() == false )
                continue;
            if ( _writer.writeMessage<PartyNetMessage::Table, PartyNetMarkStateMessage>( markBody ) )
                (void)_writer.send( *_pPeers, NetSendTarget::connection( connectionID ) );
        }
        _listSentMark = std::move( listMark );
        PartyStateBody stateBody;
        stateBody._listSeat = PartyNetSessionComponentInternal::gatherSeats( group );
        const bool bChanged = ( stateBody._listSeat == _listSent ) == false;
        if ( bChanged == false && _listJoining.empty() )
            return;
        // 받는 연결마다 그 연결의 자리를 함께 싣는다
        vector<int32> listTarget;
        if ( bChanged )
            _pPeers->collectInWorld( listTarget );
        else
            listTarget = _listJoining;
        for ( const int32 connectionID : listTarget )
        {
            stateBody._ownSeat = group.findSeatOf( connectionID ).value_or( 0 );
            if ( _writer.writeMessage<PartyNetMessage::Table, PartyNetStateMessage>( stateBody ) )
                (void)_writer.send( *_pPeers, NetSendTarget::connection( connectionID ) );
        }
        _listSent = std::move( stateBody._listSeat );
        _listJoining.clear();
    }

    void PartyReplicationServer::sendRaising( const CoopGroupComponent& group )
    {
        vector<int32> listTarget;
        _pPeers->collectInWorld( listTarget );
        for ( const int32 connectionID : listTarget )
        {
            const optional<uint32>        seat     = group.findSeatOf( connectionID );
            const RaisingComponent* const pRaising = seat.has_value() ? group.findRaising( *seat ) : nullptr;
            if ( pRaising == nullptr )
                continue;
            RaisingNetState    state = pRaising->makeNetState();
            SentRaising* const pSent = VectorUtil::findBy<&SentRaising::_connectionID>( _listSentRaising, connectionID );
            if ( pSent != nullptr && pSent->_state == state )
                continue;
            if ( _writer.writeMessage<PartyNetMessage::Table, PartyNetRaisingStateMessage>( state ) == false )
                continue;
            (void)_writer.send( *_pPeers, NetSendTarget::connection( connectionID ) ); // 끊겼으면 보낼 곳이 없다
            if ( pSent != nullptr )
                pSent->_state = std::move( state );
            else
                _listSentRaising.push_back( SentRaising{ std::move( state ), connectionID } );
        }
    }

    PartyReplicationClient::PartyReplicationClient()
        : _listSeat{}
        , _listCommand{}
        , _listMark{}
        , _listOutgoingMark{}
        , _listOutgoingRaising{}
        , _raising{}
        , _writer{}
        , _pPeers{ nullptr }
        , _ownSeat{ 0 }
        , _bFresh{ SW_FALSE }
        , _bFreshMark{ SW_FALSE }
    {
    }

    NetHandleResult PartyReplicationClient::receive( NetMessageKey<PartyNetMarkStateMessage>, const NetMessageContext& /*context*/, const PartyMarkStateBody& body )
    {
        _listMark   = body._listMark;
        _bFreshMark = SW_TRUE;
        return NetHandleResult::Handled;
    }

    void PartyReplicationClient::initialize( INetPeers* pPeers )
    {
        _pPeers = pPeers;
        _listSeat.clear();
        _bFresh     = SW_FALSE;
        _bFreshMark = SW_FALSE;
        _listMark.clear();
        _raising.reset();
    }

    NetHandleResult PartyReplicationClient::receive( NetMessageKey<PartyNetRaisingStateMessage>, const NetMessageContext& /*context*/, const RaisingNetState& body )
    {
        _raising = body;
        return NetHandleResult::Handled;
    }

    NetHandleResult PartyReplicationClient::receive( NetMessageKey<PartyNetStateMessage>, const NetMessageContext& /*context*/, const PartyStateBody& body )
    {
        if ( body._ownSeat >= CoopGroupComponent::kMaxSeat )
            return NetHandleResult::Malformed;
        _ownSeat  = body._ownSeat;
        _listSeat = body._listSeat;
        _bFresh   = SW_TRUE;
        return NetHandleResult::Handled;
    }

    void PartyReplicationClient::onWorldOpened( uint32 /*generation*/ )
    {
        _listSeat.clear();
        _bFresh = SW_FALSE;
        _listMark.clear();
        _bFreshMark = SW_FALSE;
        _raising.reset();
    }

    void PartyReplicationClient::updateRaising( const CoopGroupComponent& group )
    {
        RaisingComponent* const pRaising = group.findRaising( 0 );
        if ( pRaising == nullptr )
            return;
        if ( _raising.has_value() )
            pRaising->applyNetState( *_raising );
        _listOutgoingRaising.clear();
        pRaising->takeOutgoing( _listOutgoingRaising );
        for ( const RaisingNetRequest& request : _listOutgoingRaising )
        {
            if ( _writer.writeMessage<PartyNetMessage::Table, PartyNetRaisingRequestMessage>( request ) )
                (void)_writer.send( *_pPeers, NetSendTarget::connection( 0 ) ); // 끊겼으면 보낼 곳이 없다
        }
    }

    void PartyReplicationClient::update( CoopGroupComponent& group )
    {
        GameObjectManager* const pManager = group.findMutableManager();
        if ( _pPeers == nullptr || pManager == nullptr )
            return;
        updateRaising( group );
        _listCommand.clear();
        for ( uint32 seat = 0; seat < group.getSeatCount(); ++seat )
        {
            PartyComponent* const pParty = group.findParty( seat );
            if ( pParty == nullptr )
                continue;
            pParty->takeOutgoingCommands( _listCommand );
            // 자리 0 은 내 자리의 목록, 내 자리 번호의 오브젝트는 자리 0 의 목록이다
            const uint32 source = seat == 0 ? _ownSeat : ( seat == _ownSeat ? 0 : seat );
            if ( _bFresh == SW_FALSE || source >= _listSeat.size() )
                continue;
            vector<PartyMember> listMember;
            for ( const PartyNetMember& wire : _listSeat[source]._listMember )
            {
                const CharacterDef* const pDef = pParty->findDefinitionByName( wire._name );
                if ( pDef == nullptr )
                    continue;
                // shortcut: 굴린 크기 · 장비는 보내지 않는다(편성을 복제하는 씬은 일원의 몸을 세우지 않는다), 몸을 세우게 되면 본문에 `CharacterLookState` 를 더한다
                PartyMember member;
                member._record._identity._characterID = CatalogKey<CharacterDef>{ pDef->_id };
                member._order                         = wire._order;
                member._bActive                       = wire._bActive;
                member._bPosted                       = wire._bPosted;
                member._post                          = wire._post;
                listMember.push_back( member );
            }
            pParty->applyReplicatedMembers( listMember );
        }
        _bFresh = SW_FALSE;
        if ( _bFreshMark == SW_TRUE )
        {
            const NetObjectTableSubsystem& table = pManager->getSubsystem<NetObjectTableSubsystem>();
            vector<CoopPing>               listMark;
            for ( const PartyNetMark& wire : _listMark )
            {
                const GameObject* const pTarget = table.findObject( wire._targetID ); // 번호가 없거나 모르면 자리만 그린다
                const GameObjectHandle  target  = pTarget != nullptr ? pTarget->getHandle() : GameObjectHandle{};
                listMark.push_back( CoopPing{ pManager->getWorldOrigin().toLocal( wire._position ), wire._type, target } );
            }
            group.setReplicatedMarks( listMark );
        }
        _bFreshMark = SW_FALSE;
        group.takeOutgoingMarks( _listOutgoingMark );
        for ( const CoopPing& mark : _listOutgoingMark )
        {
            if ( _writer.writeMessage<PartyNetMessage::Table, PartyNetMarkRequestMessage>( PartyNetSessionComponentInternal::makeNetMark( mark, *pManager ) ) )
                (void)_writer.send( *_pPeers, NetSendTarget::connection( 0 ) );
        }
        for ( const PartyCommand& command : _listCommand )
        {
            if ( command._type.has_value() == false )
                continue; // 종류가 없는 요청은 보내지 않는다(서버가 거절한다)
            PartyNetCommand body;
            body._type       = *command._type;
            body._bValue     = command._bValue;
            body._memberName = string( command._memberID.view() );
            body._point      = command._point;
            if ( _writer.writeMessage<PartyNetMessage::Table, PartyNetCommandMessage>( body ) )
                (void)_writer.send( *_pPeers, NetSendTarget::connection( 0 ) ); // 끊겼으면 보낼 곳이 없다
        }
    }

    PartyNetSessionComponent::PartyNetSessionComponent( GameObject& owner )
        : NetSessionComponent{ owner }
        , _server{}
        , _client{}
    {
    }

    void PartyNetSessionComponent::onNetSessionBegin( const SceneNetContext& link, GameObjectManager& manager, const SceneIterationKey& key )
    {
        // 표식의 대상은 두 쪽이 같은 이름에서 만드는 씬 번호로 잇는다.
        // shortcut: 실행 중에 세운 오브젝트는 번호가 없어 동료 화면에 자리만 간다, 생성 복제가 편성 씬에 붙으면 `registerSpawned` 번호를 받는다
        manager.getSubsystem<NetObjectTableSubsystem>().captureGameObjects( key );
        INetMessageHandler* pHandler = &_client;
        if ( isServer() )
        {
            _server.initialize( link._pPeers );
            pHandler = &_server;
        }
        else
        {
            _client.initialize( link._pPeers );
        }
        startSession( link, *pHandler, "Party" );
    }

    void PartyNetSessionComponent::updateNetSession( GameObjectManager& manager )
    {
        CoopGroupComponent* const pGroup = CoopGroupComponent::find( manager );
        if ( pGroup == nullptr )
            return; // 협동 파티가 없는 씬은 복제할 것이 없다
        if ( isServer() )
        {
            // 이 기계에서 플레이하는 사람이 있으면 연결을 앉히기 앞에 자리 0 을 뗀다(씬에 플레이어 오브젝트가 없으면 뗄 것이 없다)
            const SceneNetContext* const pLink = SceneNetContextSubsystem::findBoundFor( *this );
            if ( pLink != nullptr && pLink->_bLocalPlayer == SW_TRUE )
                (void)pGroup->joinHost();
            _server.update( *pGroup );
        }
        else
        {
            _client.update( *pGroup );
        }
    }
} // namespace sw
