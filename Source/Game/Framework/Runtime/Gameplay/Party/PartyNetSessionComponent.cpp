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
                vector<PartyNetSeat> seats( group.getSeatCount() );
                for ( uint32 seat = 0; seat < group.getSeatCount(); ++seat )
                {
                    const PartyComponent* const pParty = group.findParty( seat );
                    if ( pParty == nullptr )
                        continue;
                    for ( const PartyMember& member : pParty->getMembers() )
                    {
                        if ( seats[seat]._members.size() >= PartyNetLimit::kMaxMember )
                            break;
                        PartyNetMember wire;
                        wire._name    = string( member._id.view() );
                        wire._order   = member._order;
                        wire._bActive = member._bActive;
                        wire._bPosted = member._bPosted;
                        wire._post    = member._post;
                        seats[seat]._members.push_back( wire );
                    }
                }
                return seats;
            }
        };
    } // namespace

    PartyReplicationServer::PartyReplicationServer()
        : _events{}
        , _sentList{}
        , _joiningList{}
        , _sentMarks{}
        , _writer{}
        , _pPeers{ nullptr }
    {
    }

    void PartyReplicationServer::initialize( INetPeers* pPeers )
    {
        _pPeers = pPeers;
        _events.clear();
        _sentList.clear();
        _joiningList.clear();
        _sentMarks.clear();
    }

    NetHandleResult PartyReplicationServer::receive( NetMessageKey<PartyNetMarkRequestMessage>, const NetMessageContext& context, const PartyNetMark& body )
    {
        Event event;
        event._mark         = body;
        event._connectionID = context._connectionID;
        event._type         = EventType::Mark;
        if ( _events.size() < kMaxQueuedCommand )
            _events.push_back( std::move( event ) );
        return NetHandleResult::Handled;
    }

    NetHandleResult PartyReplicationServer::receive( NetMessageKey<PartyNetCommandMessage>, const NetMessageContext& context, const PartyNetCommand& body )
    {
        Event event;
        event._command      = body;
        event._connectionID = context._connectionID;
        event._type         = EventType::Command;
        if ( _events.size() < kMaxQueuedCommand )
            _events.push_back( std::move( event ) ); // 넘치면 버린다(입력 속도 상한은 표가 건다)
        return NetHandleResult::Handled;
    }

    void PartyReplicationServer::onPeerEnteredWorld( int32 connectionID )
    {
        Event event;
        event._connectionID = connectionID;
        event._type         = EventType::Entered;
        _events.push_back( event );
    }

    void PartyReplicationServer::onPeerLeftWorld( int32 connectionID )
    {
        Event event;
        event._connectionID = connectionID;
        event._type         = EventType::Left;
        _events.push_back( event );
    }

    void PartyReplicationServer::apply( CoopGroupComponent& group, const Event& event )
    {
        if ( event._type == EventType::Entered )
        {
            if ( group.join( event._connectionID, _pPeers->getConnectionPrincipal( event._connectionID ) ).has_value() == false )
                SW_LOG_INFO_ID( "PartyNet.NoSeat", "연결 %#이(가) 앉을 협동 파티 자리가 없어 편성을 바꾸지 못합니다", event._connectionID );
            VectorUtil::addUnique( _joiningList, event._connectionID );
            return;
        }
        if ( event._type == EventType::Left )
        {
            group.leave( event._connectionID );
            (void)VectorUtil::removeSingle( _joiningList, event._connectionID );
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
        const optional<uint32>      seat   = group.findSeatOf( event._connectionID );
        const PartyComponent* const pParty = seat.has_value() ? group.findParty( *seat ) : nullptr;
        if ( pParty == nullptr )
            return;
        PartyCommand command;
        command._type   = event._command._type;
        command._bValue = event._command._bValue;
        command._point  = event._command._point;
        if ( event._command._memberName.empty() == false )
        {
            const PartyMemberDef* const pDef = pParty->findDefinitionByName( event._command._memberName );
            if ( pDef == nullptr )
                return; // 정의에 없는 이름
            command._memberID = pDef->_id;
        }
        (void)group.executeFrom( event._connectionID, command ); // 거절은 조용히 버린다(클라이언트는 받은 상태로 돌아온다)
    }

    void PartyReplicationServer::update( CoopGroupComponent& group )
    {
        GameObjectManager* const pManager = group.findMutableManager();
        if ( _pPeers == nullptr || pManager == nullptr )
            return;
        for ( const Event& event : _events )
        {
            apply( group, event );
        }
        _events.clear();
        // 팀 표식은 자리에 앉은 연결에만 보낸다. 새로 들어온 연결 때문에 `_joiningList` 을 보므로 편성 보내기보다 먼저 돈다.
        vector<CoopPing> marks = group.collectMarks();
        if ( marks.size() > PartyNetLimit::kMaxMark )
            marks.resize( PartyNetLimit::kMaxMark );
        const bool    bMarkChanged = ( marks == _sentMarks ) == false;
        vector<int32> markTargets;
        if ( bMarkChanged )
            _pPeers->collectInWorld( markTargets );
        else if ( marks.empty() == false )
            markTargets = _joiningList;
        PartyMarkStateBody markBody;
        if ( markTargets.empty() == false )
        {
            for ( const CoopPing& mark : marks )
            {
                markBody._marks.push_back( PartyNetSessionComponentInternal::makeNetMark( mark, *pManager ) );
            }
        }
        for ( const int32 connectionID : markTargets )
        {
            if ( group.findSeatOf( connectionID ).has_value() == false )
                continue;
            if ( _writer.writeMessage<PartyNetMessage::Table, PartyNetMarkStateMessage>( markBody ) )
                (void)_writer.send( *_pPeers, NetSendTarget::connection( connectionID ) );
        }
        _sentMarks = std::move( marks );
        PartyStateBody stateBody;
        stateBody._seats    = PartyNetSessionComponentInternal::gatherSeats( group );
        const bool bChanged = ( stateBody._seats == _sentList ) == false;
        if ( bChanged == false && _joiningList.empty() )
            return;
        // 받는 연결마다 그 연결의 자리를 함께 싣는다
        vector<int32> targets;
        if ( bChanged )
            _pPeers->collectInWorld( targets );
        else
            targets = _joiningList;
        for ( const int32 connectionID : targets )
        {
            stateBody._ownSeat = group.findSeatOf( connectionID ).value_or( 0 );
            if ( _writer.writeMessage<PartyNetMessage::Table, PartyNetStateMessage>( stateBody ) )
                (void)_writer.send( *_pPeers, NetSendTarget::connection( connectionID ) );
        }
        _sentList = std::move( stateBody._seats );
        _joiningList.clear();
    }

    PartyReplicationClient::PartyReplicationClient()
        : _seats{}
        , _commands{}
        , _marks{}
        , _outgoingMarks{}
        , _writer{}
        , _pPeers{ nullptr }
        , _ownSeat{ 0 }
        , _bFresh{ SW_FALSE }
        , _bFreshMark{ SW_FALSE }
    {
    }

    NetHandleResult PartyReplicationClient::receive( NetMessageKey<PartyNetMarkStateMessage>, const NetMessageContext& /*context*/, const PartyMarkStateBody& body )
    {
        _marks      = body._marks;
        _bFreshMark = SW_TRUE;
        return NetHandleResult::Handled;
    }

    void PartyReplicationClient::initialize( INetPeers* pPeers )
    {
        _pPeers = pPeers;
        _seats.clear();
        _bFresh     = SW_FALSE;
        _bFreshMark = SW_FALSE;
        _marks.clear();
    }

    NetHandleResult PartyReplicationClient::receive( NetMessageKey<PartyNetStateMessage>, const NetMessageContext& /*context*/, const PartyStateBody& body )
    {
        if ( body._ownSeat >= CoopGroupComponent::kMaxSeat )
            return NetHandleResult::Malformed;
        _ownSeat = body._ownSeat;
        _seats   = body._seats;
        _bFresh  = SW_TRUE;
        return NetHandleResult::Handled;
    }

    void PartyReplicationClient::onWorldOpened( uint32 /*generation*/ )
    {
        _seats.clear();
        _bFresh = SW_FALSE;
        _marks.clear();
        _bFreshMark = SW_FALSE;
    }

    void PartyReplicationClient::update( CoopGroupComponent& group )
    {
        GameObjectManager* const pManager = group.findMutableManager();
        if ( _pPeers == nullptr || pManager == nullptr )
            return;
        _commands.clear();
        for ( uint32 seat = 0; seat < group.getSeatCount(); ++seat )
        {
            PartyComponent* const pParty = group.findParty( seat );
            if ( pParty == nullptr )
                continue;
            pParty->takeOutgoingCommands( _commands );
            // 자리 0 은 내 자리의 목록, 내 자리 번호의 오브젝트는 자리 0 의 목록이다
            const uint32 source = seat == 0 ? _ownSeat : ( seat == _ownSeat ? 0 : seat );
            if ( _bFresh == SW_FALSE || source >= _seats.size() )
                continue;
            vector<PartyMember> members;
            for ( const PartyNetMember& wire : _seats[source]._members )
            {
                const PartyMemberDef* const pDef = pParty->findDefinitionByName( wire._name );
                if ( pDef == nullptr )
                    continue;
                PartyMember member;
                member._id      = pDef->_id;
                member._order   = wire._order;
                member._bActive = wire._bActive;
                member._bPosted = wire._bPosted;
                member._post    = wire._post;
                members.push_back( member );
            }
            pParty->applyReplicatedMembers( members );
        }
        _bFresh = SW_FALSE;
        if ( _bFreshMark == SW_TRUE )
        {
            const NetObjectTableSubsystem& table = pManager->getSubsystem<NetObjectTableSubsystem>();
            vector<CoopPing>               marks;
            for ( const PartyNetMark& wire : _marks )
            {
                const GameObject* const pTarget = table.findObject( wire._targetID ); // 번호가 없거나 모르면 자리만 그린다
                const GameObjectHandle  target  = pTarget != nullptr ? pTarget->getHandle() : GameObjectHandle{};
                marks.push_back( CoopPing{ pManager->getWorldOrigin().toLocal( wire._position ), wire._type, target } );
            }
            group.setReplicatedMarks( marks );
        }
        _bFreshMark = SW_FALSE;
        group.takeOutgoingMarks( _outgoingMarks );
        for ( const CoopPing& mark : _outgoingMarks )
        {
            if ( _writer.writeMessage<PartyNetMessage::Table, PartyNetMarkRequestMessage>( PartyNetSessionComponentInternal::makeNetMark( mark, *pManager ) ) )
                (void)_writer.send( *_pPeers, NetSendTarget::connection( 0 ) );
        }
        for ( const PartyCommand& command : _commands )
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
