#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetTurnRelay/NetTurnRelayMessage.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/expected.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Hash/SecureUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/SecureRandom.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/Time/Clock.h"

#include "Engine/Network/Session/NetSessionSubsystem.h"

#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/NetConnectionState.h"

#include <limits>

namespace sw
{
    namespace
    {
        struct NetTurnRelayMessageInternal
        {
            /** @brief 자리 토큰 키입니다. @p tokenSeed 가 0 이면 운영체제 난수 128 비트, 아니면 시드에서 만든다(테스트 — 키를 맞힐 수 있다). */
            static SipHashKey makeTokenKey( uint64 tokenSeed )
            {
                if ( tokenSeed != 0 )
                    return SipHashKey{ RandomMix::mix64( tokenSeed ), RandomMix::mix64( ~tokenSeed ) };
                return SipHashKey{ SecureRandom::nextUint64(), SecureRandom::nextUint64() };
            }

            /** @brief @p token 과 주체 @p principalID 가 모두 맞는 차지된 자리를 반환합니다. 토큰이 0 이거나 맞는 자리가 없으면 비어 있습니다. */
            static optional<int32> findReturningSeat( const TurnRoom& room, uint64 token, uint64 principalID )
            {
                if ( token == 0 )
                    return nullopt;
                const TurnSeat* pSeat = VectorUtil::findIf( room._listSeat, [token, principalID]( const TurnSeat& seat )
                {
                    const bool bSameHolder = seat._token == token && seat._principalID == principalID;
                    return seat._bTaken != SW_FALSE && bSameHolder;
                } );
                if ( pSeat == nullptr )
                    return nullopt;
                return static_cast<int32>( pSeat - room._listSeat.data() );
            }

            /** @brief 모습 줄의 열쇠입니다 — 위 32 비트가 방 번호, 아래가 세대. 보낼 때 본문의 두 칸으로 되돌린다. */
            static uint64 makeViewKey( const TurnRoom& room ) { return ( uint64{ room._roomID } << 32u ) | room._generation; }

            /** @brief 자리 하나라도 연결이 붙어 있으면 true 입니다. */
            static bool isAnyConnected( const TurnRoom& room )
            {
                return ContainerUtil::containsIf( room._listSeat, []( const TurnSeat& seat )
                { return seat._connectionID >= 0; } );
            }

            /** @brief 비었으면 원하는 자리(@p wantedSeat), 아니면 앞에서부터 첫 빈 자리를 반환합니다. 다 찼으면 비어 있습니다. */
            static optional<int32> findFreeSeat( const TurnRoom& room, int64 wantedSeat )
            {
                const bool bWantedFree = 0 <= wantedSeat && wantedSeat < static_cast<int64>( room._listSeat.size() ) &&
                                         room._listSeat[static_cast<size_t>( wantedSeat )]._bTaken == SW_FALSE;
                if ( bWantedFree )
                    return static_cast<int32>( wantedSeat );
                return VectorUtil::findIndexBy<&TurnSeat::_bTaken, int32>( room._listSeat, SW_FALSE );
            }
        };
    } // namespace

    // ------------------------------------------------------------------------------
    // TurnRelayServer
    // ------------------------------------------------------------------------------
    TurnRelayServer::TurnRelayServer()
        : _listRoom{}
        , _listPending{}
        , _listBlockedScratch{}
        , _eventBuffer{}
        , _defaultPolicy{}
        , _pHost{ nullptr }
        , _pPolicy{ nullptr }
        , _tokenKey{}
        , _tokenCount{ 0 }
        , _settings{}
        , _totalActionBytes{ 0 }
        , _lastGeneration{ 0 }
        , _messageWriter{}
        , _viewQueue{}
    {
    }

    bool TurnRelayServer::initialize( INetPeers* pHost, const TurnRelayDesc& settings, const ITurnGame* pPolicy, uint64 tokenSeed )
    {
        // 실패하면 호스트 없는 중계기로 남긴다. 메시지와 `update` 가 아무것도 하지 않는다. 값을 범위 안으로 맞춰 돌지 않는다.
        _pHost = nullptr;
        if ( ConfigRangeUtil::validateRanges( settings, "TurnRelayServer" ) == false )
            return false;
        _pHost            = pHost;
        _settings         = settings;
        _pPolicy          = pPolicy != nullptr ? pPolicy : &_defaultPolicy;
        _tokenKey         = NetTurnRelayMessageInternal::makeTokenKey( tokenSeed );
        _tokenCount       = 0;
        _lastGeneration   = 0;
        _totalActionBytes = 0;
        _listRoom.clear();
        _listPending.clear();
        _viewQueue.clear();
        _eventBuffer.clear();
        return true;
    }

