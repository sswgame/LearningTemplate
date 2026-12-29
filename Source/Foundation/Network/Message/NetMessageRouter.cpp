#include "pch.h"

#include "Foundation/Network/Message/NetMessageRouter.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/SlotHandle.h"
#include "Core/Log/LogOnce.h"
#include "Core/Time/MonotonicClock.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageTable.h"
#include "Foundation/Network/Message/NetMessageWriter.h"

#include <limits>
#include <utility>

namespace sw
{
    namespace
    {
        struct NetMessageRouterInternal
        {
            /** @brief 라우터 알림의 대상입니다. 무효 id 면 상대 모두(연결이 열릴 때 다시 보낸다), 아니면 그 연결 하나다. */
            static NetSendTarget makeAnnounceTarget( int32 connectionID )
            {
                return connectionID == constant::invalid_index::kInt32 ? NetSendTarget::peers() : NetSendTarget::connection( connectionID );
            }
        };
    } // namespace

    NetMessageRouter::NetMessageRouter()
        : _listHandler{}
        , _listNewHandler{}
        , _handlerVisitDepth{ 0 }
        , _arrType{}
        , _listPollCount{}
        , _limitedTypeCount{ 0 }
        , _typeStats{}
        , _inbound{}
        , _malformedCount{}
        , _unclaimedNotificationCount{ 0 }
        , _mapPeerWireVersion{}
        , _mapPresenceCount{}
        , _listRejectedConnection{}
        , _listHeldByConnection{}
        , _pClock{ &MonotonicClock::now }
        , _sessionSerial{ 0 }
        , _worldClock{}
        , _worldLinkSerial{ 0 }
        , _sentClock{ 0 }
        , _worldSceneID{ 0 }
        , _localSceneID{}
        , _announcedGeneration{ 0 }
        , _worldGeneration{ 0 }
        , _bWireVersionsChanged{ SW_FALSE }
    {
    }

    Subscription NetMessageRouter::registerHandler( INetMessageHandler* pHandler )
    {
        if ( pHandler == nullptr )
        {
            SW_LOG_ERROR_ID( "Net.RouterNullHandler", "NetMessageRouter: registerHandler got a null handler" );
            return Subscription{};
        }
        // 이미 단 처리기를 다시 달면 자기가 맡은 종류와 겹쳐 아래에서 거절된다. 종류를 맡지 않는(사건만 받는) 처리기는 등록마다 항목 하나 · 구독 하나다.
        const uint8  rangeBase    = pHandler->getMessageRangeBase();
        const uint16 typeMask     = pHandler->getMessageTypeMask();
        const uint16 notifiedMask = pHandler->getNotifiedTypeMask();
        // 방향을 적지 않은 종류는 받지 않는다 — 어느 역할이 받아도 되는지 모르면 반대 방향을 거를 수 없다(폴백 없음).
        const uint16 missingDirectionMask = static_cast<uint16>( typeMask & ~pHandler->getMessageDirectionMask().getDeclaredMask() );
        if ( missingDirectionMask != 0 )
        {
            SW_LOG_ERROR_ID( "Net.RouterTypeWithoutDirection", "NetMessageRouter: range 0x%02x types (mask 0x%04x) have no declared direction - the handler is refused (declare each message ToServer, ToClient or Both)",
                             static_cast<int32>( rangeBase ), static_cast<int32>( missingDirectionMask ) );
            return Subscription{};
        }
        // 서버로 갈 수 있는 종류는 상한이 있어야 한다 — 없으면 한 클라이언트가 틱 하나에 시킬 수 있는 일이 무한이다(폴백 없음).
        const uint16 toServerMask = static_cast<uint16>( typeMask & pHandler->getMessageDirectionMask()._toServerMask );
        for ( int32 offset = 0; offset < NetMessageRange::kSize; ++offset )
        {
            if ( ( ( toServerMask >> offset ) & 1u ) == 0 || pHandler->getMaxPerPoll( static_cast<uint8>( rangeBase + offset ) ) != 0 )
                continue;
            SW_LOG_ERROR_ID( "Net.RouterTypeWithoutLimit", "NetMessageRouter: message type 0x%02x travels to the server without a request limit - the handler is refused (declare it with NetLimitedMessageDesc)",
                             static_cast<int32>( rangeBase ) + offset );
            return Subscription{};
        }
        // 한 영역은 표 하나다 — 영역을 나눠 맡는 처리기(락스텝 · 롤백)는 같은 표의 판을 낸다. 다르면 상대와 견줄 판이 둘이 된다.
        const uint32 wireVersion     = pHandler->getWireVersion();
        const uint32 existingVersion = findWireVersion( rangeBase );
        const bool   bBothHaveTable  = wireVersion != INetMessageHandler::kNoMessageTable && existingVersion != INetMessageHandler::kNoMessageTable;
        if ( bBothHaveTable && wireVersion != existingVersion )
        {
            SW_LOG_ERROR_ID( "Net.RouterTableVersionConflict", "NetMessageRouter: range 0x%02x already uses message table version %# - a handler with version %# is refused (one range is one table)",
                             static_cast<int32>( rangeBase ), existingVersion, wireVersion );
            return Subscription{};
        }
        for ( int32 offset = 0; offset < NetMessageRange::kSize; ++offset )
        {
            const int32 type        = static_cast<int32>( rangeBase ) + offset;
            const bool  bRouterType = NetMessageRange::isRouterType( type ) && ( ( ( typeMask | notifiedMask ) >> offset ) & 1u ) != 0;
            if ( bRouterType )
            {
                SW_LOG_ERROR_ID( "Net.RouterTypeReserved", "NetMessageRouter: message type 0x%02x belongs to the router - the new handler is refused", type );
                return Subscription{};
            }
            const bool bClaimed = ( ( typeMask >> offset ) & 1u ) != 0 && type < kTypeCount && _arrType[type]._pHandler != nullptr;
            if ( bClaimed )
            {
                SW_LOG_ERROR_ID( "Net.RouterTypeClaimed", "NetMessageRouter: message type 0x%02x is already claimed - the new handler is refused (give it its own range or a disjoint type mask)", type );
                return Subscription{};
            }
            const bool bNotificationClaimed = ( ( notifiedMask >> offset ) & 1u ) != 0 && type < kTypeCount && _arrType[type]._pNotificationHandler != nullptr;
            if ( bNotificationClaimed )
            {
                SW_LOG_ERROR_ID( "Net.RouterNotificationTypeClaimed", "NetMessageRouter: delivery notices of message type 0x%02x are already claimed - the new handler is refused", type );
                return Subscription{};
            }
        }
        _listHandler.push_back( pHandler );
        _listNewHandler.push_back( pHandler );
        rebuildTypeTable();
        _bWireVersionsChanged = SW_TRUE;
        return _subscriptions.issue( pHandler );
    }

