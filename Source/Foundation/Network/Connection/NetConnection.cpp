#include "pch.h"

#include "Foundation/Network/Connection/NetConnection.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"

#include "Foundation/Network/Connection/NetFlowLog.h"

namespace sw
{
    /** @brief `writePacket` 이 쓰는 중인 패킷 본문입니다. 채널마다 싣는 함수가 같은 예산과 메시지 수를 나눠 씁니다. */
    struct NetConnection::PacketBody
    {
        BitWriter*           _pWriter{ nullptr };
        SentPacket*          _pSent{ nullptr };
        MonotonicNanoseconds _time{};
        Duration             _resendDelay{};
        int32                _budgetBits{ 0 };
        int32                _usedBits{ 0 };
        int32                _written{ 0 };
        uint16               _sequence{ 0 }; ///< 이 패킷의 번호 — 비신뢰 · 순서만 메시지의 흐름 id 가 (번호, 패킷 안 자리)다

        /** @brief 메시지 하나를 "더 있다" 1비트와 함께 씁니다. 예산이나 메시지 수 상한을 넘으면 쓰지 않고 false 를 반환합니다. */
        [[nodiscard]] bool tryWriteMessage( NetChannelType channel, uint16 messageID, const SecretBuffer& buffer, bool bMore, optional<uint16> afterReliableID = {} );
    };

    namespace
    {
        struct NetConnectionInternal
        {
            static constexpr int32   kAckSelfBitIndex   = -1;  ///< 확인 비트들 앞에서 ack 번호 자신을 한 번 본다
            static constexpr int32   kAckBitCount       = 32;  ///< 머리의 확인 비트 수(가장 새 것 앞의 패킷 서른둘)
            static constexpr int32   kLossWindowPackets = 64;  ///< 손실률을 재는 구간
            static constexpr float64 kLossSampleBoost   = 4.0; ///< 표본이 드문 구간은 더 빨리 따라간다
            static constexpr float32 kBitsPerByte       = 8.0f;
            static constexpr float32 kBitsPerKilobit    = 1000.0f;

            static constexpr int32 kChannelBits    = 2;
            static constexpr int32 kReliableIDBits = 16;

            /** @brief 비신뢰 · 순서만 메시지의 흐름 번호입니다 — (패킷 번호 << 8 | 패킷 안 자리). 자리는 `kMessageCountMax`(255) 아래다. */
            static uint64 makeWirePosition( uint16 sequence, int32 position ) { return ( static_cast<uint64>( sequence ) << 8 ) | static_cast<uint64>( position & 0xFF ); }
            static_assert( static_cast<int32>( NetChannelType::Count ) <= ( 1 << kChannelBits ), "every channel must fit in the channel field" );
            static constexpr float64  kRttSmoothing         = 0.1;
            static constexpr float64  kRttVarianceSmoothing = 0.25; ///< RFC 6298 의 β
            static constexpr float64  kLossSmoothing        = 0.1;
            static constexpr Duration kStatsInterval        = Duration::fromMilliseconds( 250 );

            /** @brief 통계 값 하나(`float32`)를 표본 쪽으로 @p factor 만큼 옮깁니다. 계산은 `float64` 로 합니다. */
            static float32 smoothTowards( float32 current, float64 sample, float64 factor )
            {
                return static_cast<float32>( MathUtil::lerpDelta( static_cast<float64>( current ), sample, factor ) );
            }
            static constexpr int32    kMessageCountMax = 255;
            static constexpr Duration kMinLostAge      = Duration::fromMilliseconds( 500 ); ///< 확인이 이보다 늦으면 잃은 것으로 센다. 유지 간격(0.25초)보다 길게 잡는다(답을 잃으면 다음 교환의 ack 비트가 확인한다).
            static constexpr Duration kBandwidthSpan   = Duration::fromSeconds( 1 );        ///< 대역폭 통계의 윈도우.

            /** @brief 메시지 하나가 차지하는 비트 수입니다(채널, ID, 조각 비트, 비신뢰의 순서 비트와 ID, 길이, 본문). */
            static int32 computeMessageBits( NetChannelType channel, int32 size, bool bAfterReliable )
            {
                const int32 idBits    = channel == NetChannelType::Unreliable ? 0 : kReliableIDBits;
                const int32 moreBits  = channel == NetChannelType::ReliableOrdered ? 1 : 0;
                const int32 orderBits = channel != NetChannelType::Unreliable ? 0 : ( bAfterReliable ? 1 + kReliableIDBits : 1 );
                return kChannelBits + idBits + moreBits + orderBits + NetConnection::kMessageSizeBits + size * 8;
            }

            /** @brief @p size 바이트 신뢰 메시지가 나뉘는 조각 수입니다(빈 메시지도 조각 하나). 조각 하나가 신뢰 ID 하나다. */
            static int32 computeFragmentCount( int32 size ) { return MathUtil::max( 1, ( size + NetConnection::kMaxSingleMessageSize - 1 ) / NetConnection::kMaxSingleMessageSize ); }
        };
    } // namespace

    NetConnection::NetConnection()
        : _sentPackets{}
        , _receivedPackets{}
        , _outgoingReliable{}
        , _incomingReliable{}
        , _arrIncoming{}
        , _listOutgoingSequenced{}
        , _listOutgoingUnreliable{}
        , _listHeldUnreliable{}
        , _listParsedScratch{}
        , _listSequencedReceive{}
        , _listReliableAssembly{}
        , _listSpareBuffer{}
        , _listDeliveryNotification{}
        , _stats{}
        , _lastStatsTime{}
        , _lastAckRequestTime{ MonotonicNanoseconds::min() }
        , _orderedSentCount{ 0 }
        , _orderedReceivedCount{ 0 }
        , _flowToken{ 0 }
        , _heldByteCount{ 0 }
        , _bFlowIdentity{ SW_FALSE }
        , _flowLocalRole{ NetPeerRole::Client }
        , _nextPacketSequence{ 0 }
        , _nextReliableSendID{ 0 }
        , _oldestUnackedReliableID{ 0 }
        , _nextReliableReceiveID{ 0 }
        , _heldReleaseReliableID{ 0 }
        , _barrierEndID{}
        , _bAckPending{ SW_FALSE }
        , _bDiscardingAssembly{ SW_FALSE }
        , _bUnreliableFirst{ SW_FALSE }
        , _bReceiveOverflowed{ SW_FALSE }
    {
    }