    uint64 TurnRelayServer::nextToken()
    {
        // 키 있는 PRF(SipHash-2-4)에 카운터를 넣는다. 옛 식(비밀 + n × 황금비 의 mix64)은 splitmix 수열이라 받은 토큰에서 키를 되찾아 남의 자리 토큰을 맞힐 수 있었다.
        ++_tokenCount;
        uint8 arrCounter[8];
        ByteOrderCodec::writeUint64( arrCounter, _tokenCount );
        const uint64 token = SecureUtil::sipHash24( _tokenKey, arrCounter, sizeof( arrCounter ) );
        return token != 0 ? token : 1u;
    }

    TurnRoom* TurnRelayServer::findRoomMutable( uint32 roomID )
    {
        return VectorUtil::findBy<&TurnRoom::_roomID>( _listRoom, roomID );
    }

    const TurnRoom* TurnRelayServer::findRoom( uint32 roomID ) const
    {
        return VectorUtil::findBy<&TurnRoom::_roomID>( _listRoom, roomID );
    }

    TurnRoom* TurnRelayServer::findRoomOfConnection( int32 connectionID )
    {
        return VectorUtil::findIf( _listRoom, [connectionID]( const TurnRoom& room )
        { return VectorUtil::containsBy<&TurnSeat::_connectionID>( room._listSeat, connectionID ); } );
    }

    int32 TurnRelayServer::countPending( int32 connectionID ) const
    {
        return VectorUtil::countBy<&PendingMessage::_connectionID>( _listPending, connectionID );
    }

    void TurnRelayServer::sendOrQueue( int32 connectionID )
    {
        const int32 pendingCount = countPending( connectionID );
        if ( _messageWriter.getMessageChannel().has_value() == false )
            return; // 서술자가 있는 메시지만 줄에 선다 — 쓰지 못한 메시지는 오류 로그가 남았다
        if ( pendingCount == 0 && _messageWriter.send( *_pHost, NetSendTarget::connection( connectionID ), NetSendMode::failOnFull() ) )
            return;
        if ( _pHost->getConnectionState( connectionID ) != NetConnectionState::Connected )
            return; // 닫힌 연결이다. 돌아오면 토큰으로 다시 받는다
        if ( pendingCount >= kMaxPendingPerConnection )
        {
            SW_LOG_WARNING_ID( "TurnRelay.ConnectionDoesNotAcknowledge", "connection %# does not acknowledge - %# messages are waiting, disconnecting it", connectionID, pendingCount );
            _pHost->disconnect( connectionID, NetLinger::none() );
            return;
        }
        optional<NetQueuedMessage> queued = _messageWriter.makeQueuedMessage();
        if ( queued.has_value() )
            _listPending.push_back( PendingMessage{ std::move( *queued ), connectionID } );
    }

    void TurnRelayServer::flushPending()
    {
        // 연결마다 순서를 지킨다. 한 번 막힌 연결의 뒤쪽 알림은 이번에 보내지 않는다.
        _listBlockedScratch.clear();
        VectorUtil::removeIf( _listPending, [this]( const PendingMessage& pending )
        {
            if ( VectorUtil::contains( _listBlockedScratch, pending._connectionID ) )
                return false;
            if ( _pHost->send( NetSendTarget::connection( pending._connectionID ), pending._message._channel, pending._message._bytes, NetSendMode::failOnFull() ) )
                return true;
            _listBlockedScratch.push_back( pending._connectionID );
            return false;
        } );
    }

    void TurnRelayServer::flushSeat( const TurnRoom& room, TurnSeat& seat )
    {
        if ( seat._connectionID < 0 || countPending( seat._connectionID ) > 0 )
            return; // 줄 선 알림은 `update` 가 먼저 보내고 그 뒤에 이어서 보낸다
        while ( seat._sentActionCount < static_cast<int32>( room._listAction.size() ) )
        {
            const int32       index  = seat._sentActionCount;
            const TurnAction& action = room._listAction[static_cast<size_t>( index )];
            TurnAppliedBody   body;
            body._roomID     = room._roomID;
            body._generation = room._generation;
            body._index      = index;
            body._seat       = action._seat;
            body._action     = action._buffer;
            if ( _messageWriter.writeMessage<NetTurnRelayMessage::Table, NetTurnRelayAppliedMessage>( body ) == false )
                return; // 받아들일 때 상한을 봤다 — 여기 오면 결함이고 오류 로그가 남았다
            if ( _messageWriter.send( *_pHost, NetSendTarget::connection( seat._connectionID ), NetSendMode::failOnFull() ) == 0 )
                return; // 창이 찼으므로 `update` 가 이어서 보낸다
            ++seat._sentActionCount;
        }
        flushView( room, seat );
    }