    void NetMessageRouter::closeSession()
    {
        _subscriptions.detachAll();
        if ( _handlerVisitDepth > 0 )
            std::fill( _listHandler.begin(), _listHandler.end(), nullptr ); // 도는 중인 `forEachHandler` 가 칸 수를 들고 있다
        else
            _listHandler.clear();
        _listNewHandler.clear();
        rebuildTypeTable();
        _mapPeerWireVersion.clear();
        _mapPresenceCount.clear();
        _listRejectedConnection.clear();
        for ( vector<HeldMessage>& listHeld : _listHeldByConnection )
        {
            listHeld.clear(); // 바깥 줄은 두어 다시 주는 반복의 번호가 그대로 맞는다
        }
        ++_sessionSerial;
        _worldSceneID         = 0;
        _localSceneID         = nullopt;
        _announcedGeneration  = 0;
        _worldGeneration      = 0;
        _sentClock            = 0;
        _bWireVersionsChanged = SW_FALSE;
        _worldClock.reset( NetPeerRole::Client );
    }

    void NetMessageRouter::releaseHandler( INetMessageHandler* pHandler )
    {
        // 주소로만 찾는다 — 역참조하지 않는다. 도는 중이면 칸만 비운다(`forEachHandler`).
        if ( _handlerVisitDepth > 0 )
        {
            if ( const optional<size_t> index = VectorUtil::findIndex( _listHandler, pHandler ) )
                _listHandler[*index] = nullptr;
        }
        else
        {
            VectorUtil::removeSingle( _listHandler, pHandler );
        }
        VectorUtil::removeSingle( _listNewHandler, pHandler );
        rebuildTypeTable();
    }

    template <typename Visitor>
    void NetMessageRouter::forEachHandler( Visitor&& visit )
    {
        ++_handlerVisitDepth;
        const size_t handlerCount = _listHandler.size(); // 순회 중 단 처리기는 다음 차례부터
        for ( size_t handlerIndex = 0; handlerIndex < handlerCount; ++handlerIndex )
        {
            INetMessageHandler* const pHandler = _listHandler[handlerIndex]; // 처리기가 처리기를 달면 벡터가 다시 할당된다 — 칸 참조를 들고 부르지 않는다
            if ( pHandler != nullptr )
                visit( *pHandler );
        }
        if ( --_handlerVisitDepth == 0 )
            VectorUtil::removeValue( _listHandler, nullptr );
    }

    template <typename Visitor>
    void NetMessageRouter::forEachHandler( Visitor&& visit ) const
    {
        for ( INetMessageHandler* const pHandler : _listHandler )
        {
            if ( pHandler != nullptr ) // 도는 중에 풀린 칸(위의 알리는 순회)
                visit( *pHandler );
        }
    }

    uint32 NetMessageRouter::findWireVersion( uint8 rangeBase ) const
    {
        uint32 foundVersion = INetMessageHandler::kNoMessageTable;
        forEachHandler( [rangeBase, &foundVersion]( const INetMessageHandler& handler )
        {
            const bool bFirstMatch = foundVersion == INetMessageHandler::kNoMessageTable && handler.getMessageRangeBase() == rangeBase;
            if ( bFirstMatch )
                foundVersion = handler.getWireVersion();
        } );
        return foundVersion;
    }

    void NetMessageRouter::sendWireVersions( INetPeers& peers, int32 connectionID )
    {
        vector<PeerWireVersion> listOwn;
        std::as_const( *this ).forEachHandler( [&listOwn]( const INetMessageHandler& handler )
        {
            const uint32 wireVersion = handler.getWireVersion();
            const uint8  rangeBase   = handler.getMessageRangeBase();
            const bool   bListed     = ContainerUtil::containsIf( listOwn, [rangeBase]( const PeerWireVersion& entry )
            { return entry._rangeBase == rangeBase; } );
            if ( wireVersion != INetMessageHandler::kNoMessageTable && bListed == false )
                listOwn.push_back( PeerWireVersion{ wireVersion, rangeBase } );
        } );
        if ( listOwn.empty() )
            return;
        NetMessageWriter messageWriter;
        BitWriter&       writer = messageWriter.begin( NetMessageRange::kRouterWireVersionType );
        writer.writeVarUint( listOwn.size() );
        for ( const PeerWireVersion& entry : listOwn )
        {
            writer.writeBits( entry._rangeBase, 8 );
            writer.writeUint32( entry._wireVersion );
        }
        (void)messageWriter.sendRaw( peers, NetMessageRouterInternal::makeAnnounceTarget( connectionID ), NetChannelType::ReliableOrdered ); // 보낼 곳이 없으면 연결이 열릴 때 다시 보낸다
    }

    void NetMessageRouter::receiveWireVersions( INetPeers& peers, int32 connectionID, const uint8* pData, int32 size )
    {
        // 영역은 모두 해서 kTypeCount / kSize 개다 — 그보다 많은 알림은 깨진 것이다(상대가 보낸 수를 믿고 할당하지 않는다).
        constexpr uint64        kMaxRangeCount = static_cast<uint64>( kTypeCount / NetMessageRange::kSize );
        BitReader               body( pData + 1, size - 1 );
        const uint64            count = body.readVarUint();
        vector<PeerWireVersion> listPeer;
        for ( uint64 index = 0; body.hasFailed() == false && index < count && count <= kMaxRangeCount; ++index )
        {
            PeerWireVersion entry;
            entry._rangeBase   = static_cast<uint8>( body.readBits( 8 ) );
            entry._wireVersion = body.readUint32();
            listPeer.push_back( entry );
        }
        if ( body.hasFailed() || count > kMaxRangeCount )
        {
            rejectMalformed( peers, connectionID, pData[0] );
            return;
        }
        _mapPeerWireVersion[connectionID] = std::move( listPeer );
        (void)disconnectOnWireVersionMismatch( peers, connectionID );
    }

    NetMessageRouter::WorldOrder NetMessageRouter::compareWorld( uint8 generation, uint8 localGeneration )
    {
        if ( generation == localGeneration )
            return WorldOrder::Same;
        if ( localGeneration == 0 )
            return WorldOrder::Later; // 이쪽에는 아직 월드가 없다
        if ( generation == 0 )
            return WorldOrder::Earlier; // 보낸 쪽이 월드를 모른다
        constexpr int32 kCycle = std::numeric_limits<uint8>::max();
        const int32     ahead  = ( static_cast<int32>( generation ) - static_cast<int32>( localGeneration ) + kCycle ) % kCycle;
        return ahead <= kCycle / 2 ? WorldOrder::Later : WorldOrder::Earlier;
    }