    void NetConnection::reset()
    {
        _sentPackets.reset();
        _receivedPackets.reset();
        // 링의 `reset` 은 키만 잊고 칸의 버퍼를 남긴다 — 확인 · 전달되지 않은 평문까지 지우도록 새 링으로 바꾼다(드문 길이라 할당을 아끼지 않는다).
        _outgoingReliable = decltype( _outgoingReliable ){};
        _incomingReliable = decltype( _incomingReliable ){};
        for ( IncomingQueue& queue : _arrIncoming )
        {
            queue._listMessage.clear();
            queue._byteCount = 0;
        }
        _listOutgoingSequenced.clear();
        _listOutgoingUnreliable.clear();
        _listHeldUnreliable.clear(); // `SecretBuffer` 가 사라지며 지운다
        _heldByteCount = 0;
        _listSequencedReceive.clear();
        _listSequencedSend.clear();
        _listReliableAssembly.secureZero(); // 끊긴 연결의 반쪽 메시지가 같은 슬롯의 새 연결 메시지 앞에 붙지 않게 한다.
        _listDeliveryNotification.clear();  // 끊긴 연결의 판정은 내지 않는다 — 처리기는 연결 닫힘(`onConnectionClosed`)으로 그 연결의 상태를 지운다.
        _stats                   = NetConnectionStats{};
        _lastStatsTime           = MonotonicNanoseconds{};
        _lastAckRequestTime      = MonotonicNanoseconds::min();
        _orderedSentCount        = 0;
        _orderedReceivedCount    = 0;
        _flowToken               = 0; // 끊긴 연결의 신원으로 새 연결의 흐름을 찍지 않는다
        _bFlowIdentity           = SW_FALSE;
        _flowLocalRole           = NetPeerRole::Client;
        _nextPacketSequence      = 0;
        _nextReliableSendID      = 0;
        _oldestUnackedReliableID = 0;
        _nextReliableReceiveID   = 0;
        _heldReleaseReliableID   = 0;
        _barrierEndID.reset();
        _bAckPending         = SW_FALSE;
        _bDiscardingAssembly = SW_FALSE;
        _bUnreliableFirst    = SW_FALSE;
        _bReceiveOverflowed  = SW_FALSE;
    }

    int32 NetConnection::getPendingReliableCount() const
    {
        return NetSequence::computeDifference( _nextReliableSendID, _oldestUnackedReliableID );
    }

    bool NetConnection::isReliableWindowFull( int32 size ) const
    {
        return getPendingReliableCount() + NetConnectionInternal::computeFragmentCount( size ) > kReliableWindow - 1;
    }

    bool NetConnection::isReliableBulkWindowFull( int32 size ) const
    {
        return getPendingReliableCount() + NetConnectionInternal::computeFragmentCount( size ) > kReliableBulkWindow;
    }

    bool NetConnection::sendMessage( NetChannelType channel, const uint8* pData, int32 size, NetReliableOrder order )
    {
        const bool bInvalidMessage = size < 0 || ( size > 0 && pData == nullptr ) || channel == NetChannelType::Count;
        const bool bReliable       = channel == NetChannelType::ReliableOrdered || channel == NetChannelType::ReliableUnordered;
        const bool bInvalidOrder   = ( order == NetReliableOrder::AfterReliable && channel != NetChannelType::Unreliable ) || ( order == NetReliableOrder::Barrier && bReliable == false );
        if ( bInvalidMessage || bInvalidOrder )
            return false;
        if ( reportOversizeMessage( channel, size ) )
            return false;
        switch ( channel )
        {
            case NetChannelType::ReliableOrdered:
            case NetChannelType::ReliableUnordered:
            {
                if ( queueReliable( channel, pData, size ) == false )
                    return false;
                if ( order == NetReliableOrder::Barrier )
                    _barrierEndID = _nextReliableSendID;
                return true;
            }
            case NetChannelType::UnreliableSequenced:
            {
                // 흐름은 메시지 첫 바이트(종류)마다 따로 둔다. 같은 종류의 아직 나가지 않은 옛 메시지만 새 메시지로 바꾸고, 다른 종류는 서로 지우지 않는다.
                // 바꿀 때는 옛 버퍼에 덮어 써서, 틱마다 같은 종류를 보내는 흐름이 메시지마다 할당하지 않게 한다.
                const bool bEmpty = size == 0;
                for ( SecretBuffer& pending : _listOutgoingSequenced )
                {
                    const bool bSameStream = pending.empty() == bEmpty && ( bEmpty || pending.data()[0] == pData[0] );
                    if ( bSameStream )
                    {
                        pending.assign( pData, static_cast<size_t>( size ) );
                        return true;
                    }
                }
                _listOutgoingSequenced.emplace_back().assign( pData, static_cast<size_t>( size ) );
                return true;
            }
            case NetChannelType::Unreliable:
            {
                QueuedUnreliable& queued = _listOutgoingUnreliable.emplace_back();
                queued._buffer           = allocateBuffer();
                queued._buffer.assign( pData, static_cast<size_t>( size ) );
                if ( order == NetReliableOrder::AfterReliable )
                    queued._afterReliableID = _barrierEndID;
                return true;
            }
            case NetChannelType::Count:
            {
                break;
            }
        }
        return false;
    }

    bool NetConnection::sendNotifiedMessage( const uint8* pData, int32 size, uint32 tag, NetReliableOrder order )
    {
        const bool bInvalidMessage = pData == nullptr || size < 1 || size > kMaxSingleMessageSize;
        if ( bInvalidMessage )
        {
            // 부른 쪽의 실수다. 판정이 나지 않는 메시지를 받아 두면 기다리는 쪽이 영영 모른다.
            SW_LOG_ERROR_ID( "Net.NotifiedMessageSize", "NetConnection: a notified message must be 1..%# bytes (got %#) - not sent", kMaxSingleMessageSize, size );
            return false;
        }
        QueuedUnreliable& queued = _listOutgoingUnreliable.emplace_back();
        queued._buffer           = allocateBuffer();
        queued._buffer.assign( pData, static_cast<size_t>( size ) );
        queued._notificationTag = tag;
        queued._bNotified       = SW_TRUE;
        if ( order == NetReliableOrder::AfterReliable )
            queued._afterReliableID = _barrierEndID;
        return true;
    }

    void NetConnection::pollDeliveryNotifications( vector<NetDeliveryNotification>& inoutListNotification )
    {
        inoutListNotification.insert( inoutListNotification.end(), _listDeliveryNotification.begin(), _listDeliveryNotification.end() );
        _listDeliveryNotification.clear();
    }

    void NetConnection::completeNotifications( SentPacket& sent, NetDeliveryResult result )
    {
        if ( sent._bNotificationCompleted == SW_TRUE )
            return;
        sent._bNotificationCompleted = SW_TRUE;
        for ( int32 index = 0; index < sent._notifiedCount; ++index )
        {
            _listDeliveryNotification.push_back( NetDeliveryNotification{ sent._arrNotifiedTag[index], constant::invalid_index::kInt32, sent._arrNotifiedType[index], result } );
        }
    }

    int32 NetConnection::getMaxMessageSize( NetChannelType channel )
    {
        return channel == NetChannelType::ReliableOrdered ? kMaxReliableMessageSize : kMaxSingleMessageSize;
    }

    bool NetConnection::reportOversizeMessage( NetChannelType channel, int32 size )
    {
        if ( size <= getMaxMessageSize( channel ) )
            return false;
        SW_LOG_ERROR_ID( "Net.MessageTooLarge", "NetConnection: a %# byte message exceeds the %# byte limit of channel %# - not sent", size, getMaxMessageSize( channel ),
                         static_cast<int32>( channel ) );
        return true;
    }