    void TurnRelayServer::flushView( const TurnRoom& room, TurnSeat& seat )
    {
        const int32 actionCount = static_cast<int32>( room._listAction.size() );
        if ( room._bStarted == SW_FALSE || seat._sentViewActionCount == actionCount )
            return;
        seat._sentViewActionCount = actionCount; // 줄에 선 모습은 `update` 가 잇고, 그사이 새 모습이 오면 줄이 가장 새 것으로 바꾼다
        vector<uint8> view;
        const int32   seatIndex = static_cast<int32>( &seat - room._listSeat.data() );
        if ( _pPolicy->writeSeatView( room, seatIndex, view ) == false )
            return; // 모습이 없는 게임이다
        view.resize( view.size() + sizeof( uint32 ) );
        ByteOrderCodec::writeUint32( view.data() + view.size() - sizeof( uint32 ), static_cast<uint32>( actionCount ) );
        (void)_viewQueue.tryPush( seat._connectionID, NetTurnRelayMessageInternal::makeViewKey( room ), sw::make_shared<const vector<uint8>>( std::move( view ) ) );
        flushViewQueue();
    }

    void TurnRelayServer::flushViewQueue()
    {
        _viewQueue.flush( [this]( int32 connectionID, uint64 key, NetStatePiece&& piece )
        {
            if ( countPending( connectionID ) > 0 )
                return false;
            TurnViewBody body;
            body._roomID     = static_cast<uint32>( key >> 32u );
            body._generation = static_cast<uint32>( key );
            body._piece      = std::move( piece );
            return _messageWriter.writeMessage<NetTurnRelayMessage::Table, NetTurnRelayViewMessage>( body ) && _messageWriter.send( *_pHost, NetSendTarget::connection( connectionID ), NetSendMode::failOnFull() ) != 0;
        } );
    }

    void TurnRelayServer::update( MonotonicNanoseconds now )
    {
        if ( _pHost == nullptr )
            return;
        releaseIdleRooms( now );
        flushPending();
        for ( TurnRoom& room : _listRoom )
        {
            for ( TurnSeat& seat : room._listSeat )
            {
                flushSeat( room, seat );
            }
        }
        flushViewQueue();
    }

    void TurnRelayServer::releaseIdleRooms( MonotonicNanoseconds now )
    {
        // 쉬기 시작한 시각을 먼저 적는다 — 아래 지우기 술어는 원소를 고치지 않는다.
        for ( TurnRoom& room : _listRoom )
        {
            const bool bInPlay = room._bFinished == SW_FALSE && NetTurnRelayMessageInternal::isAnyConnected( room );
            if ( bInPlay )
                room._idleSince.reset();
            else if ( room._idleSince.has_value() == false )
                room._idleSince = now;
        }
        VectorUtil::removeIf( _listRoom, [this, now]( const TurnRoom& room )
        {
            const bool     bConnected = NetTurnRelayMessageInternal::isAnyConnected( room );
            const bool     bHeld      = ContainerUtil::containsIf( room._listSeat, []( const TurnSeat& seat )
            { return seat._token != 0; } ); // 끊긴 사람이 토큰으로 돌아올 수 있다(스스로 떠난 자리는 토큰이 없다)
            const bool     bFinished  = room._bFinished != SW_FALSE;
            const bool     bUnused    = bConnected == false && ( bFinished || room._bStarted == SW_FALSE || bHeld == false ); // 돌아올 판이 없다
            const Duration limit      = bFinished ? _settings._finishedRoom : _settings._abandonedRoom;
            const bool     bExpired   = room._idleSince.has_value() && now - *room._idleSince >= limit;
            if ( bExpired == false && bUnused == false )
                return false;
            _totalActionBytes -= room._actionByteCount;
            TurnRoomBody body;
            body._roomID     = room._roomID;
            body._generation = room._generation;
            for ( const TurnSeat& seat : room._listSeat )
            {
                _viewQueue.remove( seat._connectionID ); // 한 연결은 방 하나에만 앉는다
                if ( seat._connectionID >= 0 && _messageWriter.writeMessage<NetTurnRelayMessage::Table, NetTurnRelayClosedMessage>( body ) )
                    sendOrQueue( seat._connectionID );
            }
            TurnRelayEvent event;
            event._type   = TurnRelayEvent::Type::RoomClosed;
            event._roomID = room._roomID;
            _eventBuffer.push( event );
            return true;
        } );
    }

    void TurnRelayServer::sendJoined( int32 connectionID, const TurnRoom& room, int32 seat )
    {
        TurnJoinedBody body;
        body._roomID     = room._roomID;
        body._generation = room._generation;
        body._seat       = seat;
        body._token      = room._listSeat[static_cast<size_t>( seat )]._token;
        if ( _messageWriter.writeMessage<NetTurnRelayMessage::Table, NetTurnRelayJoinedMessage>( body ) )
            sendOrQueue( connectionID );
    }