    bool NetMessageRouter::isFromOtherWorld( const INetPeers& peers, int32 connectionID, const INetMessageHandler& handler, const uint8* pData, int32 size ) const
    {
        if ( handler.isWorldScoped() == false || size <= 1 )
            return false;
        // 세대 바이트는 보낸 쪽이 적은 값이다. 서버는 들어온 연결(`receivePresence`)인지도 본다 — 나간 뒤 보낸 것은 `onPeerLeftWorld` 가 다시 오지 않아 처리기에 남는다
        const bool bServerWorld = peers.isServer() && _worldGeneration != 0;
        const bool bNotEntered  = bServerWorld && peers.isInWorld( connectionID ) == false;
        return bNotEntered || pData[1] != _worldGeneration;
    }

    bool NetMessageRouter::isLaterWorld( uint8 generation ) const
    {
        return compareWorld( generation, _worldGeneration ) == WorldOrder::Later;
    }

    void NetMessageRouter::setWorldGeneration( INetPeers& peers, uint8 generation )
    {
        _worldGeneration = generation;
        _sentClock       = 0;
        _worldClock.reset( peers.isServer() ? NetPeerRole::Server : NetPeerRole::Client );
        peers.setWorldGeneration( generation ); // 이 뒤에 보내는 월드 범위 메시지가 싣는다
    }

    void NetMessageRouter::openWorld( INetPeers& peers, uint64 sceneID )
    {
        SW_ASSERT( peers.isServer() ); // 세대는 서버가 정한다 — 클라이언트는 받기만 한다
        ++_worldLinkSerial;
        vector<int32> listConnection;
        peers.collectInWorld( listConnection );
        for ( const int32 connectionID : listConnection )
        {
            removeFromWorld( peers, connectionID ); // 앞 월드다 — 클라이언트가 새 월드에 들어오면 다시 알린다
        }
        _worldSceneID        = sceneID;
        _announcedGeneration = static_cast<uint8>( SlotHandle::nextGeneration( _announcedGeneration, std::numeric_limits<uint8>::max() ) );
        setWorldGeneration( peers, _announcedGeneration );
        sendWorldGeneration( peers, constant::invalid_index::kInt32 );
    }

    void NetMessageRouter::setLocalScene( INetPeers& peers, uint64 sceneID )
    {
        SW_ASSERT( peers.isServer() == false );
        ++_worldLinkSerial;
        _localSceneID = sceneID;
        if ( _worldGeneration != 0 && _localSceneID == _worldSceneID )
            sendPresence( peers ); // 같은 씬을 이쪽만 다시 세웠다 — 서버가 상태를 처음부터 보낸다
        updateClientWorld( peers );
    }

    void NetMessageRouter::updateClientWorld( INetPeers& peers )
    {
        const uint8 generation = _localSceneID == _worldSceneID ? _announcedGeneration : uint8{ 0 }; // 아직 씬을 세우지 않았으면(빈 값) 어느 월드에도 들지 않는다
        if ( generation == _worldGeneration )
            return;
        setWorldGeneration( peers, generation );
        sendPresence( peers );
        if ( generation == 0 )
            return;
        forEachHandler( [generation]( INetMessageHandler& handler )
        { handler.onWorldOpened( generation ); } );
    }

    void NetMessageRouter::announceEnteredPeers( INetPeers& peers )
    {
        if ( _listNewHandler.empty() )
            return;
        vector<INetMessageHandler*> listHandler;
        listHandler.swap( _listNewHandler );
        vector<int32> listConnection;
        peers.collectInWorld( listConnection );
        for ( INetMessageHandler* pHandler : listHandler )
        {
            for ( const int32 connectionID : listConnection )
            {
                if ( VectorUtil::contains( _listHandler, pHandler ) ) // 앞 처리기가 알림 안에서 구독을 풀 수 있다
                    pHandler->onPeerEnteredWorld( connectionID );
            }
        }
    }

    void NetMessageRouter::removeFromWorld( INetPeers& peers, int32 connectionID )
    {
        if ( peers.isServer() == false || peers.isInWorld( connectionID ) == false )
            return;
        peers.setInWorld( connectionID, false );
        forEachHandler( [connectionID]( INetMessageHandler& handler )
        { handler.onPeerLeftWorld( connectionID ); } );
    }

    void NetMessageRouter::sendPresence( INetPeers& peers ) const
    {
        if ( peers.getConnectedCount() == 0 )
            return; // 붙으면 서버의 알림을 받고 다시 정한다
        NetMessageWriter messageWriter;
        messageWriter.begin( NetMessageRange::kRouterPresenceType ).writeBits( _worldGeneration, 8 );
        (void)messageWriter.sendRaw( peers, NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered ); // 닫히는 중이면 알릴 곳이 없다
    }

    void NetMessageRouter::receivePresence( INetPeers& peers, int32 connectionID, const uint8* pData, int32 size )
    {
        if ( peers.isServer() == false )
        {
            rejectWrongDirection( peers, connectionID, pData[0], NetPeerRole::Client );
            return;
        }
        BitReader   body( pData + 1, size - 1 );
        const uint8 generation = static_cast<uint8>( body.readBits( 8 ) );
        if ( body.hasFailed() )
        {
            rejectMalformed( peers, connectionID, pData[0] );
            return;
        }
        PresenceCount&             presence = _mapPresenceCount[connectionID];
        const MonotonicNanoseconds now      = _pClock();
        if ( now - presence._windowStart >= kPresenceSpan )
            presence = PresenceCount{ now, 0 };
        if ( ++presence._count > kMaxPresencePerSpan )
        {
            rejectMalformed( peers, connectionID, pData[0] );
            return;
        }
        removeFromWorld( peers, connectionID ); // 다시 들어온 것도 처음부터다
        if ( generation == 0 || generation != _worldGeneration )
            return; // 나갔거나, 서버가 그 사이 새 월드를 열었다(새 세대의 알림을 받고 다시 들어온다)
        peers.setInWorld( connectionID, true );
        forEachHandler( [connectionID]( INetMessageHandler& handler )
        { handler.onPeerEnteredWorld( connectionID ); } );
    }

    void NetMessageRouter::sendWorldGeneration( INetPeers& peers, int32 connectionID ) const
    {
        NetMessageWriter messageWriter;
        BitWriter&       body = messageWriter.begin( NetMessageRange::kRouterWorldType );
        body.writeBits( _announcedGeneration, 8 );
        body.writeVarUint( _worldSceneID );
        (void)messageWriter.sendRaw( peers, NetMessageRouterInternal::makeAnnounceTarget( connectionID ), NetChannelType::ReliableOrdered ); // 보낼 곳이 없으면 연결이 열릴 때 보낸다
    }