    bool NetConnection::queueReliable( NetChannelType channel, const uint8* pData, int32 size )
    {
        // 조각 하나가 신뢰 ID 하나다. 재전송과 확인도 조각마다 한다. 창이 메시지 전체를 받을 수 없으면 조각을 하나도 넣지 않는다.
        // 신뢰 순서 없음은 조각나지 않는다(`getMaxMessageSize` 가 이미 1KB 로 막았다). 조각은 연속으로 ID를 받으므로 사이에 다른 메시지가 끼지 않는다.
        const int32 fragmentCount = NetConnectionInternal::computeFragmentCount( size );
        if ( isReliableWindowFull( size ) )
            return false; // 상대가 확인하지 않아 막힌 상태다(엔드포인트가 닫거나, `NetSendMode::Type::FailOnFull` 로 보낸 쪽이 보내는 속도를 줄인다).
        for ( int32 fragment = 0; fragment < fragmentCount; ++fragment )
        {
            const int32       offset   = fragment * kMaxSingleMessageSize;
            const int32       length   = MathUtil::min( kMaxSingleMessageSize, size - offset );
            OutgoingReliable* pMessage = _outgoingReliable.insert( _nextReliableSendID );
            pMessage->_buffer.assign( pData + offset, static_cast<size_t>( length ) );
            pMessage->_lastSentTime = MonotonicNanoseconds::min();
            pMessage->_bMore        = fragment + 1 < fragmentCount ? SW_TRUE : SW_FALSE;
            pMessage->_channel      = channel;
            ++_nextReliableSendID;
        }
        if ( channel == NetChannelType::ReliableOrdered )
        {
            recordFlow( channel, _orderedSentCount, pData, static_cast<size_t>( size ), NetFlowDirection::Send );
            ++_orderedSentCount;
        }
        return true;
    }

    void NetConnection::setFlowIdentity( uint64 connectionToken, NetPeerRole localRole )
    {
        _flowToken     = connectionToken;
        _bFlowIdentity = SW_TRUE;
        _flowLocalRole = localRole;
    }

    void NetConnection::recordFlow( [[maybe_unused]] NetChannelType channel, [[maybe_unused]] uint64 wireIndex, [[maybe_unused]] const uint8* pData, [[maybe_unused]] size_t size, [[maybe_unused]] NetFlowDirection direction ) const
    {
#if !defined( SW_SHIPPING )
        if ( _bFlowIdentity == SW_FALSE )
            return;
        // 보낸 쪽은 보낼 때 이쪽, 받을 때 상대다.
        const NetPeerRole sender = direction == NetFlowDirection::Send ? _flowLocalRole : ( _flowLocalRole == NetPeerRole::Server ? NetPeerRole::Client : NetPeerRole::Server );
        const uint8       type   = ( pData != nullptr && size > 0 ) ? pData[0] : static_cast<uint8>( 0 );
        NetFlowLog::record( NetFlowLog::makeFlowID( _flowToken, sender, channel, wireIndex ), type, direction );
#endif
    }

    bool NetConnection::receiveMessage( NetChannelType channel, SecretBuffer& outBuffer )
    {
        outBuffer.secureZero(); // 용량은 남는다 — 같은 버퍼로 계속 꺼내면 할당이 없다
        return receiveMessageAppend( channel, outBuffer );
    }

    bool NetConnection::receiveMessageAppend( NetChannelType channel, SecretBuffer& inoutBytes )
    {
        const int32 channelIndex       = static_cast<int32>( channel );
        const bool  bNoIncomingMessage = channelIndex < 0 || channelIndex >= static_cast<int32>( NetChannelType::Count ) || _arrIncoming[channel]._listMessage.empty();
        if ( bNoIncomingMessage )
            return false;
        IncomingQueue&      queue   = _arrIncoming[channel];
        const SecretBuffer& message = queue._listMessage.front();
        inoutBytes.append( message.data(), message.size() );
        if ( channel == NetChannelType::ReliableOrdered )
        {
            recordFlow( channel, _orderedReceivedCount, message.data(), message.size(), NetFlowDirection::Receive );
            ++_orderedReceivedCount;
        }
        popIncoming( queue );
        return true;
    }

    void NetConnection::popIncoming( IncomingQueue& queue )
    {
        SecretBuffer& message = queue._listMessage.front();
        queue._byteCount -= static_cast<int32>( message.size() ) + kIncomingMessageOverheadBytes;
        freeBuffer( message );
        queue._listMessage.pop_front();
    }

    void NetConnection::pushIncoming( NetChannelType channel, SecretBuffer& buffer )
    {
        IncomingQueue& queue = _arrIncoming[channel];
        const int32    bytes = static_cast<int32>( buffer.size() ) + kIncomingMessageOverheadBytes;
        // 비신뢰 메시지는 잃어도 되는 것이라 가장 오래된 것부터 버린다 — 앱이 멈춘 동안(백그라운드) 쌓인 옛 스냅숏 때문에 연결을 끊지 않는다(OS 의 UDP 수신 버퍼도 차면 버린다).
        if ( NetProtocol::isReliable( channel ) == false )
        {
            while ( queue._listMessage.empty() == false && queue._byteCount + bytes > kMaxPendingReceiveBytes )
            {
                popIncoming( queue );
            }
        }
        if ( queue._byteCount + bytes > kMaxPendingReceiveBytes )
        {
            // 신뢰 메시지다. 게임이 꺼내는 속도보다 상대가 빨리 넣는다(느린 틱이거나 홍수). UDP 는 상대를 멈출 수 없으므로 엔드포인트가 끊는다.
            if ( _bReceiveOverflowed == SW_FALSE )
                SW_LOG_WARNING_ID( "Net.ReceiveOverflow", "NetConnection: the receive queue of channel %# exceeds %# bytes - dropping the connection", static_cast<int32>( channel ), kMaxPendingReceiveBytes );
            _bReceiveOverflowed = SW_TRUE;
            freeBuffer( buffer );
            return;
        }
        queue._byteCount += bytes;
        queue._listMessage.push_back( std::move( buffer ) ); // 옮긴 쪽은 빈다(`SecretBuffer` 의 옮기기)
    }

    SecretBuffer NetConnection::allocateBuffer()
    {
        if ( _listSpareBuffer.empty() )
            return SecretBuffer{};
        SecretBuffer buffer = std::move( _listSpareBuffer.back() );
        _listSpareBuffer.pop_back();
        return buffer;
    }

    void NetConnection::freeBuffer( SecretBuffer& buffer )
    {
        const size_t capacity    = buffer.capacity();
        const bool   bReusable   = 0 < capacity && capacity <= static_cast<size_t>( kMaxSingleMessageSize );
        const bool   bRoomInList = _listSpareBuffer.size() < static_cast<size_t>( kMaxSpareBuffers );
        buffer.secureZero();
        if ( bReusable && bRoomInList )
            _listSpareBuffer.push_back( std::move( buffer ) );
        buffer = SecretBuffer{}; // 다시 쓰지 않는 블록(모은 큰 메시지)은 지운 채 놓는다
    }