    void TurnRelayServer::sendDenied( int32 connectionID, uint32 roomID, TurnRejectReason reason )
    {
        TurnJoinRejectedBody body;
        body._roomID = roomID;
        body._reason = reason;
        if ( _messageWriter.writeMessage<NetTurnRelayMessage::Table, NetTurnRelayDeniedMessage>( body ) )
            sendOrQueue( connectionID );
    }

    void TurnRelayServer::handleJoin( int32 connectionID, const TurnJoinBody& body )
    {
        const uint32 roomID      = body._roomID;
        const int64  wantedSeat  = body._seat;
        const uint64 token       = body._token;
        const uint64 principalID = _pHost->getConnectionPrincipal( connectionID ); // 클라이언트가 보낸 값이 아니다
        const uint64 knownCount  = body._knownActionCount;
        // 한 연결은 자리를 하나만 가진다. 같은 방이면 가진 자리를 다시 알리고, 다른 방이면 거절한다.
        const TurnRoom* pHeldRoom = findRoomOfConnection( connectionID );
        if ( pHeldRoom != nullptr )
        {
            if ( pHeldRoom->_roomID != roomID )
            {
                sendDenied( connectionID, roomID, TurnRejectReason::AlreadySeated );
                return;
            }
            const optional<int32> heldSeat = VectorUtil::findIndexBy<&TurnSeat::_connectionID, int32>( pHeldRoom->_listSeat, connectionID );
            if ( heldSeat.has_value() )
                sendJoined( connectionID, *pHeldRoom, *heldSeat );
            return;
        }
        TurnRoom* pRoom = findRoomMutable( roomID );
        // 지난 세대의 토큰은 새 방의 자리를 열지 못한다. 새 자리도 주지 않는다 — 돌아오려던 판이 없어졌음을 알고 새로 들어오게 한다.
        const bool bRoomGone = pRoom == nullptr || pRoom->_generation != body._generation;
        if ( token != 0 && bRoomGone )
        {
            sendDenied( connectionID, roomID, TurnRejectReason::RoomClosed );
            return;
        }
        if ( pRoom == nullptr )
        {
            // 계정 있는 주체는 방을 하나만 가진다 — 연결을 여럿 열어 방 수 상한을 혼자 채우지 못하게 한다.
            const bool bOwnsRoom = principalID != 0 && VectorUtil::findBy<&TurnRoom::_ownerPrincipalID>( _listRoom, principalID ) != nullptr;
            if ( _pPolicy->canCreateRoom( roomID, principalID ) == false || bOwnsRoom )
            {
                sendDenied( connectionID, roomID, TurnRejectReason::CreateDenied );
                return;
            }
            if ( static_cast<int32>( _listRoom.size() ) >= _settings._maxRoomCount )
            {
                sendDenied( connectionID, roomID, TurnRejectReason::ServerFull );
                return;
            }
            TurnRoom room;
            room._roomID           = roomID;
            room._ownerPrincipalID = principalID;
            room._generation       = ++_lastGeneration;
            room._listSeat.resize( static_cast<size_t>( _settings._seatCount ) );
            _listRoom.push_back( room );
            pRoom = &_listRoom.back();
        }
        // 토큰이 맞는 자리는 돌아온 것으로 본다. 그 자리의 연결이 아직 살아 있으면 빼앗지 않는다. 토큰이 없으면 빈 자리를 준다.
        optional<int32> seatIndex  = NetTurnRelayMessageInternal::findReturningSeat( *pRoom, token, principalID );
        const bool      bReturning = seatIndex.has_value();
        if ( bReturning && pRoom->_listSeat[static_cast<size_t>( *seatIndex )]._connectionID >= 0 )
        {
            sendDenied( connectionID, roomID, TurnRejectReason::SeatInUse );
            return;
        }
        if ( seatIndex.has_value() == false )
            seatIndex = NetTurnRelayMessageInternal::findFreeSeat( *pRoom, wantedSeat );
        if ( seatIndex.has_value() == false )
        {
            sendDenied( connectionID, roomID, TurnRejectReason::RoomFull );
            return;
        }
        TurnSeat& seat            = pRoom->_listSeat[static_cast<size_t>( *seatIndex )];
        seat._bTaken              = SW_TRUE;
        seat._connectionID        = connectionID;
        seat._sentActionCount     = bReturning ? static_cast<int32>( MathUtil::min<uint64>( knownCount, pRoom->_listAction.size() ) ) : 0;
        seat._sentViewActionCount = constant::InvalidIndex::kInt32; // 돌아온 연결도 지금 모습을 받는다
        if ( bReturning == false )
        {
            seat._token       = nextToken();
            seat._principalID = principalID;
        }
        sendJoined( connectionID, *pRoom, *seatIndex );

        TurnRelayEvent event;
        event._type   = bReturning ? TurnRelayEvent::Type::SeatReturned : TurnRelayEvent::Type::Joined;
        event._roomID = roomID;
        event._seat   = *seatIndex;
        _eventBuffer.push( event );
        announceStart( *pRoom, seat, connectionID );
    }

