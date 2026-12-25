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
#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    namespace
    {
        struct PartyNetSessionComponentInternal
        {
            static void writeName( BitWriter& writer, string_view name ) { writer.writeBlob( reinterpret_cast<const uint8*>( name.data() ), static_cast<int32>( name.size() ) ); }

            [[nodiscard]] static bool readName( BitReader& reader, string& outName )
            {
                vector<uint8> bytes;
                if ( reader.readBlob( bytes, PartyNetMessage::kMaxNameLength ) == false )
                    return false;
                outName = string( string_view{ reinterpret_cast<const utf8*>( bytes.data() ), bytes.size() } );
                return true;
            }

            /** @brief 표식을 선 위의 꼴로 씁니다. 자리는 절대 자리, 대상은 복제 id(번호가 없으면 0 — 자리만 간다)입니다. */
            static void writeMark( BitWriter& writer, const CoopPing& mark, GameObjectManager& manager )
            {
                const GameObject* const pTarget  = mark._target.isValid() ? manager.resolveGameObject( mark._target ) : nullptr;
                const NetObjectID       targetID = pTarget != nullptr ? manager.getSubsystem<NetObjectTableSubsystem>().findID( *pTarget ) : NetObjectID{ 0 };
                writer.writeBits( static_cast<uint32>( mark._kind ), PartyNetMessage::kMarkKindBits );
                writer.writeFloat3( manager.getWorldOrigin().toAbsolute( mark._position ) );
                writer.writeVarUint( targetID );
            }

            static PartyNetMark readMark( BitReader& reader )
            {
                PartyNetMark mark;
                mark._kind     = reader.readEnum<PingKind>( PartyNetMessage::kMarkKindBits );
                mark._position = reader.readFiniteFloat3();
                mark._targetID = reader.readVarUint<uint64>();
                return mark;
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
                        if ( listSeat[seat]._listMember.size() >= PartyNetMessage::kMaxMember )
                            break;
                        PartyNetSeat::Member wire;
                        wire._name    = string( member._id.view() );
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

    bool PartyNetSeat::Member::operator==( const Member& other ) const
    {
        const bool bSameFlags = _order == other._order && _bActive == other._bActive && _bPosted == other._bPosted;
        const bool bSamePost  = _post._x == other._post._x && _post._y == other._post._y && _post._z == other._post._z;
        return bSameFlags && bSamePost && _name == other._name;
    }

    void PartyNetCommand::write( BitWriter& writer, const PartyCommand& command )
    {
        writer.writeBits( static_cast<uint32>( command._kind ), PartyNetMessage::kKindBits );
        writer.writeBool( command._bValue );
        PartyNetSessionComponentInternal::writeName( writer, command._memberID.view() );
        writer.writeFloat3( command._point );
    }

    bool PartyNetCommand::read( BitReader& reader, PartyNetCommand& outCommand )
    {
        outCommand._kind   = reader.readEnum<PartyCommandKind>( PartyNetMessage::kKindBits );
        outCommand._bValue = reader.readBool();
        if ( PartyNetSessionComponentInternal::readName( reader, outCommand._memberName ) == false )
            return false;
        outCommand._point = reader.readFiniteFloat3();
        return reader.readEnd();
    }

    void PartyNetSeat::write( BitWriter& writer, uint32 ownSeat, const vector<PartyNetSeat>& listSeat )
    {
        writer.writeVarUint( ownSeat );
        writer.writeVarUint( listSeat.size() );
        for ( const PartyNetSeat& seat : listSeat )
        {
            writer.writeVarUint( seat._listMember.size() );
            for ( const PartyNetSeat::Member& member : seat._listMember )
            {
                PartyNetSessionComponentInternal::writeName( writer, member._name );
                writer.writeBits( static_cast<uint32>( member._order ), PartyNetMessage::kOrderBits );
                writer.writeBool( member._bActive );
                writer.writeBool( member._bPosted );
                writer.writeFloat3( member._post );
            }
        }
    }

    bool PartyNetSeat::read( BitReader& reader, uint32& outOwnSeat, vector<PartyNetSeat>& outListSeat )
    {
        const uint32         ownSeat   = reader.readCount( CoopGroupComponent::kMaxSeat - 1 );
        const uint32         seatCount = reader.readCount( CoopGroupComponent::kMaxSeat );
        vector<PartyNetSeat> listSeat( seatCount );
        for ( PartyNetSeat& seat : listSeat )
        {
            const uint32 memberCount = reader.readCount( PartyNetMessage::kMaxMember );
            for ( uint32 index = 0; index < memberCount; ++index )
            {
                PartyNetSeat::Member member;
                if ( PartyNetSessionComponentInternal::readName( reader, member._name ) == false )
                    return false;
                member._order   = reader.readEnum<PartyOrder>( PartyNetMessage::kOrderBits );
                member._bActive = reader.readBool();
                member._bPosted = reader.readBool();
                member._post    = reader.readFiniteFloat3();
                seat._listMember.push_back( std::move( member ) );
            }
        }
        if ( reader.readEnd() == false )
            return false;
        outOwnSeat  = ownSeat;
        outListSeat = std::move( listSeat );
        return true;
    }

    PartyReplicationServer::PartyReplicationServer()
        : _listEvent{}
        , _listSent{}
        , _listJoining{}
        , _listSentMark{}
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
    }

    NetHandleResult PartyReplicationServer::receive( PartyNetMessage::MarkRequest, const NetMessageContext& context, BitReader& body )
    {
        Event event;
        event._mark = PartyNetSessionComponentInternal::readMark( body );
        if ( body.readEnd() == false )
            return NetHandleResult::Malformed;
        event._connectionID = context._connectionID;
        event._kind         = EventKind::Mark;
        if ( _listEvent.size() < kMaxQueuedCommand )
            _listEvent.push_back( std::move( event ) );
        return NetHandleResult::Handled;
    }

    NetHandleResult PartyReplicationServer::receive( PartyNetMessage::Command, const NetMessageContext& context, BitReader& body )
    {
        Event event;
        if ( PartyNetCommand::read( body, event._command ) == false )
            return NetHandleResult::Malformed;
        event._connectionID = context._connectionID;
        event._kind         = EventKind::Command;
        if ( _listEvent.size() < kMaxQueuedCommand )
            _listEvent.push_back( std::move( event ) ); // 넘치면 버린다(입력 속도 상한은 표가 건다)
        return NetHandleResult::Handled;
    }

    void PartyReplicationServer::onPeerEnteredWorld( int32 connectionID )
    {
        Event event;
        event._connectionID = connectionID;
        event._kind         = EventKind::Entered;
        _listEvent.push_back( event );
    }

    void PartyReplicationServer::onPeerLeftWorld( int32 connectionID )
    {
        Event event;
        event._connectionID = connectionID;
        event._kind         = EventKind::Left;
        _listEvent.push_back( event );
    }

    void PartyReplicationServer::apply( CoopGroupComponent& group, const Event& event )
    {
        if ( event._kind == EventKind::Entered )
        {
            if ( group.join( event._connectionID, _pPeers->getConnectionPrincipal( event._connectionID ) ).has_value() == false )
                SW_LOG_INFO_ID( "PartyNet.NoSeat", "연결 %#이(가) 앉을 협동 파티 자리가 없어 편성을 바꾸지 못합니다", event._connectionID );
            VectorUtil::addUnique( _listJoining, event._connectionID );
            return;
        }
        if ( event._kind == EventKind::Left )
        {
            group.leave( event._connectionID );
            (void)VectorUtil::removeSingle( _listJoining, event._connectionID );
            return;
        }
        if ( event._kind == EventKind::Mark )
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
            (void)group.placePing( event._connectionID, event._mark._kind, pManager->getWorldOrigin().toLocal( event._mark._position ), target );
            return;
        }
        const optional<uint32>      seat   = group.findSeatOf( event._connectionID );
        const PartyComponent* const pParty = seat.has_value() ? group.findParty( *seat ) : nullptr;
        if ( pParty == nullptr )
            return;
        PartyCommand command;
        command._kind   = event._command._kind;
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
        for ( const Event& event : _listEvent )
        {
            apply( group, event );
        }
        _listEvent.clear();
        // 팀 표식은 자리에 앉은 연결에만 보낸다. 새로 들어온 연결 때문에 `_listJoining` 을 보므로 편성 보내기보다 먼저 돈다.
        vector<CoopPing> listMark = group.collectMarks();
        if ( listMark.size() > PartyNetMessage::kMaxMark )
            listMark.resize( PartyNetMessage::kMaxMark );
        const bool    bMarkChanged = ( listMark == _listSentMark ) == false;
        vector<int32> listMarkTarget;
        if ( bMarkChanged )
            _pPeers->collectInWorld( listMarkTarget );
        else if ( listMark.empty() == false )
            listMarkTarget = _listJoining;
        for ( const int32 connectionID : listMarkTarget )
        {
            if ( group.findSeatOf( connectionID ).has_value() == false )
                continue;
            BitWriter& writer = _writer.beginMessage<PartyNetMessage::Table, PartyNetMessage::MarkState>();
            writer.writeVarUint( listMark.size() );
            for ( const CoopPing& mark : listMark )
            {
                PartyNetSessionComponentInternal::writeMark( writer, mark, *pManager );
            }
            (void)_writer.send( *_pPeers, NetSendTarget::connection( connectionID ) );
        }
        _listSentMark                 = std::move( listMark );
        vector<PartyNetSeat> listSeat = PartyNetSessionComponentInternal::gatherSeats( group );
        const bool           bChanged = ( listSeat == _listSent ) == false;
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
            const uint32 ownSeat = group.findSeatOf( connectionID ).value_or( 0 );
            PartyNetSeat::write( _writer.beginMessage<PartyNetMessage::Table, PartyNetMessage::State>(), ownSeat, listSeat );
            (void)_writer.send( *_pPeers, NetSendTarget::connection( connectionID ) );
        }
        _listSent = std::move( listSeat );
        _listJoining.clear();
    }

    PartyReplicationClient::PartyReplicationClient()
        : _listSeat{}
        , _listCommand{}
        , _listMark{}
        , _listOutgoingMark{}
        , _writer{}
        , _pPeers{ nullptr }
        , _ownSeat{ 0 }
        , _bFresh{ SW_FALSE }
        , _bFreshMark{ SW_FALSE }
    {
    }

    NetHandleResult PartyReplicationClient::receive( PartyNetMessage::MarkState, const NetMessageContext& /*context*/, BitReader& body )
    {
        const uint32         count = body.readCount( PartyNetMessage::kMaxMark );
        vector<PartyNetMark> listMark( count );
        for ( PartyNetMark& mark : listMark )
        {
            mark = PartyNetSessionComponentInternal::readMark( body );
        }
        if ( body.readEnd() == false )
            return NetHandleResult::Malformed;
        _listMark   = std::move( listMark );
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
    }

    NetHandleResult PartyReplicationClient::receive( PartyNetMessage::State, const NetMessageContext& /*context*/, BitReader& body )
    {
        if ( PartyNetSeat::read( body, _ownSeat, _listSeat ) == false )
            return NetHandleResult::Malformed;
        _bFresh = SW_TRUE;
        return NetHandleResult::Handled;
    }

    void PartyReplicationClient::onWorldOpened( uint32 /*generation*/ )
    {
        _listSeat.clear();
        _bFresh = SW_FALSE;
        _listMark.clear();
        _bFreshMark = SW_FALSE;
    }

    void PartyReplicationClient::update( CoopGroupComponent& group )
    {
        GameObjectManager* const pManager = group.findMutableManager();
        if ( _pPeers == nullptr || pManager == nullptr )
            return;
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
            for ( const PartyNetSeat::Member& wire : _listSeat[source]._listMember )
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
                listMark.push_back( CoopPing{ pManager->getWorldOrigin().toLocal( wire._position ), wire._kind, target } );
            }
            group.setReplicatedMarks( listMark );
        }
        _bFreshMark = SW_FALSE;
        group.takeOutgoingMarks( _listOutgoingMark );
        for ( const CoopPing& mark : _listOutgoingMark )
        {
            PartyNetSessionComponentInternal::writeMark( _writer.beginMessage<PartyNetMessage::Table, PartyNetMessage::MarkRequest>(), mark, *pManager );
            (void)_writer.send( *_pPeers, NetSendTarget::connection( 0 ) );
        }
        for ( const PartyCommand& command : _listCommand )
        {
            PartyNetCommand::write( _writer.beginMessage<PartyNetMessage::Table, PartyNetMessage::Command>(), command );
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