    void NetMessageRouter::receiveWorldGeneration( INetPeers& peers, int32 connectionID, const uint8* pData, int32 size )
    {
        if ( peers.isServer() )
        {
            rejectWrongDirection( peers, connectionID, pData[0], NetPeerRole::Server );
            return;
        }
        BitReader    body( pData + 1, size - 1 );
        const uint8  generation = static_cast<uint8>( body.readBits( 8 ) );
        const uint64 sceneID    = body.readVarUint();
        if ( body.hasFailed() || generation == 0 )
        {
            rejectMalformed( peers, connectionID, pData[0] );
            return;
        }
        _announcedGeneration = generation;
        _worldSceneID        = sceneID;
        updateClientWorld( peers );
    }

    void NetMessageRouter::rejectMalformed( INetPeers& peers, int32 connectionID, uint8 type )
    {
        _malformedCount.add();
        SW_LOG_WARNING_ONCE_ID( "Net.RouterMessageMalformed", "NetMessageRouter: connection %# sent a broken router message of type 0x%02x - disconnecting it", connectionID, static_cast<int32>( type ) );
        peers.disconnect( connectionID, NetLinger::none() );
        _listRejectedConnection.push_back( connectionID );
    }

    void NetMessageRouter::advanceWorldClock( INetPeers& peers, GameSeconds frameTime )
    {
        _worldClock.advance( frameTime );
        const uint32 sendIndex = _worldClock.getWholeTick( kClockSendTicks );
        const bool   bSend     = peers.isServer() && _worldGeneration != 0 && sendIndex != _sentClock;
        if ( bSend == false )
            return;
        _sentClock = sendIndex;
        if ( peers.getConnectedCount() == 0 )
            return;
        NetMessageWriter messageWriter;
        BitWriter&       body = messageWriter.begin( NetMessageRange::kRouterClockType );
        body.writeBits( _worldGeneration, 8 );
        body.writeVarUint( _worldClock.getWholeTick( 1u ) );
        (void)messageWriter.sendRaw( peers, NetSendTarget::all(), NetChannelType::Unreliable ); // 잃어도 다음 것이 더 새 시각이다
    }

    void NetMessageRouter::receiveWorldClock( INetPeers& peers, int32 connectionID, const uint8* pData, int32 size )
    {
        if ( peers.isServer() )
        {
            rejectWrongDirection( peers, connectionID, pData[0], NetPeerRole::Server );
            return;
        }
        BitReader    body( pData + 1, size - 1 );
        const uint8  generation = static_cast<uint8>( body.readBits( 8 ) );
        const uint32 serverTick = body.readVarUint<uint32>();
        if ( body.hasFailed() || generation == 0 )
        {
            rejectMalformed( peers, connectionID, pData[0] );
            return;
        }
        if ( generation == _worldGeneration )
            _worldClock.observe( serverTick ); // 다른 월드의 시각은 이 수열이 아니다
    }

    void NetMessageRouter::setClock( ClockFunction pClock )
    {
        SW_ASSERT( pClock != nullptr );
        _pClock = pClock;
    }

    bool NetMessageRouter::isBlockedByHeld( int32 connectionID, uint8 rangeBase, uint64 key ) const
    {
        if ( connectionID < 0 || static_cast<size_t>( connectionID ) >= _listHeldByConnection.size() )
            return false;
        for ( const HeldMessage& held : _listHeldByConnection[static_cast<size_t>( connectionID )] )
        {
            const bool bHoldsKey = held._reason == HoldReason::MissingHandler || held._key == key;
            if ( held._rangeBase == rangeBase && bHoldsKey )
                return true;
        }
        return false;
    }

    bool NetMessageRouter::isBlockedByMissingHandler( int32 connectionID, uint8 rangeBase ) const
    {
        if ( connectionID < 0 || static_cast<size_t>( connectionID ) >= _listHeldByConnection.size() )
            return false;
        for ( const HeldMessage& held : _listHeldByConnection[static_cast<size_t>( connectionID )] )
        {
            if ( held._rangeBase == rangeBase && held._reason == HoldReason::MissingHandler )
                return true;
        }
        return false;
    }

    void NetMessageRouter::deferMessage( INetPeers& peers, const NetInboundMessage& message, const uint8* pData, uint64 key, Duration hold, HoldReason reason )
    {
        SW_ASSERT( message._connectionID >= 0 ); // 부르는 쪽이 거른다(처리기 없는 보류는 `deliverOrHold`, 나머지는 `dispatch` 가 음수를 Malformed 로)
        const size_t connectionIndex = static_cast<size_t>( message._connectionID );
        if ( connectionIndex >= _listHeldByConnection.size() )
            _listHeldByConnection.resize( connectionIndex + 1 );
        vector<HeldMessage>& listHeld = _listHeldByConnection[connectionIndex];
        HeldMessage          held;
        held._buffer.assign( pData, static_cast<size_t>( message._size ) );
        held._key          = key;
        held._deadline     = _pClock() + hold;
        held._connectionID = message._connectionID;
        held._channel      = message._channel;
        held._reason       = reason;
        held._rangeBase    = static_cast<uint8>( pData[0] - pData[0] % NetMessageRange::kSize );
        int32 heldBytes    = message._size;
        for ( const HeldMessage& other : listHeld )
        {
            heldBytes += static_cast<int32>( other._buffer.size() );
        }
        if ( static_cast<int32>( listHeld.size() ) >= kMaxHeldMessages || heldBytes > kMaxHeldBytes )
            reportDeliveryFailed( peers, held, NetDeliveryFailure::Overflow );
        else
            listHeld.push_back( std::move( held ) );
    }

    void NetMessageRouter::reportDeliveryFailed( INetPeers& peers, const HeldMessage& held, NetDeliveryFailure reason )
    {
        _deliveryFailedCount.add();
        if ( held._reason == HoldReason::MissingHandler )
        {
            SW_LOG_WARNING_ONCE_ID( "Net.RouterNoHandlerInTime", "NetMessageRouter: a reliable message of type 0x%02x from connection %# found no handler in time - dropped (further ones are only counted)",
                                    static_cast<int32>( held._buffer.data()[0] ), held._connectionID );
            return; // 처리기를 달지 않는 쪽(키트가 없는 씬)일 수 있다 — 보류를 선언했는지 모른다
        }
        SW_LOG_WARNING_ONCE_ID( "Net.RouterDeliveryFailed", "NetMessageRouter: a held message of type 0x%02x (key %#) from connection %# was not delivered (reason %#)", static_cast<int32>( held._buffer.data()[0] ), held._key,
                                held._connectionID, static_cast<int32>( reason ) );
        NetMessageWriter messageWriter;
        BitWriter&       writer = messageWriter.begin( NetMessageRange::kRouterDeliveryFailedType );
        writer.writeBits( held._buffer.data()[0], 8 );
        writer.writeBits( static_cast<uint32>( reason ), 2 );
        writer.writeVarUint( held._key );
        (void)messageWriter.sendRaw( peers, NetSendTarget::connection( held._connectionID ), NetChannelType::ReliableOrdered ); // 닫히는 중이면 알릴 곳이 없다
    }