    Duration NetConnection::computeResendDelay() const
    {
        // RTT 통계는 초(실수)라 초로 셈한 뒤 한 번 바꾼다.
        const float64 jitterMargin = MathUtil::max( kResendMargin.toSeconds(), kRttVarianceMultiplier * static_cast<float64>( _stats._rttVariance ) );
        return MathUtil::max( kMinResendDelay, Duration::fromSeconds( static_cast<float64>( _stats._rtt ) + jitterMargin ) );
    }

    bool NetConnection::isReliableDue( const OutgoingReliable& message, MonotonicNanoseconds time, Duration resendDelay ) const
    {
        const Duration messageDelay = resendDelay * ( int64{ 1 } << message._backoffShift );
        return message._lastSentTime == MonotonicNanoseconds::min() || message._bResendNow != SW_FALSE || time - message._lastSentTime >= messageDelay;
    }

    bool NetConnection::hasDataToSend( MonotonicNanoseconds time ) const
    {
        const bool bHasImmediateSendData = _bAckPending || _listOutgoingSequenced.empty() == false || _listOutgoingUnreliable.empty() == false;
        if ( bHasImmediateSendData )
            return true;
        const Duration resendDelay = computeResendDelay();
        for ( uint16 messageID = _oldestUnackedReliableID; messageID != _nextReliableSendID; ++messageID )
        {
            const OutgoingReliable* pMessage = _outgoingReliable.find( messageID );
            if ( pMessage != nullptr && isReliableDue( *pMessage, time, resendDelay ) )
                return true;
        }
        return false;
    }

    uint32 NetConnection::computeAckBits( uint16 ack ) const
    {
        uint32 ackBits = 0;
        for ( int32 bitIndex = 0; bitIndex < NetConnectionInternal::kAckBitCount; ++bitIndex )
        {
            if ( _receivedPackets.contains( static_cast<uint16>( ack - 1 - bitIndex ) ) )
                ackBits |= 1u << bitIndex;
        }
        return ackBits;
    }

    bool NetConnection::PacketBody::tryWriteMessage( NetChannelType channel, uint16 messageID, const SecretBuffer& buffer, bool bMore, optional<uint16> afterReliableID )
    {
        const int32 bits = 1 + NetConnectionInternal::computeMessageBits( channel, static_cast<int32>( buffer.size() ), afterReliableID.has_value() );
        if ( _usedBits + bits > _budgetBits || _written >= NetConnectionInternal::kMessageCountMax )
            return false;
        BitWriter& writer = *_pWriter;
        writer.writeBool( true );
        writer.writeBits( static_cast<uint32>( channel ), NetConnectionInternal::kChannelBits );
        if ( channel != NetChannelType::Unreliable )
            writer.writeBits( messageID, NetConnectionInternal::kReliableIDBits );
        if ( channel == NetChannelType::ReliableOrdered )
            writer.writeBool( bMore );
        if ( channel == NetChannelType::Unreliable )
        {
            writer.writeBool( afterReliableID.has_value() );
            if ( afterReliableID.has_value() )
                writer.writeBits( *afterReliableID, NetConnectionInternal::kReliableIDBits );
        }
        writer.writeBits( static_cast<uint32>( buffer.size() ), kMessageSizeBits );
        if ( buffer.empty() == false )
            writer.writeBytes( buffer.data(), static_cast<int32>( buffer.size() ) );
        _usedBits += bits;
        ++_written;
        return true;
    }

    void NetConnection::expireQueuedUnreliable( MonotonicNanoseconds time, Duration maxAge )
    {
        // 포화가 풀릴 때 옛 비신뢰가 몰려 나가지 않게 한다.
        for ( auto queuedIt = _listOutgoingUnreliable.rbegin(); queuedIt != _listOutgoingUnreliable.rend() && queuedIt->_queuedTime == MonotonicNanoseconds::min(); ++queuedIt )
        {
            queuedIt->_queuedTime = time; // 새 메시지는 뒤에 붙으므로 뒤에서부터 아직 적지 않은 것만 본다
        }
        while ( true )
        {
            const bool bOldestUnreliableExpired = _listOutgoingUnreliable.empty() == false && time - _listOutgoingUnreliable.front()._queuedTime > maxAge;
            if ( bOldestUnreliableExpired == false )
                break;
            QueuedUnreliable& expired = _listOutgoingUnreliable.front();
            if ( expired._bNotified == SW_TRUE )
                _listDeliveryNotification.push_back( NetDeliveryNotification{ expired._notificationTag, constant::invalid_index::kInt32, expired._buffer.data()[0], NetDeliveryResult::Lost } ); // 싣지도 못했다
            freeBuffer( expired._buffer );
            _listOutgoingUnreliable.pop_front();
            ++_stats._expiredUnreliableCount;
        }
    }

    void NetConnection::writeReliableMessages( PacketBody& body )
    {
        SentPacket& sent = *body._pSent;
        for ( uint16 messageID = _oldestUnackedReliableID; messageID != _nextReliableSendID; ++messageID )
        {
            OutgoingReliable* pMessage = _outgoingReliable.find( messageID );
            if ( pMessage == nullptr || isReliableDue( *pMessage, body._time, body._resendDelay ) == false )
                continue;
            if ( sent._reliableCount >= kMaxReliablePerPacket )
                break;
            if ( body.tryWriteMessage( pMessage->_channel, messageID, pMessage->_buffer, pMessage->_bMore != SW_FALSE ) == false )
                break;
            if ( pMessage->_lastSentTime == MonotonicNanoseconds::min() )
                pMessage->_firstSentTime = body._time;
            if ( pMessage->_lastSentTime != MonotonicNanoseconds::min() )
            {
                ++_stats._resentMessageCount;
                // 시한이 지나 다시 싣는 것이면 다음 시한을 두 배로 — 잃은 것을 안 빠른 재전송(`_bResendNow`)은 막힘의 표지가 아니라 늘리지 않는다.
                if ( pMessage->_bResendNow == SW_FALSE && pMessage->_backoffShift < kMaxResendBackoffShift )
                    ++pMessage->_backoffShift;
            }
            else if ( pMessage->_channel == NetChannelType::ReliableUnordered )
            {
                recordFlow( pMessage->_channel, messageID, pMessage->_buffer.data(), pMessage->_buffer.size(), NetFlowDirection::Send ); // 재전송은 같은 메시지라 처음만 찍는다
            }
            pMessage->_lastSentTime                    = body._time;
            pMessage->_bResendNow                      = SW_FALSE;
            sent._arrReliableID[sent._reliableCount++] = messageID;
        }
    }

    NetConnection::SequencedStream& NetConnection::getOrCreateSequencedStream( vector<SequencedStream>& listStream, uint8 type )
    {
        if ( SequencedStream* pStream = VectorUtil::findBy<&SequencedStream::_type>( listStream, type ) )
            return *pStream;
        return listStream.emplace_back( SequencedStream{ 0, type } );
    }