    void TurnRelayServer::announceStart( TurnRoom& room, TurnSeat& seat, int32 connectionID )
    {
        const bool bFull = VectorUtil::allOf( room._listSeat, []( const TurnSeat& other )
        { return other._bTaken != SW_FALSE; } );
        if ( room._bStarted == SW_FALSE && bFull == false )
            return;
        const bool bStartsNow = room._bStarted == SW_FALSE;
        room._bStarted        = SW_TRUE;
        for ( const TurnSeat& other : room._listSeat )
        {
            const bool bNotified = other._connectionID >= 0 && ( bStartsNow || other._connectionID == connectionID );
            if ( bNotified == false )
                continue;
            TurnStartedBody body;
            body._roomID      = room._roomID;
            body._generation  = room._generation;
            body._currentSeat = room._currentSeat;
            if ( _messageWriter.writeMessage<NetTurnRelayMessage::Table, NetTurnRelayStartedMessage>( body ) )
                sendOrQueue( other._connectionID );
        }
        for ( TurnSeat& other : room._listSeat )
        {
            if ( bStartsNow || &other == &seat )
                flushSeat( room, other );
        }
        if ( bStartsNow )
        {
            TurnRelayEvent startEvent;
            startEvent._type   = TurnRelayEvent::Type::Started;
            startEvent._roomID = room._roomID;
            startEvent._seat   = room._currentSeat;
            _eventBuffer.push( startEvent );
        }
    }

    void TurnRelayServer::handleAction( int32 connectionID, const TurnActionBody& body )
    {
        const uint32     roomID          = body._roomID;
        const uint32     submitID        = body._submitID;
        vector<uint8>    actionBuffer    = body._action; // 길이 상한은 `receive` 가 봤다(`NetLimitSettings::_maxTurnActionBytes`)
        const int64      actionByteCount = static_cast<int64>( actionBuffer.size() );
        TurnRoom*        pRoom           = findRoomMutable( roomID );
        int32            seat            = constant::InvalidIndex::kInt32;
        TurnRejectReason reason          = TurnRejectReason::UnknownRoom;
        if ( pRoom != nullptr && pRoom->_generation != body._generation )
        {
            reason = TurnRejectReason::RoomClosed; // 같은 번호를 다시 쓴 방이다 — 지난 판의 늦은 행동은 닿지 않는다
        }
        else if ( pRoom != nullptr )
        {
            const optional<int32> seatIndex = VectorUtil::findIndexBy<&TurnSeat::_connectionID, int32>( pRoom->_listSeat, connectionID );
            seat                            = seatIndex.has_value() ? *seatIndex : constant::InvalidIndex::kInt32;
            if ( seat < 0 )
            {
                reason = TurnRejectReason::UnknownRoom;
            }
            else if ( pRoom->_bStarted == SW_FALSE )
            {
                reason = TurnRejectReason::NotStarted;
            }
            else if ( pRoom->_bFinished != SW_FALSE )
            {
                reason = TurnRejectReason::RoomClosed;
            }
            else if ( _pPolicy->isActionAllowed( *pRoom, seat, actionBuffer ) == false )
            {
                reason = seat != pRoom->_currentSeat ? TurnRejectReason::NotYourTurn : TurnRejectReason::InvalidAction;
            }
            else if ( static_cast<int32>( pRoom->_listAction.size() ) >= _settings._maxActionsPerRoom || pRoom->_actionByteCount + actionByteCount > _settings._maxActionBytesPerRoom )
            {
                reason = TurnRejectReason::HistoryFull;
            }
            else if ( _totalActionBytes + actionByteCount > _settings._maxTotalActionBytes )
            {
                reason = TurnRejectReason::ServerFull;
            }
            else
            {
                pRoom->_actionByteCount += actionByteCount;
                _totalActionBytes += actionByteCount;
                pRoom->_listAction.push_back( TurnAction{ actionBuffer, seat } );
                _pPolicy->applyAction( *pRoom, seat, actionBuffer );
                pRoom->_bFinished = _pPolicy->isRoomFinished( *pRoom ) ? SW_TRUE : SW_FALSE;
                for ( TurnSeat& other : pRoom->_listSeat )
                {
                    flushSeat( *pRoom, other );
                }
                TurnRelayEvent event;
                event._type   = TurnRelayEvent::Type::ActionApplied;
                event._roomID = roomID;
                event._seat   = seat;
                event._index  = static_cast<int32>( pRoom->_listAction.size() ) - 1;
                event._buffer = std::move( actionBuffer );
                _eventBuffer.push( event );
                return;
            }
        }
        TurnActionRejectedBody rejected;
        rejected._roomID     = roomID;
        rejected._generation = body._generation;
        rejected._submitID   = submitID;
        rejected._reason     = reason;
        if ( _messageWriter.writeMessage<NetTurnRelayMessage::Table, NetTurnRelayRejectedMessage>( rejected ) )
            sendOrQueue( connectionID );
    }