    void NetMessageRouter::receiveDeliveryFailed( INetPeers& peers, int32 connectionID, const uint8* pData, int32 size )
    {
        BitReader    body( pData + 1, size - 1 );
        const uint8  type   = static_cast<uint8>( body.readBits( 8 ) );
        const uint32 reason = body.readBits( 2 );
        const uint64 key    = body.readVarUint();
        if ( body.hasFailed() || reason >= static_cast<uint32>( NetDeliveryFailure::Count ) )
        {
            rejectMalformed( peers, connectionID, pData[0] );
            return;
        }
        forEachHandler( [connectionID, type, key, reason]( INetMessageHandler& handler )
        {
            if ( NetMessageRange::isInRange( type, handler.getMessageRangeBase() ) )
                handler.onMessageDeliveryFailed( connectionID, type, key, static_cast<NetDeliveryFailure>( reason ) );
        } );
    }

    NetHandleResult NetMessageRouter::deliverOrHold( INetPeers& peers, NetPeerRole role, const NetInboundMessage& message, const uint8* pData, MissingHandlerAction missingHandler )
    {
        const NetMessageContext   context{ pData, message._size, message._connectionID, message._channel, message._size > 0 ? pData[0] : uint8{ 0 } };
        const bool                bReliable = NetProtocol::isReliable( message._channel );
        INetMessageHandler* const pHandler  = message._size > 0 ? _arrType[pData[0]]._pHandler : nullptr;
        if ( pHandler == nullptr )
        {
            // 엔진 영역(부하 메시지 등)은 처리기 없이 버리는 종류가 있다. 비신뢰는 늦으면 쓸모가 없다.
            const bool bHold = missingHandler == MissingHandlerAction::Hold && bReliable && message._size > 0 && pData[0] >= NetMessageRange::kFramework && message._connectionID >= 0;
            if ( bHold == false )
                return NetHandleResult::NotMine;
            deferMessage( peers, message, pData, 0, kMissingHandlerHold, HoldReason::MissingHandler );
            return NetHandleResult::NotReady;
        }
        const uint8 rangeBase = pHandler->getMessageRangeBase();
        if ( isFromOtherWorld( peers, message._connectionID, *pHandler, pData, message._size ) )
        {
            _otherWorldCount.add(); // 월드가 바뀌는 사이 날아오던 것이다 — 번호가 같은 다른 것에 닿지 않는다. 들어오면 서버가 처음부터 보낸다
            return NetHandleResult::Handled;
        }
        if ( bReliable && isBlockedByMissingHandler( message._connectionID, rangeBase ) )
        {
            deferMessage( peers, message, pData, 0, kMissingHandlerHold, HoldReason::MissingHandler ); // 처리기를 기다리던 앞 메시지를 앞지르지 않는다
            return NetHandleResult::NotReady;
        }
        const int32  headSize         = pHandler->getHeaderSize();
        const uint32 holdMilliseconds = bReliable ? pHandler->getHoldLimit( pData[0] ) : 0u;
        const uint64 key              = holdMilliseconds != 0u && message._size >= headSize ? pHandler->readMessageHoldKey( pData[0], BitReader( pData + headSize, message._size - headSize ) ) : 0u;
        if ( holdMilliseconds != 0u && isBlockedByHeld( message._connectionID, rangeBase, key ) )
        {
            deferMessage( peers, message, pData, key, Duration::fromMilliseconds( holdMilliseconds ), HoldReason::HoldKey ); // 같은 대상의 앞 메시지가 기다린다 — 앞지르지 않는다
            return NetHandleResult::NotReady;
        }
        const uint32          sessionSerial = _sessionSerial;
        const NetHandleResult result        = dispatch( role, context, pData, message._size );
        // 처리기가 그 안에서 세션을 닫았으면 아직이라 답해도 세우지 않는다 — 닫힌 세션의 메시지가 다음 세션의 처리기에 닿는다.
        if ( result != NetHandleResult::NotReady || _sessionSerial != sessionSerial )
            return result;
        if ( holdMilliseconds != 0u )
            deferMessage( peers, message, pData, key, Duration::fromMilliseconds( holdMilliseconds ), HoldReason::HoldKey );
        else if ( bReliable )
            SW_LOG_ERROR_ID( "Net.RouterHoldNotDeclared", "NetMessageRouter: the handler of type 0x%02x is not ready but its message does not declare a hold (NetHeldMessageDesc) - dropped", static_cast<int32>( pData[0] ) );
        return result;
    }

    void NetMessageRouter::retryHeldMessages( INetPeers& peers, NetPeerRole role )
    {
        // 연결마다 줄을 떼어 앞에서부터 다시 준다. 아직이면 새 시한 없이 다시 세워야 하므로 시한은 여기서 지킨다.
        // 떼어 낸 뒤의 연결 줄에는 이번에 다시 세운 앞 메시지만 있어, 앞지르기 검사가 연결 줄 하나만 본다(연결 수에 비례하지 않는다).
        vector<HeldMessage>        listRetry;
        const MonotonicNanoseconds now           = _pClock();
        const uint32               sessionSerial = _sessionSerial;
        for ( size_t connectionIndex = 0; connectionIndex < _listHeldByConnection.size(); ++connectionIndex )
        {
            if ( _listHeldByConnection[connectionIndex].empty() )
                continue;
            listRetry.clear();
            listRetry.swap( _listHeldByConnection[connectionIndex] );
            retryConnectionHeldMessages( peers, role, now, connectionIndex, listRetry );
            if ( _sessionSerial != sessionSerial )
                return; // 처리기가 세션을 닫았다 — 닫기가 남은 연결의 줄도 비웠다
        }
    }