    void NetConnection::writeSequencedMessages( PacketBody& body )
    {
        // 쌓을 때 같은 종류의 옛것은 이미 새것으로 바뀌었다.
        size_t sequencedWritten = 0;
        while ( sequencedWritten < _listOutgoingSequenced.size() )
        {
            const SecretBuffer& pending = _listOutgoingSequenced[sequencedWritten];
            SequencedStream&    stream  = getOrCreateSequencedStream( _listSequencedSend, pending.empty() ? static_cast<uint8>( 0 ) : pending.data()[0] );
            const uint16        id      = static_cast<uint16>( stream._lastID + 1 );
            if ( body.tryWriteMessage( NetChannelType::UnreliableSequenced, id, pending, false ) == false )
                break;
            recordFlow( NetChannelType::UnreliableSequenced, NetConnectionInternal::makeWirePosition( body._sequence, body._written - 1 ), pending.data(), pending.size(), NetFlowDirection::Send );
            stream._lastID = id;
            ++sequencedWritten;
        }
        _listOutgoingSequenced.erase( _listOutgoingSequenced.begin(), _listOutgoingSequenced.begin() + static_cast<std::ptrdiff_t>( sequencedWritten ) );
    }

    void NetConnection::writeUnreliableMessages( PacketBody& body )
    {
        SentPacket& sent = *body._pSent;
        while ( _listOutgoingUnreliable.empty() == false )
        {
            QueuedUnreliable& front                 = _listOutgoingUnreliable.front();
            const bool        bNotificationSlotFull = front._bNotified == SW_TRUE && sent._notifiedCount >= kMaxNotifiedPerPacket;
            if ( bNotificationSlotFull )
                break; // 순서를 지키려고 뒤의 메시지도 다음 패킷으로 미룬다
            // 앞선 신뢰 메시지가 모두 확인됐으면 상대는 이미 받았다 — 순서를 싣지 않는다.
            optional<uint16> afterReliableID;
            if ( front._afterReliableID.has_value() && NetSequence::isGreater( *front._afterReliableID, _oldestUnackedReliableID ) )
                afterReliableID = front._afterReliableID;
            if ( body.tryWriteMessage( NetChannelType::Unreliable, 0, front._buffer, false, afterReliableID ) == false )
                break;
            recordFlow( NetChannelType::Unreliable, NetConnectionInternal::makeWirePosition( body._sequence, body._written - 1 ), front._buffer.data(), front._buffer.size(),
                        NetFlowDirection::Send );
            if ( front._bNotified == SW_TRUE )
            {
                sent._arrNotifiedTag[sent._notifiedCount]  = front._notificationTag;
                sent._arrNotifiedType[sent._notifiedCount] = front._buffer.data()[0];
                ++sent._notifiedCount;
            }
            freeBuffer( front._buffer );
            _listOutgoingUnreliable.pop_front();
        }
    }

    void NetConnection::writePacket( MonotonicNanoseconds time, BitWriter& writer, int32 maxBytes, Duration ackRequestInterval, Duration maxUnreliableAge )
    {
        expireQueuedUnreliable( time, maxUnreliableAge );
        const uint16 sequence = _nextPacketSequence++;
        const uint16 ack      = _receivedPackets.hasNewest() ? _receivedPackets.getNewest() : static_cast<uint16>( 0xFFFF );
        writer.writeBits( sequence, BitMath::kUint16Bits );
        writer.writeBits( ack, BitMath::kUint16Bits );
        writer.writeBits( _receivedPackets.hasNewest() ? computeAckBits( ack ) : 0u, BitMath::kUint32Bits );
        const bool bReplyOnly = _bAckPending != SW_FALSE;
        _bAckPending          = SW_FALSE;

        // 이 슬롯을 쓰던 옛 패킷(창 하나 앞)이 확인도 손실 판정도 없이 밀려나면 그 전달 통지는 잃은 것이다.
        SentPacket* pEvicted = _sentPackets.find( static_cast<uint16>( sequence - kPacketWindow ) );
        if ( pEvicted != nullptr )
            completeNotifications( *pEvicted, NetDeliveryResult::Lost );
        SentPacket* pSent              = _sentPackets.insert( sequence );
        pSent->_time                   = time;
        pSent->_reliableCount          = 0;
        pSent->_notifiedCount          = 0;
        pSent->_bNotificationCompleted = SW_FALSE;

        // 메시지 수를 먼저 쓰지 않고, 메시지마다 "더 있다" 1비트를 앞에 둔다. 몇 개가 들어갈지는 쓰면서 정한다.
        PacketBody body;
        body._pWriter     = &writer;
        body._pSent       = pSent;
        body._time        = time;
        body._resendDelay = computeResendDelay();
        body._budgetBits  = maxBytes * 8 - writer.getBitCount() - 8;
        body._sequence    = sequence;
        // 조각(1KB)은 패킷을 거의 채운다. 앞 패킷이 순서만과 비신뢰 메시지를 남겼으면 이번에는 그쪽부터 싣고 번갈아 간다.
        // 그러면 큰 신뢰 전송 동안 스냅샷이 굶지 않고, 비신뢰가 많아도 신뢰가 굶지 않는다. 한 번 앞섰으면 다음은 신뢰부터 싣는다.
        const bool bUnreliableFirst = _bUnreliableFirst != SW_FALSE;
        if ( bUnreliableFirst == false )
            writeReliableMessages( body );
        writeSequencedMessages( body );
        writeUnreliableMessages( body );
        if ( bUnreliableFirst )
            writeReliableMessages( body );
        const bool bUnreliableLeft = _listOutgoingSequenced.empty() == false || _listOutgoingUnreliable.empty() == false;
        _bUnreliableFirst          = bUnreliableFirst == false && bUnreliableLeft ? SW_TRUE : SW_FALSE;
        writer.writeBool( false );
        // 확인만 담은 답은 확인을 요청하지 않는다(답에 답이 꼬리를 물지 않게). 다만 마지막 요청에서 유지 간격이 지났으면 답이라도 요청한다.
        const bool bAckRequested = body._written > 0 || bReplyOnly == false || time - _lastAckRequestTime >= ackRequestInterval;
        if ( bAckRequested )
            _lastAckRequestTime = time;
        writer.writeBool( bAckRequested );
        pSent->_bAckRequested = bAckRequested ? SW_TRUE : SW_FALSE;
        pSent->_byteCount     = writer.getByteCount();
        ++_stats._sentPacketCount;
        updateStats( time );
    }