    NetHandleResult TurnRelayServer::receive( NetMessageKey<NetTurnRelayJoinMessage>, const NetMessageContext& context, const TurnJoinBody& body )
    {
        if ( _pHost != nullptr )
            handleJoin( context._connectionID, body );
        return NetHandleResult::Handled;
    }

    NetHandleResult TurnRelayServer::receive( NetMessageKey<NetTurnRelayActionMessage>, const NetMessageContext& context, const TurnActionBody& body )
    {
        if ( body._action.size() > static_cast<size_t>( GameInstanceSubsystem::getSubsystem<NetSessionSubsystem>().getLimits()._maxTurnActionBytes ) )
            return NetHandleResult::Malformed; // 클라이언트는 서버가 알린 상한으로 보내기 전에 막는다(`submitAction`)
        if ( _pHost != nullptr )
            handleAction( context._connectionID, body );
        return NetHandleResult::Handled;
    }

    NetHandleResult TurnRelayServer::receive( NetMessageKey<NetTurnRelayLeaveMessage>, const NetMessageContext& context, const TurnRoomBody& body )
    {
        if ( _pHost != nullptr )
            handleLeave( context._connectionID, body );
        return NetHandleResult::Handled;
    }

    void TurnRelayServer::handleLeave( int32 connectionID, const TurnRoomBody& body )
    {
        TurnRoom* const pRoom = findRoomMutable( body._roomID );
        if ( pRoom == nullptr || pRoom->_generation != body._generation )
            return;                        // 이미 되돌린 방이다
        _viewQueue.remove( connectionID ); // 같은 방에 다시 앉으면 클라이언트는 처음부터 모은다 — 모습의 뒤 조각이 남아 가면 깨진 메시지가 된다
        for ( size_t index = 0; index < pRoom->_listSeat.size(); ++index )
        {
            TurnSeat& seat = pRoom->_listSeat[index];
            if ( seat._connectionID != connectionID )
                continue;
            // 스스로 떠난 주인은 방을 더 가지지 않는다 — 남기면 그 주체는 다른 방을 영영 열지 못한다(주체당 방 하나).
            if ( seat._principalID != 0 && seat._principalID == pRoom->_ownerPrincipalID )
                pRoom->_ownerPrincipalID = 0;
            seat         = TurnSeat{}; // 토큰도 버린다 — 시작하기 전이면 남겨 둔 자리가 다음 사람과 판을 시작한다
            seat._bTaken = pRoom->_bStarted;
            TurnRelayEvent event;
            event._type   = TurnRelayEvent::Type::SeatLeft;
            event._roomID = pRoom->_roomID;
            event._seat   = static_cast<int32>( index );
            _eventBuffer.push( event );
        }
    }

    void TurnRelayServer::onConnectionClosed( int32 connectionID, NetDisconnectReason /*reason*/ )
    {
        // 연결 id 는 다음 연결이 다시 쓰므로 그 연결의 큐에 쌓인 알림도 버린다.
        VectorUtil::removeIf( _listPending, [connectionID]( const PendingMessage& pending )
        { return pending._connectionID == connectionID; } );
        _viewQueue.remove( connectionID );
        for ( TurnRoom& room : _listRoom )
        {
            for ( size_t index = 0; index < room._listSeat.size(); ++index )
            {
                TurnSeat& seat = room._listSeat[index];
                if ( seat._connectionID != connectionID )
                    continue;
                seat._connectionID = constant::InvalidIndex::kInt32; // 자리와 토큰은 남긴다
                TurnRelayEvent event;
                event._type   = TurnRelayEvent::Type::SeatLeft;
                event._roomID = room._roomID;
                event._seat   = static_cast<int32>( index );
                _eventBuffer.push( event );
            }
        }
    }

    void TurnRelayServer::pollEvents( vector<TurnRelayEvent>& outListEvent )
    {
        _eventBuffer.takeAll( outListEvent );
    }