    void NetMessageRouter::retryConnectionHeldMessages( INetPeers& peers, NetPeerRole role, MonotonicNanoseconds now, size_t connectionIndex, vector<HeldMessage>& listRetry )
    {
        const uint32 sessionSerial = _sessionSerial;
        for ( HeldMessage& held : listRetry )
        {
            INetMessageHandler* const pHandler = _arrType[held._buffer.data()[0]]._pHandler;
            const bool                bExpired = now >= held._deadline;
            NetHandleResult           result   = NetHandleResult::NotReady;
            if ( pHandler != nullptr )
            {
                const int32 size     = static_cast<int32>( held._buffer.size() );
                const int32 headSize = pHandler->getHeaderSize();
                if ( isFromOtherWorld( peers, held._connectionID, *pHandler, held._buffer.data(), size ) )
                {
                    reportDeliveryFailed( peers, held, NetDeliveryFailure::WorldChanged ); // 기다리는 사이 월드가 바뀌었거나 보낸 쪽이 나갔다
                    continue;
                }
                if ( held._reason == HoldReason::MissingHandler )
                {
                    if ( isInboundAllowed( held._buffer.data()[0], role ) == false )
                    {
                        rejectWrongDirection( peers, held._connectionID, held._buffer.data()[0], role );
                        continue;
                    }
                    const bool bEarlierWaits = isBlockedByMissingHandler( held._connectionID, held._rangeBase );
                    if ( bEarlierWaits == false )
                        held._reason = HoldReason::HoldKey;
                    const bool bHeadReadable = bEarlierWaits == false && size >= headSize;
                    if ( bHeadReadable && pHandler->getHoldLimit( held._buffer.data()[0] ) != 0u )
                        held._key = pHandler->readMessageHoldKey( held._buffer.data()[0], BitReader( held._buffer.data() + headSize, size - headSize ) );
                }
                const bool bBlocked = held._reason == HoldReason::MissingHandler || VectorUtil::contains( _listRejectedConnection, held._connectionID ) ||
                                      ( pHandler->getHoldLimit( held._buffer.data()[0] ) != 0u && isBlockedByHeld( held._connectionID, held._rangeBase, held._key ) );
                if ( bBlocked == false )
                    result = dispatch( role, NetMessageContext{ held._buffer.data(), size, held._connectionID, held._channel, held._buffer.data()[0] }, held._buffer.data(), size );
            }
            // 처리기가 그 안에서 세션을 닫았다. 이 메시지와 떼어 둔 나머지는 닫힌 세션의 것이라 버린다 — 다시 세우면 다음 세션의 처리기에 닿는다.
            if ( _sessionSerial != sessionSerial )
                return;
            if ( result != NetHandleResult::NotReady )
                continue;
            if ( bExpired )
                reportDeliveryFailed( peers, held, NetDeliveryFailure::TimedOut );
            else
                _listHeldByConnection[connectionIndex].push_back( std::move( held ) ); // 바깥 줄은 줄지 않는다(`closeSession` 도 안쪽만 비운다)
        }
    }

    bool NetMessageRouter::disconnectOnWireVersionMismatch( INetPeers& peers, int32 connectionID )
    {
        const auto iter = _mapPeerWireVersion.find( connectionID );
        if ( iter == _mapPeerWireVersion.end() )
            return false;
        for ( const PeerWireVersion& peer : iter->second )
        {
            const uint32 ownVersion = findWireVersion( peer._rangeBase );
            if ( ownVersion == INetMessageHandler::kNoMessageTable || ownVersion == peer._wireVersion )
                continue;
            SW_LOG_ERROR_ID( "Net.MessageTableVersionMismatch",
                             "NetMessageRouter: connection %# uses message table version %# for range 0x%02x but this build uses %# - disconnecting it (the two builds disagree on that kit's messages)",
                             connectionID, peer._wireVersion, static_cast<int32>( peer._rangeBase ), ownVersion );
            peers.disconnect( connectionID, NetLinger::none() );
            _listRejectedConnection.push_back( connectionID );
            _mapPeerWireVersion.erase( iter );
            return true;
        }
        return false;
    }

    void NetMessageRouter::rebuildTypeTable()
    {
        std::fill( std::begin( _arrType ), std::end( _arrType ), TypeEntry{} );
        _limitedTypeCount = 0;
        _listPollCount.clear();
        std::as_const( *this ).forEachHandler( [this]( INetMessageHandler& handler )
        {
            INetMessageHandler* const     pHandler      = &handler;
            const uint8                   rangeBase     = pHandler->getMessageRangeBase();
            const uint16                  typeMask      = pHandler->getMessageTypeMask();
            const uint16                  notifiedMask  = pHandler->getNotifiedTypeMask();
            const NetMessageDirectionMask directionMask = pHandler->getMessageDirectionMask();
            for ( int32 offset = 0; offset < NetMessageRange::kSize; ++offset )
            {
                const int32 type = static_cast<int32>( rangeBase ) + offset;
                if ( type >= kTypeCount )
                    break;
                TypeEntry& entry             = _arrType[type];
                const bool bNotificationType = ( ( notifiedMask >> offset ) & 1u ) != 0;
                if ( bNotificationType && entry._pNotificationHandler == nullptr )
                    entry._pNotificationHandler = pHandler; // 겹침은 등록 때 거절했다
                if ( ( ( typeMask >> offset ) & 1u ) == 0 )
                    continue;
                if ( entry._pHandler != nullptr )
                {
                    SW_LOG_ERROR_ID( "Net.RouterTypeClaimedTwice", "NetMessageRouter: message type 0x%02x is claimed by two handlers - the first one keeps it", type );
                    continue;
                }
                entry._pHandler         = pHandler;
                entry._bToServer        = ( ( directionMask._toServerMask >> offset ) & 1u ) != 0 ? SW_TRUE : SW_FALSE;
                entry._bToClient        = ( ( directionMask._toClientMask >> offset ) & 1u ) != 0 ? SW_TRUE : SW_FALSE;
                const uint32 maxPerPoll = pHandler->getMaxPerPoll( static_cast<uint8>( type ) );
                if ( maxPerPoll == 0 )
                    continue;
                entry._maxPerPoll = static_cast<uint16>( MathUtil::min( maxPerPoll, uint32{ 0xFFFF } ) );
                entry._limitIndex = static_cast<uint8>( _limitedTypeCount++ );
            }
        } );
    }

    void NetMessageRouter::dispatchNotification( const NetDeliveryNotification& notification )
    {
        INetMessageHandler* pHandler = _arrType[notification._type]._pNotificationHandler;
        if ( pHandler != nullptr )
        {
            pHandler->onDeliveryNotification( notification );
            return;
        }
        if ( _unclaimedNotificationCount == 0 )
        {
            SW_LOG_ERROR_ID( "Net.RouterUnclaimedNotification", "NetMessageRouter: a delivery notice of message type 0x%02x has no handler - the sender did not register (getNotifiedTypeMask); further ones are only counted",
                             static_cast<int32>( notification._type ) );
        }
        ++_unclaimedNotificationCount;
    }