    bool NetConnection::parseMessages( BitReader& reader )
    {
        // 메시지 버퍼는 다시 쓸 줄에서 받는다. 넘기지 않은 것(중복 · 깨진 패킷)은 다음 패킷이 줄로 돌린다.
        for ( ParsedMessage& parsed : _listParsedScratch )
        {
            freeBuffer( parsed._buffer );
        }
        _listParsedScratch.clear();
        while ( reader.readBool() )
        {
            ParsedMessage& message = _listParsedScratch.emplace_back();
            message._buffer        = allocateBuffer();
            message._channel       = static_cast<NetChannelType>( reader.readBits( NetConnectionInternal::kChannelBits ) );
            if ( message._channel >= NetChannelType::Count )
                return false; // 채널 슬롯 넷을 모두 쓰면 닿지 않는 분기다. 채널이 늘어도 깨진 값을 거르도록 남겨 둔다.
            message._id    = message._channel != NetChannelType::Unreliable ? static_cast<uint16>( reader.readBits( NetConnectionInternal::kReliableIDBits ) ) : static_cast<uint16>( 0 );
            message._bMore = message._channel == NetChannelType::ReliableOrdered && reader.readBool() ? SW_TRUE : SW_FALSE;
            message._afterReliableID.reset(); // 스크래치 칸은 다시 쓴다
            if ( message._channel == NetChannelType::Unreliable && reader.readBool() )
            {
                message._afterReliableID = static_cast<uint16>( reader.readBits( NetConnectionInternal::kReliableIDBits ) );
                // 보내는 쪽의 다음 신뢰 ID 는 이쪽 커서보다 창 하나를 넘게 앞서지 못한다 — 넘으면 깨진 것이다(영영 차지 않는 대기를 만들지 않는다).
                if ( NetSequence::computeDifference( *message._afterReliableID, _nextReliableReceiveID ) > kReliableWindow )
                    return false;
            }
            const int32 size = static_cast<int32>( reader.readBits( kMessageSizeBits ) );
            if ( size > kMaxSingleMessageSize )
                return false;
            uint8* const pBody = message._buffer.appendForWrite( static_cast<size_t>( size ) ); // 받은 줄의 버퍼는 지운 빈 것이다
            if ( size > 0 && reader.readBytes( pBody, size ) == false )
                return false;
            if ( reader.hasFailed() )
                return false;
        }
        return true;
    }

    void NetConnection::dispatchParsedMessage( ParsedMessage& message, uint16 sequence, uint32 position )
    {
        switch ( message._channel )
        {
            case NetChannelType::ReliableOrdered:
            case NetChannelType::ReliableUnordered:
            {
                // 이미 넘긴 것과 창 밖의 것은 버린다. 신뢰 순서는 슬롯에 두었다가 순서대로 넘기고(`deliverReliable`), 신뢰 순서 없음은 앞의 신뢰 메시지를
                // 기다리지 않고 받는 대로 넘기되 슬롯에 "넘겼다" 표시만 남겨 순서 커서가 지나가게 하고 늦게 온 중복을 거른다.
                const int32 ahead                           = NetSequence::computeDifference( message._id, _nextReliableReceiveID );
                const bool  bReliableOutOfWindowOrDuplicate = ahead < 0 || ahead >= kReliableWindow || _incomingReliable.contains( message._id );
                if ( bReliableOutOfWindowOrDuplicate )
                    return;
                IncomingReliable* pIncoming = _incomingReliable.insert( message._id );
                if ( pIncoming == nullptr )
                    return;
                if ( message._channel == NetChannelType::ReliableUnordered )
                {
                    recordFlow( message._channel, message._id, message._buffer.data(), message._buffer.size(), NetFlowDirection::Receive );
                    pIncoming->_bDelivered = SW_TRUE;
                    pushIncoming( NetChannelType::ReliableUnordered, message._buffer );
                    return;
                }
                pIncoming->_buffer.swap( message._buffer ); // 슬롯의 옛 용량은 받은 메시지 쪽으로 가 다음 패킷이 재사용 목록에 돌려 놓는다
                pIncoming->_bMore = message._bMore;
                return;
            }
            case NetChannelType::UnreliableSequenced:
            {
                // 번호는 종류(흐름)마다 따로 센다. 종류마다 마지막 번호와 비교해 늦게 온 같은 종류의 옛 메시지만 버린다.
                const uint8      type    = message._buffer.empty() ? static_cast<uint8>( 0 ) : message._buffer.data()[0];
                SequencedStream* pStream = VectorUtil::findBy<&SequencedStream::_type>( _listSequencedReceive, type );
                if ( pStream != nullptr && NetSequence::isGreater( message._id, pStream->_lastID ) == false )
                    return; // 늦게 온 옛 메시지.
                if ( pStream == nullptr )
                    pStream = &_listSequencedReceive.emplace_back( SequencedStream{ message._id, type } ); // 처음 본 종류 — 어떤 번호든 받는다
                pStream->_lastID = message._id;
                recordFlow( message._channel, NetConnectionInternal::makeWirePosition( sequence, static_cast<int32>( position ) ), message._buffer.data(), message._buffer.size(), NetFlowDirection::Receive );
                pushIncoming( NetChannelType::UnreliableSequenced, message._buffer );
                return;
            }
            case NetChannelType::Unreliable:
            {
                recordFlow( message._channel, NetConnectionInternal::makeWirePosition( sequence, static_cast<int32>( position ) ), message._buffer.data(), message._buffer.size(), NetFlowDirection::Receive );
                if ( message._afterReliableID.has_value() && NetSequence::computeDifference( *message._afterReliableID, _nextReliableReceiveID ) > 0 )
                {
                    // 패킷은 확인되므로 버리면 보낸 쪽이 전달로 안다 — 넘치면 신뢰 큐처럼 끊는다.
                    const int32 bytes = static_cast<int32>( message._buffer.size() ) + kIncomingMessageOverheadBytes;
                    if ( _heldByteCount + bytes > kMaxPendingReceiveBytes )
                    {
                        if ( _bReceiveOverflowed == SW_FALSE )
                            SW_LOG_WARNING_ID( "Net.HeldUnreliableOverflow", "NetConnection: unreliable messages waiting for reliable ones exceed %# bytes - dropping the connection", kMaxPendingReceiveBytes );
                        _bReceiveOverflowed = SW_TRUE;
                        return;
                    }
                    _heldByteCount += bytes;
                    _listHeldUnreliable.push_back( HeldUnreliable{ std::move( message._buffer ), *message._afterReliableID } );
                    return;
                }
                pushIncoming( NetChannelType::Unreliable, message._buffer );
                return;
            }
            case NetChannelType::Count:
            {
                return;
            }
        }
    }