    // ------------------------------------------------------------------------------
    // TurnRelayClient
    // ------------------------------------------------------------------------------
    TurnRelayClient::TurnRelayClient()
        : _listAction{}
        , _viewBuffer{}
        , _eventBuffer{}
        , _pHost{ nullptr }
        , _roomID{ 0 }
        , _generation{ 0 }
        , _token{ 0 }
        , _seat{ constant::InvalidIndex::kInt32 }
        , _wantedSeat{ constant::InvalidIndex::kInt32 }
        , _submitIDs{}
        , _bStarted{ SW_FALSE }
        , _bJoinPending{ SW_FALSE }
        , _messageWriter{}
        , _viewAssembly{}
    {
    }

    void TurnRelayClient::initialize( INetPeers* pHost )
    {
        _pHost = pHost;
    }

    void TurnRelayClient::clearRoom()
    {
        _listAction.clear();
        _viewBuffer.clear();
        _viewAssembly.reset();
        _generation = 0;
        _token      = 0;
        _seat       = constant::InvalidIndex::kInt32;
        _bStarted   = SW_FALSE;
    }

    void TurnRelayClient::leave()
    {
        TurnRoomBody body;
        body._roomID     = _roomID;
        body._generation = _generation;
        clearRoom();
        _eventBuffer.clear(); // 떠난 방의 일은 더 알리지 않는다
        _roomID       = 0;
        _bJoinPending = SW_FALSE;
        if ( body._generation != 0 && _messageWriter.writeMessage<NetTurnRelayMessage::Table, NetTurnRelayLeaveMessage>( body ) )
            (void)_messageWriter.send( *_pHost, NetSendTarget::connection( 0 ) ); // 못 보내면 서버가 시간이 지난 뒤 방을 되돌린다
    }

    void TurnRelayClient::join( uint32 roomID, int32 seat )
    {
        if ( _roomID != roomID )
            clearRoom();
        _roomID       = roomID;
        _wantedSeat   = seat;
        _bJoinPending = sendJoin() ? SW_FALSE : SW_TRUE;
    }

    void TurnRelayClient::update()
    {
        if ( _bJoinPending == SW_TRUE && sendJoin() )
            _bJoinPending = SW_FALSE;
    }

    bool TurnRelayClient::sendJoin()
    {
        TurnJoinBody body;
        body._roomID           = _roomID;
        body._seat             = _wantedSeat;
        body._token            = _token;
        body._generation       = _generation;
        body._knownActionCount = static_cast<uint32>( _listAction.size() );
        return _messageWriter.writeMessage<NetTurnRelayMessage::Table, NetTurnRelayJoinMessage>( body ) && _messageWriter.send( *_pHost, NetSendTarget::connection( 0 ) ) != 0;
    }

    uint32 TurnRelayClient::submitAction( const vector<uint8>& buffer )
    {
        const int32 maxActionBytes = GameInstanceSubsystem::getSubsystem<NetSessionSubsystem>().getLimits()._maxTurnActionBytes;
        if ( buffer.size() > static_cast<size_t>( maxActionBytes ) )
        {
            SW_LOG_ERROR_ID( "TurnRelay.TurnActionBytesExceeds", "Turn action of %# bytes exceeds the relay limit of %# bytes - not sent", buffer.size(), maxActionBytes );
            return IDAllocator<uint32>::kInvalid;
        }
        const uint32   submitID = _submitIDs.allocate();
        TurnActionBody body;
        body._roomID     = _roomID;
        body._generation = _generation;
        body._submitID   = submitID;
        body._action     = buffer;
        if ( _messageWriter.writeMessage<NetTurnRelayMessage::Table, NetTurnRelayActionMessage>( body ) )
            (void)_messageWriter.send( *_pHost, NetSendTarget::connection( 0 ) ); // 못 보낸 행동은 거절 알림도 오지 않는다 — 예전과 같다
        return submitID;
    }

    NetHandleResult TurnRelayClient::receive( NetMessageKey<NetTurnRelayJoinedMessage>, const NetMessageContext& /*context*/, const TurnJoinedBody& body )
    {
        if ( body._roomID != _roomID )
            return NetHandleResult::Handled; // 다른 방의 알림이다
        if ( body._generation != _generation )
            clearRoom(); // 같은 번호의 새 방에 앉았다
        _generation = body._generation;
        _seat       = body._seat;
        _token      = body._token;
        TurnRelayEvent event;
        event._type   = TurnRelayEvent::Type::Joined;
        event._roomID = body._roomID;
        event._seat   = _seat;
        _eventBuffer.push( event );
        return NetHandleResult::Handled;
    }