    bool NetMessageRouter::isInboundAllowed( uint8 type, NetPeerRole role ) const
    {
        const TypeEntry& entry = _arrType[type];
        return ( role == NetPeerRole::Server ? entry._bToServer : entry._bToClient ) != SW_FALSE;
    }

    void NetMessageRouter::rejectWrongDirection( INetPeers& peers, int32 connectionID, uint8 type, NetPeerRole role )
    {
        _malformedCount.add();
        SW_LOG_WARNING_ONCE_ID( "Net.RouterWrongDirection", "NetMessageRouter: connection %# sent message type 0x%02x that does not travel toward the %# - disconnecting it", connectionID,
                                static_cast<int32>( type ), role == NetPeerRole::Server ? "server" : "client" );
        peers.disconnect( connectionID, NetLinger::none() );
        _listRejectedConnection.push_back( connectionID );
    }

    // 신뢰 메시지를 넘기면 연결을 끊는다 — 정상 클라이언트는 확인받지 못한 신뢰 메시지를 창까지만 보내므로 상한이 창 이상이면 닿지 않는다
    static_assert( NetRequestLimit::kCommand >= static_cast<uint32>( NetConnection::kReliableWindow ) && NetRequestLimit::kPerTick >= NetRequestLimit::kCommand &&
                   NetRequestLimit::kBurst >= NetRequestLimit::kPerTick && NetMessageRouter::kMissingHandlerMaxPerPoll == NetRequestLimit::kCommand );

    bool NetMessageRouter::recordOverLimit( int32 connectionID, uint8 type, NetChannelType channel )
    {
        const bool bReliable = NetProtocol::isReliable( channel );
        // 처리기 없는 종류도 서버는 거절하지 않고 미룬다(유니티 NGO 의 DeferredMessageManager 처럼). 서버도 씬을 다시 여는 동안 처리기가 빈다.
        // 언리얼처럼 모르는 것을 받자마자 끊으면 그 틈에 정상 클라이언트가 끊긴다. 대신 보류 줄로 시킬 수 있는 일에 요청 상한을 건다.
        const bool bMissingHandler = bReliable && _arrType[type]._pHandler == nullptr && type >= NetMessageRange::kFramework;
        // 라우터 종류(판 · 들고 남 · 전달 실패 알림)는 채널과 무관하게 센다 — 비신뢰로 몰아 보내면 알림마다 판 비교 · 처리기 순회를 시켰다.
        const bool   bRouterType = NetMessageRange::isRouterType( type );
        const uint32 maxPerPoll  = bMissingHandler || bRouterType ? kMissingHandlerMaxPerPoll : _arrType[type]._maxPerPoll;
        if ( maxPerPoll == 0 || connectionID < 0 )
            return false;
        const size_t stride = static_cast<size_t>( _limitedTypeCount ) + 2; // 끝 두 칸이 처리기 없는 종류 · 라우터 종류다
        size_t       slot   = _arrType[type]._limitIndex;
        if ( bMissingHandler )
            slot = static_cast<size_t>( _limitedTypeCount );
        else if ( bRouterType )
            slot = static_cast<size_t>( _limitedTypeCount ) + 1;
        const size_t index = static_cast<size_t>( connectionID ) * stride + slot;
        if ( index >= _listPollCount.size() )
            _listPollCount.resize( ( static_cast<size_t>( connectionID ) + 1 ) * stride, uint16{ 0 } );
        if ( _listPollCount[index] >= maxPerPoll )
            return true;
        ++_listPollCount[index];
        return false;
    }

    void NetMessageRouter::rejectOverLimit( INetPeers& peers, int32 connectionID, uint8 type, NetChannelType channel )
    {
        _overLimitCount.add();
        const bool bReliable = NetProtocol::isReliable( channel );
        if ( bReliable == false )
            return; // 잃어도 되는 것이다 — 로그도 남기지 않는다(요청으로 로그를 채울 수 있다)
        const uint32 maxPerPoll = _arrType[type]._pHandler == nullptr ? kMissingHandlerMaxPerPoll : static_cast<uint32>( _arrType[type]._maxPerPoll );
        SW_LOG_WARNING_ID( "Net.RouterRequestLimit", "NetMessageRouter: connection %# sent more than %# reliable messages of type 0x%02x in one poll - disconnecting it", connectionID,
                           static_cast<int32>( maxPerPoll ), static_cast<int32>( type ) );
        peers.disconnect( connectionID, NetLinger::none() );
        _listRejectedConnection.push_back( connectionID );
    }

    NetHandleResult NetMessageRouter::dispatch( NetPeerRole role, const NetMessageContext& context, const uint8* pData, int32 size )
    {
        if ( pData == nullptr || size <= 0 )
            return NetHandleResult::NotMine;
        INetMessageHandler* pHandler = _arrType[pData[0]]._pHandler;
        if ( pHandler == nullptr )
            return NetHandleResult::NotMine;
        if ( isInboundAllowed( pData[0], role ) == false )
        {
            _malformedCount.add();
            return NetHandleResult::Malformed; // 반대 방향 종류다 — 처리기는 자기 역할이 받는 종류만 본다
        }
        const int32 headSize = pHandler->getHeaderSize();
        if ( size < headSize || context._connectionID < 0 )
        {
            _malformedCount.add();
            return NetHandleResult::Malformed;
        }
        BitReader             body( pData + headSize, size - headSize );
        const NetHandleResult result = pHandler->handleNetMessage( NetMessageContext{ pData, size, context._connectionID, context._channel, pData[0] }, body );
        if ( result == NetHandleResult::Malformed )
            _malformedCount.add();
        return result;
    }

    void NetMessageRouter::dispatchEvent( const NetEndpointEvent& event )
    {
        forEachHandler( [&event]( INetMessageHandler& handler )
        {
            if ( event._type == NetEndpointEvent::Type::Connected )
                handler.onConnectionOpened( event._connectionID );
            else
                handler.onConnectionClosed( event._connectionID, event._reason );
        } );
    }