    bool NetConnection::readPacket( MonotonicNanoseconds time, BitReader& reader )
    {
        const uint16 sequence = static_cast<uint16>( reader.readBits( BitMath::kUint16Bits ) );
        const uint16 ack      = static_cast<uint16>( reader.readBits( BitMath::kUint16Bits ) );
        const uint32 ackBits  = reader.readBits( BitMath::kUint32Bits );
        if ( reader.hasFailed() )
            return false;
        if ( _receivedPackets.contains( sequence ) || _receivedPackets.isStale( sequence ) )
            return false; // 중복이거나 너무 오래된 패킷.

        // 메시지를 먼저 모두 읽어서 깨진 패킷이면 아무것도 넣지 않는다. 시퀀스도 본문을 다 읽은 뒤에 기록한다.
        // 깨진 패킷을 확인해 버리면 보낸 쪽이 그 안의 신뢰 메시지를 전달된 것으로 알고 지운다.
        if ( parseMessages( reader ) == false )
            return false;
        const bool bAckRequested = reader.readBool();
        if ( reader.hasFailed() )
            return false;

        ReceivedPacket* pReceived = _receivedPackets.insert( sequence );
        pReceived->_time          = time;
        pReceived->_byteCount     = ( reader.getBitPosition() + 7 ) / 8;
        ++_stats._receivedPacketCount;
        if ( bAckRequested )
            _bAckPending = SW_TRUE;
        processAcks( time, ack, ackBits );

        for ( size_t position = 0; position < _listParsedScratch.size(); ++position )
        {
            dispatchParsedMessage( _listParsedScratch[position], sequence, static_cast<uint32>( position ) );
        }
        for ( IncomingReliable* pIncoming = _incomingReliable.find( _nextReliableReceiveID ); pIncoming != nullptr;
              pIncoming                   = _incomingReliable.find( _nextReliableReceiveID ) )
        {
            deliverReliable( *pIncoming );
            pIncoming->_buffer.secureZero(); // 모은 조각의 평문을 칸이 다시 쓰일 때까지 들고 있지 않는다(넘긴 버퍼는 이미 비었다)
            _incomingReliable.remove( _nextReliableReceiveID );
            ++_nextReliableReceiveID;
        }
        releaseHeldUnreliable();
        updateStats( time );
        return true;
    }

    void NetConnection::releaseHeldUnreliable()
    {
        // 넘길 수 있는지는 받기 커서(`_nextReliableReceiveID`)만 정한다. 지난 패킷 뒤로 커서가 그대로면 남은 것도 새로 붙든 것도 모두 아직 기다린다.
        // 패킷마다 목록을 훑으면, 오지 않을 신뢰 메시지를 기다리는 비신뢰를 상한(3 만여 개)까지 쌓은 상대가 패킷 하나마다 그 전체를 훑게 만든다.
        // 커서는 붙든 메시지가 기다리는 번호에 신뢰 창(`kReliableWindow`) 걸음 안에 닿으므로, 메시지 하나가 훑이는 횟수는 창 크기를 넘지 않는다.
        const bool bCursorMoved = _heldReleaseReliableID != _nextReliableReceiveID;
        _heldReleaseReliableID  = _nextReliableReceiveID;
        if ( bCursorMoved == false || _listHeldUnreliable.empty() )
            return;
        size_t keptCount = 0;
        for ( size_t index = 0; index < _listHeldUnreliable.size(); ++index )
        {
            HeldUnreliable& held = _listHeldUnreliable[index];
            if ( NetSequence::computeDifference( held._afterReliableID, _nextReliableReceiveID ) > 0 )
            {
                if ( keptCount != index )
                    _listHeldUnreliable[keptCount] = std::move( held );
                ++keptCount;
                continue;
            }
            _heldByteCount -= static_cast<int32>( held._buffer.size() ) + kIncomingMessageOverheadBytes;
            pushIncoming( NetChannelType::Unreliable, held._buffer );
        }
        _listHeldUnreliable.erase( _listHeldUnreliable.begin() + static_cast<std::ptrdiff_t>( keptCount ), _listHeldUnreliable.end() );
    }

    bool NetConnection::hasReliableSendTimedOut( MonotonicNanoseconds time, Duration timeout ) const
    {
        const OutgoingReliable* pOldest = _outgoingReliable.find( _oldestUnackedReliableID );
        return pOldest != nullptr && pOldest->_lastSentTime != MonotonicNanoseconds::min() && time - pOldest->_firstSentTime >= timeout;
    }

    void NetConnection::shiftReliableSendClock( Duration stalled )
    {
        for ( uint16 messageID = _oldestUnackedReliableID; messageID != _nextReliableSendID; ++messageID )
        {
            OutgoingReliable* pMessage = _outgoingReliable.find( messageID );
            if ( pMessage != nullptr && pMessage->_lastSentTime != MonotonicNanoseconds::min() )
                pMessage->_firstSentTime += stalled;
        }
    }

    void NetConnection::deliverReliable( IncomingReliable& incoming )
    {
        if ( incoming._bDelivered != SW_FALSE )
        {
            // 신뢰 순서 없음은 받을 때 이미 넘겼으므로 커서만 지나간다. 순서 메시지의 조각 사이에 끼어들었다면 상대가 규약을 어긴 것이다(보내는 쪽은 조각을 연속으로 둔다).
            if ( _listReliableAssembly.empty() == false && _bDiscardingAssembly == SW_FALSE )
            {
                SW_LOG_ERROR_ONCE_ID( "Net.UnorderedInsideFragments", "NetConnection: an unordered reliable message sits between the fragments of an ordered one - the peer breaks the protocol, dropping the ordered message" );
                _listReliableAssembly.secureZero();
                _bDiscardingAssembly = SW_TRUE;
            }
            return;
        }
        const bool bLast = incoming._bMore == SW_FALSE;
        // 조각이 하나뿐인 경우(대부분)는 모으지 않고 그대로 넘긴다.
        const bool bDeliverSingleFragment = bLast && _listReliableAssembly.empty() && _bDiscardingAssembly == SW_FALSE;
        if ( bDeliverSingleFragment )
        {
            pushIncoming( NetChannelType::ReliableOrdered, incoming._buffer );
            return;
        }
        if ( _bDiscardingAssembly == SW_FALSE )
        {
            if ( _listReliableAssembly.size() + incoming._buffer.size() > static_cast<size_t>( kMaxReliableMessageSize ) )
            {
                // 보내는 쪽은 상한을 넘겨 나누지 않으므로, 상한을 넘으면 상대가 규약을 어긴 것이다. 이 메시지는 마지막 조각까지 버려 받는 쪽 메모리를 지킨다.
                SW_LOG_ERROR_ONCE_ID( "Net.ReassemblyTooLarge", "NetConnection: a reliable message grew past %# bytes while reassembling - the peer breaks the protocol, dropping the message",
                                      kMaxReliableMessageSize );
                _listReliableAssembly.secureZero();
                _bDiscardingAssembly = SW_TRUE;
            }
            else
            {
                _listReliableAssembly.append( incoming._buffer.data(), incoming._buffer.size() );
            }
        }
        if ( bLast == false )
            return;
        if ( _bDiscardingAssembly == SW_FALSE )
            pushIncoming( NetChannelType::ReliableOrdered, _listReliableAssembly );
        _listReliableAssembly.secureZero(); // 옮겼으면 빈 버퍼다. 다음 메시지가 새로 할당한다.
        _bDiscardingAssembly = SW_FALSE;
    }