    NetHandleResult TurnRelayClient::receive( NetMessageKey<NetTurnRelayStartedMessage>, const NetMessageContext& /*context*/, const TurnStartedBody& body )
    {
        if ( isCurrentRoom( body._roomID, body._generation ) == false )
            return NetHandleResult::Handled;
        _bStarted = SW_TRUE;
        TurnRelayEvent event;
        event._type   = TurnRelayEvent::Type::Started;
        event._roomID = body._roomID;
        event._seat   = body._currentSeat;
        _eventBuffer.push( event );
        return NetHandleResult::Handled;
    }

    NetHandleResult TurnRelayClient::receive( NetMessageKey<NetTurnRelayAppliedMessage>, const NetMessageContext& /*context*/, const TurnAppliedBody& body )
    {
        if ( isCurrentRoom( body._roomID, body._generation ) == false )
            return NetHandleResult::Handled;
        if ( body._index != static_cast<int32>( _listAction.size() ) )
            return NetHandleResult::Handled; // 이미 가진 행동이다. 다시 들어올 때 겹친 것이다
        _listAction.push_back( TurnAction{ body._action, body._seat } );
        TurnRelayEvent event;
        event._type   = TurnRelayEvent::Type::ActionApplied;
        event._roomID = body._roomID;
        event._index  = body._index;
        event._seat   = body._seat;
        event._buffer = body._action;
        _eventBuffer.push( event );
        return NetHandleResult::Handled;
    }

    NetHandleResult TurnRelayClient::receive( NetMessageKey<NetTurnRelayRejectedMessage>, const NetMessageContext& /*context*/, const TurnActionRejectedBody& body )
    {
        if ( isCurrentRoom( body._roomID, body._generation ) == false )
            return NetHandleResult::Handled;
        TurnRelayEvent event;
        event._type     = TurnRelayEvent::Type::ActionRejected;
        event._roomID   = body._roomID;
        event._submitID = body._submitID;
        event._reason   = body._reason;
        _eventBuffer.push( event );
        return NetHandleResult::Handled;
    }

    NetHandleResult TurnRelayClient::receive( NetMessageKey<NetTurnRelayDeniedMessage>, const NetMessageContext& /*context*/, const TurnJoinRejectedBody& body )
    {
        if ( body._roomID != _roomID )
            return NetHandleResult::Handled;
        if ( body._reason == TurnRejectReason::RoomClosed )
            clearRoom(); // 돌아가려던 방이 되돌려졌다 — 다음 입장은 처음부터다
        TurnRelayEvent event;
        event._type   = TurnRelayEvent::Type::Denied;
        event._roomID = body._roomID;
        event._reason = body._reason;
        _eventBuffer.push( event );
        return NetHandleResult::Handled;
    }

    NetHandleResult TurnRelayClient::receive( NetMessageKey<NetTurnRelayViewMessage>, const NetMessageContext& /*context*/, const TurnViewBody& body )
    {
        if ( isCurrentRoom( body._roomID, body._generation ) == false )
            return NetHandleResult::Handled;
        if ( _viewAssembly.tryAppend( body._piece ) == false )
            return NetHandleResult::Malformed;
        vector<uint8> view;
        if ( _viewAssembly.tryTake( view ) == false )
            return NetHandleResult::Handled; // 뒤 조각이 남았다
        if ( view.size() < sizeof( uint32 ) )
            return NetHandleResult::Malformed;
        const size_t viewBytes = view.size() - sizeof( uint32 );
        ByteReader   reader( view.data() + viewBytes, sizeof( uint32 ) );
        const uint32 actionCount = reader.readUint32();
        if ( actionCount > static_cast<uint32>( std::numeric_limits<int32>::max() ) )
            return NetHandleResult::Malformed;
        view.resize( viewBytes );
        _viewBuffer = std::move( view );
        TurnRelayEvent event;
        event._type   = TurnRelayEvent::Type::ViewChanged;
        event._roomID = body._roomID;
        event._index  = static_cast<int32>( actionCount );
        event._seat   = _seat;
        event._buffer = _viewBuffer;
        _eventBuffer.push( event );
        return NetHandleResult::Handled;
    }

    NetHandleResult TurnRelayClient::receive( NetMessageKey<NetTurnRelayClosedMessage>, const NetMessageContext& /*context*/, const TurnRoomBody& body )
    {
        if ( isCurrentRoom( body._roomID, body._generation ) == false )
            return NetHandleResult::Handled;
        clearRoom();
        TurnRelayEvent event;
        event._type   = TurnRelayEvent::Type::RoomClosed;
        event._roomID = body._roomID;
        _eventBuffer.push( event );
        return NetHandleResult::Handled;
    }

    void TurnRelayClient::pollEvents( vector<TurnRelayEvent>& outListEvent )
    {
        _eventBuffer.takeAll( outListEvent );
    }
} // namespace sw