    int32 NetMessageRouter::poll( INetPeers& peers, vector<NetReceivedMessage>* pOutUnhandled, vector<NetEndpointEvent>* pOutListEvent )
    {
        peers.pollInbound( _inbound );
        _listRejectedConnection.clear();
        std::fill( _listPollCount.begin(), _listPollCount.end(), uint16{ 0 } );
        const NetPeerRole role          = peers.isServer() ? NetPeerRole::Server : NetPeerRole::Client;
        const uint32      sessionSerial = _sessionSerial; // 처리기가 이 `poll` 안에서 세션을 닫았는지 본다
        announceEnteredPeers( peers );
        for ( const NetEndpointEvent& event : _inbound._listEvent )
        {
            _mapPresenceCount.erase( event._connectionID );
            removeFromWorld( peers, event._connectionID ); // 새 연결도 닫힌 연결도 월드에 없다
            if ( role == NetPeerRole::Client )
            {
                // 앞 서버의 세대 · 씬을 이어 보지 않는다(새 서버는 처음부터 센다).
                _announcedGeneration = 0;
                _worldSceneID        = 0;
                setWorldGeneration( peers, 0 );
            }
            // 월드 세대는 처리기가 열림 사건에서 보내는 첫 메시지보다 먼저 닿는다(같은 신뢰 순서 채널).
            const bool bTellWorld = event._type == NetEndpointEvent::Type::Connected && role == NetPeerRole::Server && _announcedGeneration != 0;
            if ( bTellWorld )
                sendWorldGeneration( peers, event._connectionID );
            dispatchEvent( event );
            if ( event._type == NetEndpointEvent::Type::Connected )
            {
                _mapPeerWireVersion.erase( event._connectionID ); // 같은 연결 ID 를 다음 연결이 다시 쓴다
                sendWireVersions( peers, event._connectionID );
            }
            else
            {
                _mapPeerWireVersion.erase( event._connectionID );
                if ( event._connectionID >= 0 && static_cast<size_t>( event._connectionID ) < _listHeldByConnection.size() )
                    _listHeldByConnection[static_cast<size_t>( event._connectionID )].clear(); // 같은 번호의 다음 연결이 물려받지 않는다
            }
        }
        // 등록이 바뀌었으면 알리고, 이미 들고 있는 상대 판과 견준다 — 이 쪽이 늦게 등록한 영역도 메시지를 넘기기 전에 걸러진다.
        if ( _bWireVersionsChanged != SW_FALSE )
        {
            _bWireVersionsChanged = SW_FALSE;
            sendWireVersions( peers, constant::invalid_index::kInt32 );
            vector<int32> listConnection;
            for ( const auto& entry : _mapPeerWireVersion )
            {
                listConnection.push_back( entry.first );
            }
            for ( const int32 connectionID : listConnection )
            {
                (void)disconnectOnWireVersionMismatch( peers, connectionID );
            }
        }
        if ( pOutListEvent != nullptr )
            pOutListEvent->insert( pOutListEvent->end(), _inbound._listEvent.begin(), _inbound._listEvent.end() );
        for ( const NetDeliveryNotification& notification : _inbound._listDeliveryNotification )
        {
            dispatchNotification( notification );
        }
        retryHeldMessages( peers, role ); // 앞서 온 것이 새 메시지보다 먼저다
        for ( const NetInboundMessage& message : _inbound._listMessage )
        {
            // 처리기가 이번 `poll` 안에서 세션을 닫았다. 함께 받은 나머지는 닫힌 세션의 것이라 넘기지도 세우지도 않는다(세우면 다음 세션의 처리기에 닿는다).
            if ( _sessionSerial != sessionSerial )
                break;
            const uint8* pData = _inbound._bytes.data() + message._offset;
            _typeStats.add( pData, message._size );
            if ( VectorUtil::contains( _listRejectedConnection, message._connectionID ) )
                continue; // 판이 달라 끊은 연결이다 — 다른 표로 읽지 않는다
            // 라우터가 스스로 읽는 종류도 poll 당 상한 안에서만 읽는다(아래 처리기 종류의 상한보다 먼저 처리되므로 따로 센다).
            const bool bRouterType  = message._size > 0 && NetMessageRange::isRouterType( pData[0] );
            const bool bCountRouter = bRouterType && role == NetPeerRole::Server;
            if ( bCountRouter && recordOverLimit( message._connectionID, pData[0], message._channel ) )
            {
                rejectOverLimit( peers, message._connectionID, pData[0], message._channel );
                continue;
            }
            if ( message._size > 0 && pData[0] == NetMessageRange::kRouterWireVersionType )
            {
                receiveWireVersions( peers, message._connectionID, pData, message._size );
                continue;
            }
            if ( message._size > 0 && pData[0] == NetMessageRange::kRouterWorldType )
            {
                receiveWorldGeneration( peers, message._connectionID, pData, message._size );
                continue;
            }
            if ( message._size > 0 && pData[0] == NetMessageRange::kRouterPresenceType )
            {
                receivePresence( peers, message._connectionID, pData, message._size );
                continue;
            }
            if ( message._size > 0 && pData[0] == NetMessageRange::kRouterClockType )
            {
                receiveWorldClock( peers, message._connectionID, pData, message._size );
                continue;
            }
            if ( message._size > 0 && pData[0] == NetMessageRange::kRouterDeliveryFailedType )
            {
                receiveDeliveryFailed( peers, message._connectionID, pData, message._size );
                continue;
            }
            const bool bWrongDirection = message._size > 0 && _arrType[pData[0]]._pHandler != nullptr && isInboundAllowed( pData[0], role ) == false;
            if ( bWrongDirection )
            {
                rejectWrongDirection( peers, message._connectionID, pData[0], role );
                continue;
            }
            const bool bOverLimit = role == NetPeerRole::Server && message._size > 0 && recordOverLimit( message._connectionID, pData[0], message._channel );
            if ( bOverLimit )
            {
                rejectOverLimit( peers, message._connectionID, pData[0], message._channel );
                continue;
            }
            // 처리기 없는 메시지를 부르는 쪽이 받아 가면(테스트 · 하니스) 보류하지 않는다.
            const MissingHandlerAction missingHandler = pOutUnhandled == nullptr ? MissingHandlerAction::Hold : MissingHandlerAction::Return;
            if ( deliverOrHold( peers, role, message, pData, missingHandler ) != NetHandleResult::NotMine || pOutUnhandled == nullptr )
                continue;
            NetReceivedMessage unhandled;
            unhandled._buffer.assign( pData, static_cast<size_t>( message._size ) );
            unhandled._connectionID = message._connectionID;
            unhandled._channel      = message._channel;
            pOutUnhandled->push_back( std::move( unhandled ) );
        }
        _inbound._bytes.secureZero(); // 처리기는 바이트를 이 호출 안에서만 본다 — 평문을 다음 poll 까지 들고 있지 않는다
        forEachHandler( []( INetMessageHandler& handler )
        { handler.onPollFinished(); } );
        return static_cast<int32>( _inbound._listMessage.size() );
    }

    int32 NetMessageRouter::relayToOtherPeers( INetPeers& peers, const NetMessageContext& context )
    {
        const bool bCannotRelay = peers.isServer() == false || context._pMessage == nullptr || context._messageSize <= 0;
        if ( bCannotRelay )
            return 0;
        return peers.send( NetSendTarget::all( context._connectionID ), context._channel, context._pMessage, context._messageSize );
    }
} // namespace sw