    void NetConnection::processAcks( MonotonicNanoseconds time, uint16 ack, uint32 ackBits )
    {
        for ( int32 bitIndex = NetConnectionInternal::kAckSelfBitIndex; bitIndex < NetConnectionInternal::kAckBitCount; ++bitIndex )
        {
            if ( bitIndex >= 0 && ( ( ackBits >> bitIndex ) & 1u ) == 0 )
                continue;
            const uint16 sequence = static_cast<uint16>( ack - 1 - bitIndex );
            SentPacket*  pSent    = _sentPackets.find( sequence );
            if ( pSent == nullptr || pSent->_bAcked )
                continue;
            pSent->_bAcked = SW_TRUE;
            ++_stats._ackedPacketCount;
            completeNotifications( *pSent, NetDeliveryResult::Delivered );
            // RTT 표본은 확인을 요청한 패킷이 가장 새 확인으로 돌아왔을 때만 잡는다. ack 비트로 늦게 확인된 패킷이나 답 패킷은 상대가 기다렸다가 보냈을 수 있기 때문이다.
            if ( bitIndex < 0 && pSent->_bAckRequested )
            {
                // RFC 6298 — 첫 표본은 RTTVAR = R / 2, 다음부터는 옛 SRTT 와의 차이로 RTTVAR 를 먼저 옮기고 SRTT 를 옮긴다.
                const float64 sample = ( time - pSent->_time ).toSeconds();
                if ( _stats._rtt <= 0.0f )
                {
                    _stats._rtt         = static_cast<float32>( sample );
                    _stats._rttVariance = static_cast<float32>( sample * 0.5 );
                }
                else
                {
                    const float64 sampleError = MathUtil::abs( static_cast<float64>( _stats._rtt ) - sample );
                    _stats._rttVariance       = NetConnectionInternal::smoothTowards( _stats._rttVariance, sampleError, NetConnectionInternal::kRttVarianceSmoothing );
                    _stats._rtt               = NetConnectionInternal::smoothTowards( _stats._rtt, sample, NetConnectionInternal::kRttSmoothing );
                }
            }
            for ( int32 index = 0; index < pSent->_reliableCount; ++index )
            {
                OutgoingReliable* pAcked = _outgoingReliable.find( pSent->_arrReliableID[index] );
                if ( pAcked == nullptr )
                    continue;
                pAcked->_buffer.secureZero(); // 확인된 평문을 칸이 다시 쓰일 때까지 들고 있지 않는다
                _outgoingReliable.remove( pSent->_arrReliableID[index] );
            }
        }
        detectLostPackets( ack );
        // 가장 오래된 미확인 신뢰 ID를 앞으로 옮긴다.
        while ( _oldestUnackedReliableID != _nextReliableSendID && _outgoingReliable.contains( _oldestUnackedReliableID ) == false )
        {
            ++_oldestUnackedReliableID;
        }
        if ( _barrierEndID.has_value() && NetSequence::isGreater( *_barrierEndID, _oldestUnackedReliableID ) == false )
            _barrierEndID.reset();
    }

    void NetConnection::detectLostPackets( uint16 ack )
    {
        // 확인된 가장 새 패킷보다 kFastResendGap 개를 넘게 앞서는데 확인이 없는 패킷은 잃은 것으로 본다(그 사이의 순서 바뀜은 기다린다). 확인 비트(32) 안만 본다.
        if ( _sentPackets.contains( ack ) == false || _sentPackets.find( ack )->_bAcked == SW_FALSE )
            return;
        for ( int32 offset = kFastResendGap; offset <= NetConnectionInternal::kAckBitCount + 1; ++offset )
        {
            SentPacket* pSent           = _sentPackets.find( static_cast<uint16>( ack - offset ) );
            const bool  bSkipSentPacket = pSent == nullptr || pSent->_bAcked != SW_FALSE || pSent->_bLossDetected != SW_FALSE;
            if ( bSkipSentPacket )
                continue;
            pSent->_bLossDetected = SW_TRUE;
            completeNotifications( *pSent, NetDeliveryResult::Lost );
            for ( int32 index = 0; index < pSent->_reliableCount; ++index )
            {
                OutgoingReliable* pMessage = _outgoingReliable.find( pSent->_arrReliableID[index] );
                if ( pMessage != nullptr && pMessage->_lastSentTime != MonotonicNanoseconds::min() )
                    pMessage->_bResendNow = SW_TRUE;
            }
        }
    }

    void NetConnection::updateStats( MonotonicNanoseconds time )
    {
        if ( time - _lastStatsTime < NetConnectionInternal::kStatsInterval )
            return;
        _lastStatsTime = time;
        // 손실은 RTT 두 배를 넘게 확인이 없는 패킷의 비율로 센다(최근 64패킷).
        const Duration lostAge   = MathUtil::max( NetConnectionInternal::kMinLostAge, Duration::fromSeconds( static_cast<float64>( _stats._rtt ) * 2.0 ) );
        int32          lostCount = 0;
        int32          sentCount = 0;
        for ( int32 offset = 1; offset <= NetConnectionInternal::kLossWindowPackets; ++offset )
        {
            const SentPacket* pSent                         = _sentPackets.find( static_cast<uint16>( _nextPacketSequence - offset ) );
            const bool        bPacketCountedAsLostCandidate = pSent != nullptr && pSent->_bAckRequested && time - pSent->_time >= lostAge;
            if ( bPacketCountedAsLostCandidate )
            {
                ++sentCount;
                lostCount += pSent->_bAcked ? 0 : 1;
            }
        }
        // 대역폭은 최근 1초의 패킷 전부로 센다(기록 링 크기만큼, 초당 256패킷까지). 패킷 수로 자르면 보내기 간격이 짧을 때 1초의 일부만 세게 된다.
        int32 sentBytes = 0;
        int32 recvBytes = 0;
        for ( int32 offset = 1; offset <= _sentPackets.getCapacity(); ++offset )
        {
            const SentPacket* pSent = _sentPackets.find( static_cast<uint16>( _nextPacketSequence - offset ) );
            if ( pSent != nullptr && time - pSent->_time < NetConnectionInternal::kBandwidthSpan )
                sentBytes += pSent->_byteCount;
        }
        for ( int32 offset = 0; offset < _receivedPackets.getCapacity() && _receivedPackets.hasNewest(); ++offset )
        {
            const ReceivedPacket* pReceived = _receivedPackets.find( static_cast<uint16>( _receivedPackets.getNewest() - offset ) );
            if ( pReceived != nullptr && time - pReceived->_time < NetConnectionInternal::kBandwidthSpan )
                recvBytes += pReceived->_byteCount;
        }
        if ( sentCount > 0 )
        {
            const float64 sample = static_cast<float64>( lostCount ) / static_cast<float64>( sentCount );
            _stats._packetLoss   = NetConnectionInternal::smoothTowards( _stats._packetLoss, sample, NetConnectionInternal::kLossSmoothing * NetConnectionInternal::kLossSampleBoost );
        }
        _stats._sentBandwidth     = static_cast<float32>( sentBytes ) * NetConnectionInternal::kBitsPerByte / NetConnectionInternal::kBitsPerKilobit;
        _stats._receivedBandwidth = static_cast<float32>( recvBytes ) * NetConnectionInternal::kBitsPerByte / NetConnectionInternal::kBitsPerKilobit;
    }
} // namespace sw
