#include "pch.h"

#include "Foundation/Network/Connection/NetEndpoint.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/EnumUtil.h"
#include "Core/Concurrency/Futex.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/SecretBuffer.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Math/MathUtil.h"
#include "Core/Process/Process.h"
#include "Core/Registry/DevOnlineExtension.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/String/StringBuilder.h"

#include "Foundation/Network/Connection/NetConnection.h"
#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Network/Transport/Datagram/INetTransport.h"
#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    /** @brief 데이터 패킷이 아닌 제어 패킷 하나에서 읽은 값입니다(값 둘의 뜻은 종류마다 다르다). */
    struct NetEndpoint::ControlPacket
    {
        ReplyAllowance&      _reply; ///< 보낸 주소와 되보낼 몫
        MonotonicNanoseconds _now{};
        optional<int32>      _slotIndex{}; ///< 보낸 주소의 슬롯(없으면 비어 있다)
        uint64               _valueA{ 0 };
        uint64               _valueB{ 0 };
    };

    bool INetPeers::isInWorld( int32 connectionID ) const
    {
        if ( isServer() == false )
            return connectionID == 0 && getWorldGeneration() != 0;
        return ContainerUtil::contains( _uniqueInWorld, connectionID );
    }

    void INetPeers::collectInWorld( vector<int32>& outListConnection ) const
    {
        outListConnection.assign( _uniqueInWorld.begin(), _uniqueInWorld.end() );
        VectorUtil::sort( outListConnection ); // 집합의 차례는 정해져 있지 않다
    }

    void INetPeers::setInWorld( int32 connectionID, bool bInWorld )
    {
        if ( bInWorld )
            _uniqueInWorld.insert( connectionID );
        else
            _uniqueInWorld.erase( connectionID );
    }

    NetSendTarget INetPeers::resolveTarget( NetSendTarget target ) const
    {
        if ( target._type != NetSendTarget::Type::Peers )
            return target;
        return isServer() ? NetSendTarget::all() : NetSendTarget::connection( 0 );
    }

    int32 INetPeers::send( NetSendTarget target, NetChannelType channel, const uint8* pData, int32 size, NetSendMode mode )
    {
        const bool bUnreliableOnly = mode._mode == NetSendMode::Mode::Notified || mode._order == NetReliableOrder::AfterReliable;
        const bool bReliable       = channel == NetChannelType::ReliableOrdered || channel == NetChannelType::ReliableUnordered;
        if ( mode._order == NetReliableOrder::Barrier && bReliable == false )
        {
            SW_LOG_ERROR_ID( "Net.BarrierNeedsReliable", "INetPeers: 장벽은 신뢰 메시지에만 답니다(종류 0x%02x)", size > 0 && pData != nullptr ? static_cast<int32>( pData[0] ) : constant::InvalidIndex::kInt32 );
            return 0;
        }
        if ( bUnreliableOnly && channel != NetChannelType::Unreliable )
        {
            SW_LOG_ERROR_ID( "Net.MessageNotifiedNeedsUnreliable", "INetPeers: message type 0x%02x is not an unreliable message - delivery notices and after-reliable order only ride unreliable messages",
                             size > 0 && pData != nullptr ? static_cast<int32>( pData[0] ) : constant::InvalidIndex::kInt32 );
            return 0;
        }
        return sendTo( resolveTarget( target ), channel, pData, size, mode );
    }

    namespace
    {
        struct NetEndpointInternal
        {
            static constexpr int32 kTypeBits   = 3;
            static constexpr int32 kHeaderSize = 8; ///< 프로토콜 ID 4바이트와 체크섬 4바이트.

            /**
             * @brief 채널 상한을 넘는 메시지면 `NetConnection` 과 같은 오류를 남기고 true 입니다. 엔드포인트 잠금을 잡기 전에 부른다 —
             *        연결의 같은 로그는 엔드포인트 잠금 안에서 남게 되어 잎 잠금 규칙(`mutex`)에 어긋난다.
             */
            [[nodiscard]] static bool reportOversizeMessage( NetChannelType channel, const uint8* pData, int32 size )
            {
                const bool bCheckable = size > 0 && pData != nullptr && channel != NetChannelType::Count;
                return bCheckable && NetConnection::reportOversizeMessage( channel, size );
            }

            /** @brief 디버거 대기 중 `update` 사이가 이 값보다 벌어지면 프로세스가 멈췄던 것으로 보고 연결 시계를 민다. 평소 간격(수 ms)보다 훨씬 길게 잡는다. */
            static constexpr Duration kDebugStall = Duration::fromMilliseconds( 500 );
            /** @brief 디버거가 붙었는지 다시 확인하는 간격입니다. Linux 에서는 파일을 읽어 확인합니다. */
            static constexpr Duration kDebuggerPollInterval = Duration::fromSeconds( 1 );
            /**
             * 한 주소(`NetAddress::makeLimitKey`)의 인증 실패 버킷 — 몰아서 10 번, 그 뒤로 6 초에 한 번(분당 10 번). 다 쓰면 인증기를 부르지 않고 거절한다.
             * 토큰은 64 바이트 난수라 맞히기는 어렵다 — 막는 것은 잠금을 쥔 채 도는 인증기 조회를 몰아 시키는 일이다. 정상 클라이언트는 만료된 토큰으로 한두 번 진 뒤
             * 로그인을 다시 해 새 토큰을 받으므로 닿지 않는다(로그인 끝점의 엄한 제한 "15 분에 10 번" 보다 느슨한 까닭: 같은 공인 주소 뒤 여러 사용자, 막힘은 1 분 안에 풀린다).
             */
            static constexpr int32    kAuthFailureBurst          = 10;
            static constexpr Duration kAuthFailureRefillInterval = Duration::fromSeconds( 6 );
            /** @brief 인증 실패를 세는 주소의 상한입니다. 차면 다 찬(오래 실패하지 않은) 버킷부터 지우고, 그래도 차면 새 주소는 세지 않는다(정상 주소를 막지 않는다). */
            static constexpr size_t kMaxAuthFailureAddresses = 4096;

            /** @brief 거절 패킷이 싣는 이유를 읽습니다. 모르는 값은 Rejected 로 읽으므로, 다른 버전이 이유를 늘려도 클라이언트는 연결이 끊깁니다. */
            static NetDisconnectReason readDeniedReason( uint64 value )
            {
                const NetDisconnectReason reason = static_cast<NetDisconnectReason>( value & 0xFFu );
                switch ( reason )
                {
                    case NetDisconnectReason::ServerFull:
                    case NetDisconnectReason::VersionMismatch:
                    case NetDisconnectReason::SecurityMismatch:
                    case NetDisconnectReason::AuthenticationFailed:
                        return reason;
                    default:
                        return NetDisconnectReason::Rejected;
                }
            }
        };

        /**
         * @struct NetEndpointSecurityPolicy
         * @brief 엔드포인트가 자기 설정과 상대의 알림을 어디까지 믿는지입니다. 배포 구성은 값을 걸지 않아 `kShippingPolicy`(엄격한 쪽)로 돈다.
         * @details 개발 구성은 아래 등록이 `kDevelopmentPolicy` 를 건다(`DevOnlineExtension.h` — 배포는 등록하지 않는다). 구성 이름이 아니라 등록으로 묻으므로
         *          등록이 빠진 구성도 배포 규칙을 따른다. 언리얼이 넷 디버그 cvar(`net.PktLag` 등)를 `UE_BUILD_SHIPPING` 에서 빼는 자리다.
         */
        struct NetEndpointSecurityPolicy
        {
            uint8 _bAllowEncryptionWithoutAuthenticator : 1; ///< 인증기 없는 암호화(일회용 키라 도청만 막고 중간자는 못 막는다) 서버를 연다
            uint8 _bHonorRemoteDebugHold                : 1; ///< 상대가 알린 디버거 대기로 그 연결의 타임아웃을 늘린다. 배포가 믿으면 클라이언트가 비트를 켜서 슬롯을 붙잡는다
            uint8 _bAllowFixedSaltSeed                  : 1; ///< 고정 챌린지 시드(`NetEndpointDesc::_saltSeed`)를 받는다. 배포가 받으면 설정 한 칸으로 챌린지 값을 맞힐 수 있다
            bool ( *_pIsDebuggerAttached )();                ///< 디버거 대기를 알릴지 묻는다. nullptr 면 알리지 않는다(`NetDebugHold` 설정을 보지 않는다)

            SW_DECLARE_DEV_ONLINE_EXTENSION( NetEndpointSecurityPolicy );
            /** @brief 지금 구성의 정책입니다. 개발 등록이 없으면 배포 정책입니다. */
            static const NetEndpointSecurityPolicy& getActive();
        };

        constexpr NetEndpointSecurityPolicy kShippingPolicy{ 0, 0, 0, nullptr };
        constexpr NetEndpointSecurityPolicy kDevelopmentPolicy{ 1, 1, 1, &Process::isDebuggerPresent }; // 배포는 이 정책을 등록하지 않는다

        const NetEndpointSecurityPolicy& NetEndpointSecurityPolicy::getActive()
        {
            const NetEndpointSecurityPolicy* const pDevelopment = getDevOnline().get();
            return pDevelopment != nullptr ? *pDevelopment : kShippingPolicy;
        }
    } // namespace

    SW_DEFINE_DEV_ONLINE_EXTENSION( NetEndpointSecurityPolicy, "the development endpoint policy (encryption without a session token authenticator, debug hold)" )
    SW_REGISTER_DEV_ONLINE_EXTENSION( NetEndpointSecurityPolicy, kDevelopmentPolicy );

    NetEndpoint::NetEndpoint()
        : _mutex{}
        , _slotTable{}
        , _challenge{}
        , _sealer{}
        , _listEvent{}
        , _outgoing{}
        , _client{}
        , _schedule{}
        , _updateDepth{ 0 }
        , _updateThread{}
        , _listReceived{}
        , _flushBatch{}
        , _listDeliver{}
        , _opener{}
        , _listClosedReceiveCrypt{}
        , _plainWriter{ BitWriter::makeSecret() }
        , _authFailureLimiter{}
        , _listHandshakeComplete{}
        , _closingTable{}
        , _consumedTable{}
        , _settings{}
        , _sentTypeStats{}
        , _listDueSlot{}
        , _pTransport{ nullptr }
        , _counters{}
        , _mismatchLogCount{ 0 }
        , _slotVisitCount{}
        , _lastUpdateTime{ MonotonicNanoseconds::min() }
        , _nextDebuggerPollTime{}
        , _idleWake{ 0 }
        , _role{ NetPeerRole::Client }
        , _bDebugHold{ SW_FALSE }
    {
    }

    NetEndpoint::~NetEndpoint() = default;

    bool NetEndpoint::initialize( INetTransport* pTransport, const NetEndpointDesc& settings )
    {
        if ( settings._maxUnreliableAge <= Duration::zero() )
        {
            SW_LOG_ERROR_ID( "NetEndpoint.MaxUnreliableAgeInvalid", "NetEndpoint: _maxUnreliableAge must be positive - a saturated connection would queue unreliable messages without bound; the endpoint is not initialized" );
            return false;
        }
        if ( settings._reliableTimeout <= Duration::zero() )
        {
            SW_LOG_ERROR_ID( "NetEndpoint.ReliableTimeoutInvalid", "NetEndpoint: _reliableTimeout must be positive - a peer that never acknowledges would hold its slot forever; the endpoint is not initialized" );
            return false;
        }
        if ( settings._sendThrottle.has_value() )
        {
            const expected<void> valid = NetSendThrottle::validate( *settings._sendThrottle, settings._maxBytesPerSecond );
            if ( valid.has_value() == false )
            {
                SW_LOG_ERROR_ID( "NetEndpoint.SendThrottleInvalid", "Send throttle setting %#: %# - the endpoint is not initialized", valid.error().detail(), valid.error().message() );
                return false;
            }
        }
        NetChallenge challenge;
        if ( challenge.initialize( settings._saltSeed, NetEndpointSecurityPolicy::getActive()._bAllowFixedSaltSeed != 0 ) == false )
        {
            SW_LOG_ERROR_ID( "NetEndpoint.FixedSaltSeedInShipping", "NetEndpoint: a fixed challenge seed (_saltSeed) makes challenges guessable - this build takes only 0 (random); the endpoint is not initialized" );
            return false;
        }
        vector<FinishedConnect> listFinished;
        {
            scoped_lock<mutex> lock{ _mutex };
            _client.close( NetDisconnectReason::Requested );
            _pTransport = pTransport;
            _settings   = settings;
            _challenge  = challenge;
            resetSlots( 0 );
            _outgoing.reset();
            _listEvent.clear();
            _closingTable.initialize( settings._timeout, settings._connectRetryInterval );
            _consumedTable.clear();
            _counters             = NetEndpointCounters{};
            _mismatchLogCount     = 0;
            _role                 = NetPeerRole::Client;
            _bDebugHold           = SW_FALSE;
            _lastUpdateTime       = MonotonicNanoseconds::min();
            _nextDebuggerPollTime = MonotonicNanoseconds{};
            _authFailureLimiter.clear();
            _plainWriter.reserve( kNetMaxPacketSize );
            _outgoing.setPacketProtocolID( NetProtocol::makeProtocolID( settings._gameID, settings._wireVersion, computeFeatureMask() ) ); // `listen` 과 `connect` 가 역할에 맞춰 다시 계산한다.
            _client.takeFinished( listFinished );
        }
        deliverFinished( listFinished );
        return true;
    }

    uint32 NetEndpoint::computePacketChecksum( uint32 headerID, const uint8* pBody, int32 size )
    {
        // `Hasher` 값의 아래 32 비트. 헤더 값(프로토콜 ID)을 먼저 섞으므로, 다른 게임이나 버전의 패킷은 체크섬부터 맞지 않는다.
        Hasher hasher;
        hasher.add( headerID ).add( pBody, size > 0 ? static_cast<size_t>( size ) : 0 );
        return static_cast<uint32>( hasher.finish() );
    }

    NetProtocolFeature NetEndpoint::computeFeatureMask() const
    {
        if ( isEncrypted() == false )
            return NetProtocolFeature::None;
        // 토큰 결속은 서버에 인증기가 있을 때, 클라이언트가 자격을 제시할 때 켠다. 한쪽만 켜면 프로토콜 ID가 달라져 SecurityMismatch 가 된다.
        const bool bTokenBound = _role == NetPeerRole::Server ? _settings._security._pAuthenticator != nullptr : _client.hasCredentials();
        return EnumUtil::setFlag( NetProtocolFeature::Encrypted, bTokenBound ? NetProtocolFeature::TokenBound : NetProtocolFeature::None );
    }

    bool NetEndpoint::listen()
    {
        const ScopedDeferredLog deferredLog;
        scoped_lock<mutex>      lock{ _mutex };
        if ( _pTransport == nullptr )
            return false;
        if ( isEncrypted() && _settings._security._pProvider == nullptr )
        {
            SW_LOG_ERROR_ID( "NetEndpoint.NetEndpointEncryptedModeNeeds", "NetEndpoint: encrypted mode needs a security provider (the INetSecurityProvider subsystem GameFramework publishes)" );
            return false;
        }
        const bool bEncryptedWithoutAuthenticator = isEncrypted() && _settings._security._pAuthenticator == nullptr;
        if ( bEncryptedWithoutAuthenticator && NetEndpointSecurityPolicy::getActive()._bAllowEncryptionWithoutAuthenticator == 0 )
        {
            SW_LOG_ERROR_ID( "NetEndpoint.NetEndpointShippingServerMust", "NetEndpoint: a shipping server must bind encrypted connections to session tokens (set NetSecurityDesc::_pAuthenticator)" );
            return false;
        }
        _client.close( NetDisconnectReason::Requested ); // 클라이언트로 걸던 연결이 있었으면 여기서 끝난다(결과는 다음 `update` 가 채운다)
        _role = NetPeerRole::Server;
        _outgoing.setPacketProtocolID( NetProtocol::makeProtocolID( _settings._gameID, _settings._wireVersion, computeFeatureMask() ) );
        resetSlots( MathUtil::max( 1, _settings._maxConnections ) );
        return true;
    }

    bool NetEndpoint::connect( const NetConnectDesc& desc )
    {
        vector<FinishedConnect> listFinished;
        bool                    bStarted = false;
        INetTransport*          pWake    = nullptr;
        {
            const ScopedDeferredLog deferredLog;
            scoped_lock<mutex>      lock{ _mutex };
            _client.finish( NetDisconnectReason::Requested ); // 앞의 비동기 연결은 여기서 끝난다.
            bStarted = startConnect( desc );
            _client.takeFinished( listFinished );
            pWake = _schedule.consumeWakeRequest() ? _pTransport : nullptr;
        }
        deliverFinished( listFinished );
        wakeTransport( pWake );
        return bStarted;
    }

    TaskFuture<NetConnectResult> NetEndpoint::connectAsync( const NetConnectDesc& desc )
    {
        vector<FinishedConnect>      listFinished;
        TaskFuture<NetConnectResult> future;
        INetTransport*               pWake = nullptr;
        {
            const ScopedDeferredLog deferredLog;
            scoped_lock<mutex>      lock{ _mutex };
            _client.finish( NetDisconnectReason::Requested );
            future = _client.createFuture();
            if ( startConnect( desc ) == false )
                _client.finish( NetDisconnectReason::Rejected );
            _client.takeFinished( listFinished );
            pWake = _schedule.consumeWakeRequest() ? _pTransport : nullptr;
        }
        deliverFinished( listFinished );
        wakeTransport( pWake );
        return future;
    }

    bool NetEndpoint::startConnect( const NetConnectDesc& desc )
    {
        // 틀린 인자는 아무것도 바꾸지 않고 진다 — 지금 연결의 번호 · 자격을 지우지 않는다.
        const NetAddress& serverAddress = desc._serverAddress;
        if ( _pTransport == nullptr || serverAddress.isValid() == false )
            return false;
        if ( desc._pCredentials != nullptr && desc._pCredentials->_tokenSize > NetSecurityConstant::kMaxTokenSize )
        {
            SW_LOG_ERROR_ID( "NetEndpoint.NetEndpointSessionTokenBytes", "NetEndpoint: session token of %# bytes exceeds the limit of %# bytes", desc._pCredentials->_tokenSize, NetSecurityConstant::kMaxTokenSize );
            return false;
        }
        _client.begin( desc._pCredentials );
        _role = NetPeerRole::Client;
        _outgoing.setPacketProtocolID( NetProtocol::makeProtocolID( _settings._gameID, _settings._wireVersion, computeFeatureMask() ) );
        resetSlots( 1 );
        _slotTable.bindAddress( 0, serverAddress );
        NetEndpointSlot& slot = _slotTable.get( 0 );
        _slotTable.open( 0, NetConnectionState::Connecting );
        slot._clientSalt       = _challenge.nextSalt();
        slot._connectStartTime = MonotonicNanoseconds::min(); // 첫 update 에서 시각을 정한다.
        slot._lastSendTime     = MonotonicNanoseconds::min();
        if ( isEncrypted() )
        {
            slot._security = make_unique<NetSlotSecurity>();
            if ( _settings._security._pProvider == nullptr || _settings._security._pProvider->tryMakeX25519KeyPair( slot._security->_keyPair ) == false )
            {
                SW_LOG_ERROR_ID( "NetEndpoint.NetEndpointCannotCreateKey", "NetEndpoint: cannot create a key pair - is NetSecurityDesc::_pProvider set?" );
                closeSlot( 0, NetDisconnectReason::Rejected, false );
                return false;
            }
        }
        _schedule.requestWake( MonotonicNanoseconds::min() ); // 연결 요청은 지금 나간다 — 연결이 없어 상한까지 자던 스레드를 깨운다
        return true;
    }

    NetEndpoint::OutgoingPacketWriter::OutgoingPacketWriter()
        : _batch{}
        , _body{ BitWriter::makeSecret() }
        , _protocolID{ 0 }
    {
    }

    void NetEndpoint::OutgoingPacketWriter::reset()
    {
        _body.reserve( kNetMaxPacketSize );
        _batch.clear();
        _batch.reserveBytes( static_cast<size_t>( kNetMaxPacketSize ) * 4 );
    }

    BitWriter& NetEndpoint::OutgoingPacketWriter::begin( PacketType type )
    {
        _body.clear();
        _body.writeBits( static_cast<uint32>( type ), NetEndpointInternal::kTypeBits );
        return _body;
    }

    int32 NetEndpoint::OutgoingPacketWriter::getFramedSize() const
    {
        return NetEndpointInternal::kHeaderSize + _body.getByteCount();
    }

    void NetEndpoint::OutgoingPacketWriter::writeFrame( uint8* pPacket, uint32 headerID ) const
    {
        const vector<uint8>& body     = _body.getBytes();
        const int32          bodySize = _body.getByteCount();
        if ( bodySize > 0 )
            Memory::copy( pPacket + NetEndpointInternal::kHeaderSize, body.data(), static_cast<size_t>( bodySize ) );
        ByteOrderCodec::writeUint32( pPacket, headerID );
        ByteOrderCodec::writeUint32( pPacket + 4, computePacketChecksum( headerID, pPacket + NetEndpointInternal::kHeaderSize, bodySize ) );
    }

    void NetEndpoint::OutgoingPacketWriter::send( const NetEndpointSlot& slot )
    {
        // 보낼 배치의 바이트 뒤에 바로 만든다(헤더와 본문). 잠금을 푼 뒤 `sendTakenBatch` 이 보낸다.
        writeFrame( _batch.addDatagram( slot, getFramedSize() ), _protocolID );
    }

    void NetEndpoint::OutgoingPacketWriter::reply( ReplyAllowance& inoutReply )
    {
        replyFramed( inoutReply, _protocolID );
    }

    void NetEndpoint::OutgoingPacketWriter::replyFramed( ReplyAllowance& inoutReply, uint32 headerID )
    {
        uint8* pPacket = _batch.addReply( inoutReply, getFramedSize() );
        if ( pPacket != nullptr )
            writeFrame( pPacket, headerID );
    }

    void NetEndpoint::OutgoingPacketWriter::writeControl( PacketType type, uint64 valueA, uint64 valueB )
    {
        BitWriter& writer = begin( type );
        writer.writeBits64( valueA, BitMath::kUint64Bits );
        if ( type == PacketType::Disconnect )
            return;
        writer.writeBits64( valueB, BitMath::kUint64Bits );
    }

    void NetEndpoint::OutgoingPacketWriter::sendControl( const NetEndpointSlot& slot, PacketType type, uint64 valueA, uint64 valueB )
    {
        writeControl( type, valueA, valueB );
        writeFrame( _batch.addDatagram( slot, getFramedSize() ), getHeaderID( type ) );
    }

    void NetEndpoint::OutgoingPacketWriter::replyControl( ReplyAllowance& inoutReply, PacketType type, uint64 valueA, uint64 valueB )
    {
        writeControl( type, valueA, valueB );
        replyFramed( inoutReply, getHeaderID( type ) );
    }

    void NetEndpoint::OutgoingPacketWriter::replyDenied( ReplyAllowance& inoutReply, NetDisconnectReason reason, uint64 clientSalt )
    {
        replyControl( inoutReply, PacketType::Denied, static_cast<uint64>( reason ) | ( static_cast<uint64>( _protocolID ) << 32 ), clientSalt );
    }

    bool NetEndpoint::OutgoingPacketWriter::replyDatagram( ReplyAllowance& inoutReply, const vector<uint8>& datagram )
    {
        uint8* pPacket = _batch.addReply( inoutReply, static_cast<int32>( datagram.size() ) );
        if ( pPacket == nullptr )
            return false;
        Memory::copy( pPacket, datagram.data(), datagram.size() );
        return true;
    }

    vector_reference<const uint8> NetEndpoint::OutgoingPacketWriter::findLastDatagram( const NetAddress& to ) const
    {
        const vector<OutgoingDatagram>& listDatagram = _batch.getDatagramList();
        if ( listDatagram.empty() || listDatagram.back()._to != to )
            return {};
        return { _batch.getData( listDatagram.back() ), static_cast<size_t>( listDatagram.back()._size ) };
    }

    void NetEndpoint::OutgoingPacketWriter::takeBatch( OutgoingBatch& outBatch )
    {
        outBatch.clear();
        outBatch.swap( _batch );
    }

    void NetEndpoint::ClientConnection::begin( const NetConnectCredentials* pCredentials )
    {
        _credentials = pCredentials != nullptr ? *pCredentials : NetConnectCredentials{};
        _clientIndex = nullopt;
    }

    TaskFuture<NetConnectResult> NetEndpoint::ClientConnection::createFuture()
    {
        _promise  = TaskPromise<NetConnectResult>{};
        _bPending = SW_TRUE;
        return _promise.getFuture();
    }

    void NetEndpoint::ClientConnection::accept( int32 clientIndex )
    {
        _clientIndex = clientIndex;
        _credentials.secureZero(); // 키를 유도했고 챌린지 응답을 다시 보낼 일도 없다
        finish( NetDisconnectReason::None );
    }

    void NetEndpoint::ClientConnection::finish( NetDisconnectReason reason )
    {
        if ( _bPending == SW_FALSE )
            return;
        _bPending = SW_FALSE;
        FinishedConnect finished{
            std::move( _promise ), NetConnectResult{ reason, reason == NetDisconnectReason::None ? _clientIndex : nullopt }
        };
        _listFinished.push_back( std::move( finished ) );
    }

    void NetEndpoint::ClientConnection::close( NetDisconnectReason reason )
    {
        _clientIndex = nullopt;
        _credentials.secureZero(); // 다시 걸 때는 `connect` 가 자격을 새로 받는다
        finish( reason );
    }

    void NetEndpoint::ClientConnection::takeFinished( vector<FinishedConnect>& outListFinished )
    {
        outListFinished.clear();
        outListFinished.swap( _listFinished );
    }

    void NetEndpoint::sendTakenBatch( INetTransport* pTransport, const OutgoingBatch& batch, vector<FinishedConnect>& listFinished )
    {
        // 실패는 손실과 같다(재전송이 맡는다). 묶어서 보내면 UDP 소켓이 시스템 호출 한 번으로 보낸다(`INetTransport::sendBatch`).
        constexpr size_t kChunkSize = static_cast<size_t>( kReceiveBatchSize );
        NetDatagramView  arrView[kChunkSize];
        const size_t     total = pTransport != nullptr ? batch.getDatagramList().size() : 0;
        for ( size_t first = 0; first < total; first += kChunkSize )
        {
            const size_t chunkCount = total - first < kChunkSize ? total - first : kChunkSize;
            for ( size_t index = 0; index < chunkCount; ++index )
            {
                const OutgoingDatagram& datagram = batch.getDatagramList()[first + index];
                arrView[index]                   = NetDatagramView{ datagram._to, datagram._size, batch.getData( datagram ) };
            }
            (void)pTransport->sendBatch( arrView, static_cast<int32>( chunkCount ) );
        }
        deliverFinished( listFinished );
    }

    void NetEndpoint::takePending( OutgoingBatch& outBatch, vector<FinishedConnect>& outListFinished )
    {
        _outgoing.takeBatch( outBatch );
        _client.takeFinished( outListFinished );
    }

    void NetEndpoint::deliverFinished( vector<FinishedConnect>& listFinished )
    {
        for ( FinishedConnect& finished : listFinished )
        {
            finished._promise.setValue( finished._result );
        }
        listFinished.clear();
    }

    void NetEndpoint::sendChallengeResponse( NetEndpointSlot& slot )
    {
        BitWriter& writer = _outgoing.begin( PacketType::ChallengeResponse );
        writer.writeBits64( slot._clientSalt, BitMath::kUint64Bits );
        writer.writeBits64( slot._serverSalt, BitMath::kUint64Bits );
        if ( isEncrypted() && slot._security != nullptr )
        {
            writer.writeBytes( slot._security->_keyPair._arrPublicKey, NetSecurityConstant::kX25519KeySize );
            uint8 arrTag[NetSecurityConstant::kAEADTagSize]{}; // 자격이 없어도 0 태그를 싣는다 — 공개 키와 키 확인 태그가 든 수락이 이 응답보다 크지 않게(`ReplyAllowance`)
            if ( _client.hasCredentials() )
            {
                const NetConnectCredentials& credentials = _client.getCredentials();
                writer.writeBlob( credentials._arrToken, credentials._tokenSize );
                // 증명은 세션 비밀로 유도한 키로 빈 데이터를 봉인한 태그다. AAD가 이 응답의 솔트, 챌린지 값, 공개 키, 토큰이라 다른 응답에 옮겨 붙일 수 없다.
                (void)NetPacketSealer::tryComputeProofTag( *_settings._security._pProvider, credentials._secret, slot._clientSalt,
                                                           slot._serverSalt, slot._security->_keyPair._arrPublicKey, credentials._arrToken, credentials._tokenSize,
                                                           arrTag ); // 실패하면 0 태그가 나가고, 서버가 증명 실패로 거절한다.
            }
            writer.writeBytes( arrTag, NetSecurityConstant::kAEADTagSize );
        }
        _outgoing.send( slot );
    }

    void NetEndpoint::replyAccepted( ReplyAllowance& inoutReply, int32 slotIndex )
    {
        const NetEndpointSlot& slot   = _slotTable.get( slotIndex );
        BitWriter&             writer = _outgoing.begin( PacketType::Accepted );
        writer.writeBits64( static_cast<uint32>( slotIndex ), BitMath::kUint64Bits ); // 위 32 비트는 0 — 제어 패킷의 valueA 자리
        writer.writeBits64( slot._serverSalt, BitMath::kUint64Bits );
        if ( isEncrypted() && slot._security != nullptr )
        {
            writer.writeBytes( slot._security->_keyPair._arrPublicKey, NetSecurityConstant::kX25519KeySize );
            writer.writeBytes( slot._security->_arrKeyConfirmTag, NetSecurityConstant::kAEADTagSize );
        }
        _outgoing.reply( inoutReply );
    }

    bool NetEndpoint::acceptSecureResponse( BitReader& reader, const ControlPacket& packet, ConsumedChallenge& inoutConsumed, unique_ptr<NetSlotSecurity>& outSecurity,
                                            uint64& outPrincipalID )
    {
        const uint64          clientSalt  = packet._valueA;
        const uint64          challenge   = packet._valueB;
        INetSecurityProvider& provider    = *_settings._security._pProvider;
        const bool            bTokenBound = _settings._security._pAuthenticator != nullptr;
        uint8                 arrClientPublic[NetSecurityConstant::kX25519KeySize]{};
        uint8                 arrProof[NetSecurityConstant::kAEADTagSize]{};
        SecretBuffer          listToken; // 세션 토큰 — 사라질 때 지운다
        bool                  bRead = reader.readBytes( arrClientPublic, NetSecurityConstant::kX25519KeySize );
        if ( bTokenBound )
            bRead = bRead && reader.readBlob( listToken, NetSecurityConstant::kMaxTokenSize ) && reader.readBytes( arrProof, NetSecurityConstant::kAEADTagSize );
        if ( bRead == false || reader.hasFailed() )
        {
            ++_counters._rejectedPacketCount;
            return false;
        }
        NetSessionSecret  secret;
        uint64            principalID = 0;
        const NetAddress& remote      = packet._reply.getAddress();
        if ( bTokenBound )
        {
            // 이 주소가 실패 몫을 다 썼으면 인증기를 부르지 않는다(인증기는 엔드포인트 잠금을 쥔 채 돈다).
            const bool                    bRemoteLimited = _authFailureLimiter.isLimited( remote, packet._now );
            const int32                   tokenSize      = static_cast<int32>( listToken.size() );
            const NetAuthenticationResult result         = bRemoteLimited ? NetAuthenticationResult::Rejected
                                                                          : _settings._security._pAuthenticator->authenticate( listToken.data(), tokenSize, secret, principalID );
            // 보류한 응답도 증명을 먼저 본다 — 엿본 토큰만 가진 쪽은 기다리지 못하고 거절된다.
            const bool bKnown = result != NetAuthenticationResult::Rejected &&
                                NetPacketSealer::isProofTagValid( provider, secret, clientSalt, challenge, arrClientPublic, listToken.data(), tokenSize, arrProof );
            if ( bKnown == false )
            {
                ++_counters._authenticationFailureCount;
                _authFailureLimiter.recordFailure( remote, packet._now );
                denyConsumedResponse( packet, inoutConsumed, NetDisconnectReason::AuthenticationFailed );
                return false;
            }
            if ( result == NetAuthenticationResult::Pending )
            {
                inoutConsumed._recheckTime = packet._now + _settings._connectRetryInterval / 2; // 클라이언트가 되풀이하는 간격보다 짧아 다음 응답은 놓치지 않는다
                return false;
            }
        }
        unique_ptr<NetSlotSecurity> security = make_unique<NetSlotSecurity>();
        if ( NetPacketSealer::deriveServerKeys( provider, _settings._security._algorithm, arrClientPublic, bTokenBound ? &secret : nullptr, clientSalt, challenge, _outgoing.getPacketProtocolID(),
                                                *security ) == false )
        {
            ++_counters._authenticationFailureCount; // 작은 차수 공개 키 같은 경우.
            _authFailureLimiter.recordFailure( remote, packet._now );
            denyConsumedResponse( packet, inoutConsumed, NetDisconnectReason::AuthenticationFailed );
            return false;
        }
        security->_bKeysReady = SW_TRUE;
        outSecurity           = std::move( security );
        outPrincipalID        = principalID;
        return true;
    }

    bool NetEndpoint::AuthFailureLimiter::isLimited( const NetAddress& remote, MonotonicNanoseconds now ) const
    {
        const auto found = _mapBucket.find( remote.makeLimitKey() );
        return found != _mapBucket.end() && found->second.computeTokenCount( now ) <= 0;
    }

    void NetEndpoint::AuthFailureLimiter::recordFailure( const NetAddress& remote, MonotonicNanoseconds now )
    {
        const uint64 limitKey = remote.makeLimitKey();
        auto         found    = _mapBucket.find( limitKey );
        if ( found == _mapBucket.end() )
        {
            if ( _mapBucket.size() >= NetEndpointInternal::kMaxAuthFailureAddresses )
            {
                ContainerUtil::removeIf( _mapBucket, [now]( const auto& entry )
                { return entry.second.isFull( now ); } ); // 다 찬 버킷은 새로 만든 것과 같다
                if ( _mapBucket.size() >= NetEndpointInternal::kMaxAuthFailureAddresses )
                    return; // 주소를 바꿔 가며 채운 표다 — 새 주소는 세지 않는다(그 대신 정상 주소를 막지 않는다)
            }
            found = _mapBucket.emplace( limitKey, TokenBucket{} ).first;
            found->second.initialize( NetEndpointInternal::kAuthFailureBurst, NetEndpointInternal::kAuthFailureRefillInterval, now );
        }
        (void)found->second.tryConsume( now ); // 다 썼으면 그대로 0 이다
    }

    bool NetEndpoint::acceptSecureAccepted( BitReader& reader, NetEndpointSlot& slot, int32 slotIndex, uint32 serverIndex )
    {
        NetSlotSecurity& security = *slot._security;
        uint8            arrServerPublic[NetSecurityConstant::kX25519KeySize]{};
        uint8            arrTag[NetSecurityConstant::kAEADTagSize]{};
        // 키 확인으로 서버가 같은 키(같은 세션 비밀과 같은 공유 비밀)를 가졌는지 본다. 다르면 중간자이거나 비밀이 틀린 것이다.
        const bool bOk = reader.readBytes( arrServerPublic, NetSecurityConstant::kX25519KeySize ) && reader.readBytes( arrTag, NetSecurityConstant::kAEADTagSize ) &&
                         NetPacketSealer::deriveClientKeys( *_settings._security._pProvider, _settings._security._algorithm, arrServerPublic,
                                                            _client.hasCredentials() ? &_client.getCredentials()._secret : nullptr, slot._clientSalt, slot._serverSalt, _outgoing.getPacketProtocolID(),
                                                            security ) &&
                         NetPacketSealer::isKeyConfirmTagValid( security, serverIndex, slot._serverSalt, arrTag );
        if ( bOk == false )
        {
            ++_counters._authenticationFailureCount;
            closeSlot( slotIndex, NetDisconnectReason::AuthenticationFailed, false );
            return false;
        }
        security._keyPair.secureZero();
        security._bKeysReady = SW_TRUE;
        return true;
    }

    bool NetEndpoint::writeSealed( NetEndpointSlot& slot, PacketType type, const uint8* pPlain, int32 plainSize )
    {
        return _sealer.seal( *slot._security, static_cast<uint8>( type ), static_cast<uint32>( slot.getConnectionToken() ), _outgoing.getPacketProtocolID(), _role, pPlain, plainSize,
                             _outgoing.getBody() );
    }

    void NetEndpoint::sendPayload( MonotonicNanoseconds now, NetEndpointSlot& slot )
    {
        if ( slot._security != nullptr )
        {
            // 암호화 방식에서는 NetConnection 패킷을 평문으로 만들어 봉인한다. 예산에서 암호화 헤더와 태그 크기를 뺀다.
            _plainWriter.clear();
            _plainWriter.writeBits( _bDebugHold == SW_TRUE ? 1u : 0u, 1 ); // 디버거 대기 비트. 평문 첫 비트이므로 함께 봉인된다.
            const int32 maxBytes =
                slot._sendCredit > 0.0 ? kNetMaxPacketSize - NetEndpointInternal::kHeaderSize - NetPacketSealer::kSecureHeadSize - NetSecurityConstant::kAEADTagSize : 0;
            slot._connection->writePacket( now, _plainWriter, maxBytes, _settings._keepAliveInterval, _settings._maxUnreliableAge );
            const bool bSealed = writeSealed( slot, PacketType::Payload, _plainWriter.getBytes().data(), _plainWriter.getByteCount() );
            if ( bSealed )
                _outgoing.send( slot );
            if ( bSealed && maxBytes > 0 )
                slot._sendCredit -= static_cast<float64>( _outgoing.getFramedSize() ); // 헤더만 담은 패킷(확인 · 연결 유지)은 제어 몫이라 빼지 않는다
            slot._lastSendTime = now;
            return;
        }
        BitWriter& writer = _outgoing.begin( PacketType::Payload );
        // 연결 값(두 솔트를 섞은 값)으로 같은 주소의 옛 연결이나 위조 패킷을 걸러 낸다.
        writer.writeBits( static_cast<uint32>( slot.getConnectionToken() ), BitMath::kUint32Bits );
        writer.writeBits( _bDebugHold == SW_TRUE ? 1u : 0u, 1 ); // 디버거 대기 비트.
        // 대역폭 토큰을 다 썼으면 헤더(확인과 연결 유지)만 보내고, 메시지는 다음 전송으로 미룬다.
        const int32 maxBytes = slot._sendCredit > 0.0 ? kNetMaxPacketSize - NetEndpointInternal::kHeaderSize : 0;
        slot._connection->writePacket( now, writer, maxBytes, _settings._keepAliveInterval, _settings._maxUnreliableAge );
        _outgoing.send( slot );
        if ( maxBytes > 0 )
            slot._sendCredit -= static_cast<float64>( _outgoing.getFramedSize() ); // 헤더만 담은 패킷(확인 · 연결 유지)은 제어 몫이라 빼지 않는다
        slot._lastSendTime = now;
    }

    void NetEndpoint::refillSendCredit( MonotonicNanoseconds now, NetEndpointSlot& slot ) const
    {
        const int32 maxRate = MathUtil::max( kNetMaxPacketSize, _settings._maxBytesPerSecond );
        if ( _settings._sendThrottle.has_value() )
            slot._sendThrottle.update( now, *_settings._sendThrottle, maxRate, slot._connection->getStats() );
        const float64 rate = slot._sendThrottle.getBytesPerSecond( maxRate ); // 조절하지 않으면 늘 상한이다
        // 쌓아 둘 수 있는 토큰은 보내기 간격 두 번어치(최소 패킷 하나)다. 한가했다고 한꺼번에 몰아 보내 회선을 넘치게 하지 않기 위해서다.
        const float64 capacity = MathUtil::max( static_cast<float64>( kNetMaxPacketSize ), rate * _settings._sendInterval.toSeconds() * 2.0 );
        if ( slot._lastCreditTime == MonotonicNanoseconds::min() )
            slot._sendCredit = capacity;
        else
            slot._sendCredit = MathUtil::min( capacity, slot._sendCredit + rate * MathUtil::max( Duration::zero(), now - slot._lastCreditTime ).toSeconds() );
        slot._lastCreditTime = now;
    }

    void NetEndpoint::updateDebugHold( MonotonicNanoseconds now )
    {
        const NetEndpointSecurityPolicy& policy = NetEndpointSecurityPolicy::getActive();
        if ( policy._pIsDebuggerAttached == nullptr )
        {
            _bDebugHold     = SW_FALSE; // 배포는 알리지 않는다
            _lastUpdateTime = now;
            return;
        }
        switch ( _settings._debugHold )
        {
            case NetDebugHold::Off:
            {
                _bDebugHold = SW_FALSE;
                break;
            }
            case NetDebugHold::Always:
            {
                _bDebugHold = SW_TRUE;
                break;
            }
            case NetDebugHold::WhenDebuggerAttached:
            {
                if ( now >= _nextDebuggerPollTime )
                {
                    _bDebugHold           = policy._pIsDebuggerAttached() ? SW_TRUE : SW_FALSE;
                    _nextDebuggerPollTime = now + NetEndpointInternal::kDebuggerPollInterval;
                }
                break;
            }
        }
        // 가상 시계. 알리는 중에 update 사이가 크게 벌어졌다면 프로세스가 중단점이나 일시정지로 멈췄던 것이다. 그동안 상대가 보낸 것을 받지 못한 것은
        // 상대 탓이 아니므로, 멈춘 시간만큼 마지막 수신 시각과 연결 시작 시각을 민다. 그러면 재개한 쪽이 상대를 타임아웃으로 끊지 않는다.
        const Duration stalled = _lastUpdateTime == MonotonicNanoseconds::min() ? Duration::zero() : now - _lastUpdateTime;
        if ( _bDebugHold == SW_TRUE && stalled > NetEndpointInternal::kDebugStall )
        {
            for ( NetEndpointSlot& slot : _slotTable )
            {
                slot._lastReceiveTime += stalled;
                if ( slot._connectStartTime != MonotonicNanoseconds::min() )
                    slot._connectStartTime += stalled;
                if ( slot._connection != nullptr )
                    slot._connection->shiftReliableSendClock( stalled );
            }
            _slotTable.markAllDue(); // 기한을 시계에서 셈했으니 민 시계로 다시 센다
        }
        _lastUpdateTime = now;
    }

    Duration NetEndpoint::computeTimeout( const NetEndpointSlot& slot, Duration timeout ) const
    {
        if ( slot._bRemoteDebugHold == SW_FALSE || NetEndpointSecurityPolicy::getActive()._bHonorRemoteDebugHold == 0 )
            return timeout;
        return MathUtil::max( timeout, _settings._debugHoldTimeout );
    }

    Duration NetEndpoint::computeWait( MonotonicNanoseconds now, MonotonicNanoseconds nextUpdateTime, Duration maxWait )
    {
        // 기한이 max()(연결 없음) · min()(막 앞당김)이어도 시각의 뺄셈이 끝에서 포화하므로 그대로 자른다.
        const Duration upper    = MathUtil::max( Duration::zero(), maxWait );
        const Duration untilDue = nextUpdateTime - now;
        if ( untilDue >= upper )
            return upper;
        return untilDue > Duration::zero() ? untilDue : Duration::zero();
    }

    NetEndpoint::PayloadTokenResult NetEndpoint::classifyPayloadToken( NetPeerRole role, PacketType type, const NetEndpointSlot* pSlot, uint32 token, bool bSealed )
    {
        const bool bSameToken = pSlot != nullptr && token == static_cast<uint32>( pSlot->getConnectionToken() );
        // 봉인 패킷은 키가 준비된 슬롯만, 평문 패킷은 암호 상태가 없는 슬롯만 받는다. 섞이면 봉인 방식 연결에 평문 데이터를 밀어 넣을 수 있다.
        const bool bSecurityMatches = pSlot != nullptr && ( bSealed ? pSlot->_security != nullptr && pSlot->_security->_bKeysReady == SW_TRUE : pSlot->_security == nullptr );
        const bool bSlotMatches     = bSameToken && bSecurityMatches;
        if ( bSlotMatches && pSlot->isEstablished() )
            return PayloadTokenResult::Accept;
        if ( type != PacketType::Payload )
            return PayloadTokenResult::Drop;
        // 서버는 수락했지만 클라이언트가 Accepted 를 받지 못한 경우다. 수락에만 서버가 지정한 번호가 있어 데이터 패킷으로는 연결로 인정하지 않고,
        // 응답을 다시 보내 서버가 수락을 다시 보내게 한다.
        const bool bClientAwaitingAccept = role == NetPeerRole::Client && bSameToken && pSlot->_state == NetConnectionState::Connecting && pSlot->_serverSalt != 0;
        return bClientAwaitingAccept ? PayloadTokenResult::ResendResponse : PayloadTokenResult::RespondClosing;
    }

    bool NetEndpoint::acceptPayloadToken( MonotonicNanoseconds now, ReplyAllowance& inoutReply, PacketType type, NetEndpointSlot* pSlot, uint32 token, bool bSealed )
    {
        switch ( classifyPayloadToken( _role, type, pSlot, token, bSealed ) )
        {
            case PayloadTokenResult::Accept:
            {
                return true;
            }
            case PayloadTokenResult::ResendResponse:
            {
                // 이 패킷에 든 신뢰 메시지는 확인하지 않았으므로 서버가 다시 보낸다.
                sendChallengeResponse( *pSlot );
                pSlot->_lastSendTime = now;
                return false;
            }
            case PayloadTokenResult::RespondClosing:
            {
                ++_counters._rejectedPacketCount;
                ClosingRecord* const pClosing = _closingTable.findDue( inoutReply.getAddress(), token, now );
                if ( pClosing != nullptr && _outgoing.replyDatagram( inoutReply, pClosing->_datagram ) )
                    _closingTable.markResent( *pClosing, now );
                return false;
            }
            case PayloadTokenResult::Drop:
            {
                ++_counters._rejectedPacketCount;
                return false;
            }
        }
        return false;
    }

    bool NetEndpoint::waitForReceive( MonotonicNanoseconds now, Duration maxWait )
    {
        INetTransport* pTransport = nullptr;
        Duration       wait{};
        {
            scoped_lock<mutex> lock{ _mutex };
            pTransport = _pTransport;
            wait       = _schedule.beginWait( now, maxWait );
        }
        bool bReceived = false;
        if ( pTransport != nullptr )
        {
            bReceived = pTransport->waitForReceive( wait );
        }
        else
        {
            // 전송이 없으면 기한도 없다(update 가 아무것도 하지 않는다) — `wake` 가 올 때까지, 많아야 maxWait 만큼 잠든다.
            if ( maxWait > Duration::zero() )
                (void)Futex::waitFor( _idleWake, 0, static_cast<uint32>( maxWait.toWaitMilliseconds() ) );
            _idleWake.store( 0, std::memory_order_release );
        }
        scoped_lock<mutex> lock{ _mutex };
        _schedule.endWait();
        return bReceived;
    }

    void NetEndpoint::wake()
    {
        INetTransport* pTransport = nullptr;
        {
            scoped_lock<mutex> lock{ _mutex };
            pTransport = _pTransport;
        }
        if ( pTransport == nullptr )
        {
            // 전송 없이 자는 스레드는 전송 대신 이 워드에서 잠든다. 잠들기 전에 와도 워드가 올라 있어 다음 대기가 바로 돌아온다.
            _idleWake.store( 1, std::memory_order_release );
            Futex::wakeAll( _idleWake );
            return;
        }
        wakeTransport( pTransport );
    }

    void NetEndpoint::UpdateSchedule::requestWake( MonotonicNanoseconds dueTime )
    {
        if ( dueTime >= _nextUpdateTime )
            return; // 이미 그 전에 깬다 — 메시지마다 깨우지 않는다
        _nextUpdateTime = dueTime;
        if ( _bWaiting == SW_TRUE )
            _bWakeRequested = SW_TRUE;
    }

    bool NetEndpoint::UpdateSchedule::consumeWakeRequest()
    {
        const bool bRequested = _bWakeRequested == SW_TRUE;
        _bWakeRequested       = SW_FALSE;
        return bRequested;
    }

    Duration NetEndpoint::UpdateSchedule::beginWait( MonotonicNanoseconds now, Duration maxWait )
    {
        _bWaiting = SW_TRUE; // 이 앞에 앞당긴 것은 아래의 잘 시간에 이미 들어갔다
        return computeWait( now, _nextUpdateTime, maxWait );
    }

    void NetEndpoint::UpdateSchedule::endWait()
    {
        _bWaiting       = SW_FALSE;
        _bWakeRequested = SW_FALSE;
    }

    void NetEndpoint::wakeTransport( INetTransport* pTransport )
    {
        if ( pTransport != nullptr )
            pTransport->wake();
    }

    void NetEndpoint::update( MonotonicNanoseconds now )
    {
        [[maybe_unused]] const uint32 depth = _updateDepth.fetch_add( 1, std::memory_order_acq_rel );
        SW_ASSERT( depth == 0 && "NetEndpoint::update called from two threads at once" );
        _updateThread.assertHeld(); // 한 번에 한 스레드만 update 를 돈다(위 단언) — 그 스레드가 update 스레드 역할이다
        INetTransport* pTransport = nullptr;
        {
            scoped_lock<mutex> lock{ _mutex };
            pTransport = _pTransport;
        }
        if ( pTransport != nullptr )
        {
            // 1) 받기(잠금 밖). 받은 버퍼는 다시 쓴다.
            pTransport->update( now );
            int32 receivedCount = 0;
            while ( receivedCount < kMaxDatagramPerUpdate )
            {
                const int32 wantCount = kMaxDatagramPerUpdate - receivedCount < kReceiveBatchSize ? kMaxDatagramPerUpdate - receivedCount : kReceiveBatchSize;
                if ( static_cast<int32>( _listReceived.size() ) < receivedCount + wantCount )
                    _listReceived.resize( static_cast<size_t>( receivedCount ) + static_cast<size_t>( wantCount ) );
                const int32 gotCount = pTransport->receiveBatch( _listReceived.data() + receivedCount, wantCount );
                if ( gotCount <= 0 )
                    break;
                receivedCount += gotCount;
            }
            // 2) 처리, 타임아웃, 보낼 패킷 생성(잠금 안). 받은 것은 일괄 받기 크기(`kReceiveBatchSize`)씩 잠금을 따로 잡아 처리한다 —
            //    복호까지 512 개를 한 잠금에서 하면 그동안 게임 스레드 · 복제 워커의 `send` 가 모두 기다린다(감사 N-8). 묶음 사이에 그들이 끼어든다.
            //    암호화 데이터는 잠금 안에서 슬롯 · 연결 값만 확인하고, 잠금을 놓고 열고(AEAD — 패킷마다 가장 무거운 일), 다시 잠금을 잡아 연결에 넘긴다.
            {
                scoped_lock<mutex> lock{ _mutex };
                updateDebugHold( now );
                for ( const ClosedReceiveCryptEntry& closed : _listClosedReceiveCrypt )
                {
                    _opener.releaseKey( closed );
                }
                _listClosedReceiveCrypt.clear();
            }
            for ( int32 first = 0; first < receivedCount; first += kReceiveBatchSize )
            {
                const int32 last       = MathUtil::min( receivedCount, first + kReceiveBatchSize );
                uint32      protocolID = 0;
                {
                    const ScopedDeferredLog deferredLog;
                    scoped_lock<mutex>      lock{ _mutex };
                    protocolID = _outgoing.getPacketProtocolID();
                    for ( int32 index = first; index < last; ++index )
                    {
                        handlePacket( now, _listReceived[static_cast<size_t>( index )] );
                    }
                }
                if ( _opener.getSealed().empty() )
                    continue;
                _opener.open( protocolID );
                const ScopedDeferredLog deferredLog;
                scoped_lock<mutex>      lock{ _mutex };
                for ( SealedDatagram& sealed : _opener.getSealed() )
                {
                    handleOpenedPacket( now, sealed );
                }
                _opener.clear(); // 연결이 메시지를 제 버퍼로 옮겼다 — 평문을 다음 update 까지 들고 있지 않는다
            }
            vector<NetAddress> listHandshakeComplete;
            {
                const ScopedDeferredLog deferredLog;
                scoped_lock<mutex>      lock{ _mutex };
                updateSlots( now );
                takePending( _flushBatch, _listDeliver );
                listHandshakeComplete.swap( _listHandshakeComplete );
            }
            for ( const NetAddress& remote : listHandshakeComplete ) // 잠금 밖 — 스트림 전송은 자기 잠금을 쥔다
            {
                pTransport->markHandshakeComplete( remote );
            }
            // 3) 보내기와 비동기 연결 결과 전달(잠금 밖).
            sendTakenBatch( pTransport, _flushBatch, _listDeliver );
        }
        _updateDepth.fetch_sub( 1, std::memory_order_acq_rel );
    }

    void NetEndpoint::updateSlots( MonotonicNanoseconds now )
    {
        // 기한이 된 연결만 본다(감사 N-8). 기한은 다녀간 뒤 `computeNextDueTime` 이 정하고, 받은 패킷 · 넣은 메시지가 `markDue` 로 앞당긴다.
        // 언리얼은 틱마다 모든 연결을 `TickFlush` 하고, 여기서는 보낼 시각 · 타임아웃이 된 것만 돈다 — 깨어날 때마다 정원 N 을 훑지 않는다.
        _slotTable.collectDueSlots( now, _listDueSlot );
        _slotVisitCount.add( static_cast<uint64>( _listDueSlot.size() ) );
        for ( const int32 index : _listDueSlot )
        {
            NetEndpointSlot& slot = _slotTable.get( index );
            switch ( slot._state )
            {
                case NetConnectionState::Connecting:
                {
                    if ( slot._connectStartTime == MonotonicNanoseconds::min() )
                        slot._connectStartTime = now;
                    if ( now - slot._connectStartTime > _settings._connectTimeout )
                    {
                        closeSlot( index, NetDisconnectReason::Timeout, false );
                        break;
                    }
                    if ( now - slot._lastSendTime >= _settings._connectRetryInterval ) // 보낸 적이 없으면(min()) 차가 가장 긴 길이로 포화한다
                    {
                        // 챌린지를 받았으면 응답을, 아니면 요청을 다시 보낸다.
                        if ( slot._serverSalt != 0 )
                        {
                            sendChallengeResponse( slot );
                        }
                        else
                        {
                            _outgoing.sendControl( slot, PacketType::ConnectRequest, slot._clientSalt,
                                                   ( static_cast<uint64>( _settings._gameID ) << 32 ) | _outgoing.getPacketProtocolID() );
                        }
                        slot._lastSendTime = now;
                    }
                    break;
                }
                case NetConnectionState::Connected:
                case NetConnectionState::Disconnecting:
                {
                    if ( now - slot._lastReceiveTime > computeTimeout( slot, _settings._timeout ) )
                    {
                        closeSlot( index, NetDisconnectReason::Timeout, false );
                        break;
                    }
                    if ( slot._connection->hasReliableSendTimedOut( now, computeTimeout( slot, _settings._reliableTimeout ) ) )
                    {
                        closeSlot( index, NetDisconnectReason::ReliableTimeout, true );
                        break;
                    }
                    if ( slot._state == NetConnectionState::Disconnecting )
                    {
                        if ( slot._lingerDeadline == MonotonicNanoseconds::min() )
                            slot._lingerDeadline = now + slot._linger;
                        if ( slot._connection->getPendingReliableCount() == 0 || now >= slot._lingerDeadline )
                        {
                            closeSlot( index, NetDisconnectReason::Requested, true );
                            break;
                        }
                    }
                    // 보낼 것이 있으면 `_sendInterval` 마다, 없으면 `_keepAliveInterval` 마다만 보낸다(연결 유지, RTT, 상대의 확인용). 대역폭 토큰을 다 썼으면
                    // 메시지는 기다리고 확인할 것만 "보낼 것"으로 센다.
                    refillSendCredit( now, slot );
                    const bool     bCanCarry     = slot._sendCredit > 0.0;
                    const bool     bHasData      = bCanCarry ? slot._connection->hasDataToSend( now ) : slot._connection->isAckPending();
                    const Duration timeSinceSend = now - slot._lastSendTime; // 보낸 적이 없으면(min()) 가장 긴 길이로 포화한다
                    const bool     bDue          = timeSinceSend >= _settings._sendInterval && ( timeSinceSend >= _settings._keepAliveInterval || bHasData );
                    if ( bDue == false )
                        break;
                    sendPayload( now, slot );
                    // 토큰이 남고 실을 것이 더 있으면 같은 전송에서 더 보낸다. 큰 신뢰 메시지나 몰린 스냅샷의 전송 속도는 대역폭 상한이 정한다.
                    for ( int32 packetCount = 1; packetCount < kMaxPacketsPerSend && slot._sendCredit > 0.0 && slot._connection->hasDataToSend( now );
                          ++packetCount )
                    {
                        sendPayload( now, slot );
                    }
                    break;
                }
                case NetConnectionState::Disconnected:
                {
                    break;
                }
            }
            if ( slot._state != NetConnectionState::Disconnected )
                _slotTable.setDueTime( index, computeNextDueTime( now, slot, _settings, computeTimeout( slot, _settings._timeout ) ) );
        }
        // 디버거 확인 시각은 넣지 않는다 — 그 비트는 데이터 패킷에만 실리고, 연결이 있으면 유지 간격마다 돈다.
        _schedule.setNextUpdateTime( _slotTable.getNextDueTime() );
    }

    MonotonicNanoseconds NetEndpoint::computeNextDueTime( MonotonicNanoseconds now, const NetEndpointSlot& slot, const NetEndpointDesc& settings, Duration timeout )
    {
        if ( slot._lastSendTime == MonotonicNanoseconds::min() )
            return now; // 아직 보낸 적이 없다 — 다음 갱신에서 다시 본다
        if ( slot._state == NetConnectionState::Connecting )
            return MathUtil::min( slot._connectStartTime + settings._connectTimeout, slot._lastSendTime + settings._connectRetryInterval );
        // 한가한(보낼 것 · 확인할 것 · 확인을 기다리는 신뢰 메시지가 없는) 연결은 유지 간격, 아니면 보내기 간격마다 본다.
        // 신뢰 메시지의 재전송 시각과 토큰 충전은 시계로만 오므로, 그것이 남아 있는 동안은 보내기 간격마다 다시 묻는다.
        const bool                 bIdle     = slot._connection->hasDataToSend( now ) == false && slot._connection->getPendingReliableCount() == 0;
        const Duration             interval  = bIdle ? MathUtil::max( settings._sendInterval, settings._keepAliveInterval ) : settings._sendInterval;
        const MonotonicNanoseconds sendAt    = slot._lastSendTime + interval;
        const MonotonicNanoseconds timeoutAt = slot._lastReceiveTime + timeout;
        if ( slot._state == NetConnectionState::Disconnecting )
            return MathUtil::min( MathUtil::min( sendAt, timeoutAt ), slot._lingerDeadline == MonotonicNanoseconds::min() ? now : slot._lingerDeadline );
        return MathUtil::min( sendAt, timeoutAt );
    }

    void NetEndpoint::handlePacket( MonotonicNanoseconds now, const NetReceivedDatagram& datagram )
    {
        const uint8* pData = datagram._buffer.data();
        const int32  size  = static_cast<int32>( datagram._buffer.size() );
        ByteReader   header( pData, size > 0 ? static_cast<size_t>( size ) : 0 ); // 머리가 모자라면 0 을 읽고, 아래 길이 검사가 먼저 거절한다
        const uint32 headerID        = header.readUint32();
        const uint32 checksum        = header.readUint32();
        const bool   bRejectedPacket = size <= NetEndpointInternal::kHeaderSize || ( headerID != _outgoing.getPacketProtocolID() && headerID != NetProtocol::kHandshakeID ) ||
                                       checksum != computePacketChecksum( headerID, pData + NetEndpointInternal::kHeaderSize, size - NetEndpointInternal::kHeaderSize );
        if ( bRejectedPacket )
        {
            ++_counters._rejectedPacketCount; // 다른 버전, 다른 게임, 깨진 패킷.
            return;
        }
        BitReader        reader( pData + NetEndpointInternal::kHeaderSize, size - NetEndpointInternal::kHeaderSize );
        const PacketType type = static_cast<PacketType>( reader.readBits( NetEndpointInternal::kTypeBits ) );
        if ( type >= PacketType::Count || isHandshakeFramed( type ) != ( headerID == NetProtocol::kHandshakeID ) )
        {
            ++_counters._rejectedPacketCount;
            return;
        }
        ReplyAllowance        reply( datagram );
        const optional<int32> slotIndex = _slotTable.findByAddress( reply.getAddress() );
        if ( slotIndex.has_value() )
            _slotTable.markDue( *slotIndex ); // 받은 것이 확인 · 응답 · 상태를 바꿨을 수 있다 — 이번 갱신에서 그 슬롯을 본다
        if ( isEncrypted() && isSealed( type ) )
        {
            queueSealedPacket( now, type, std::move( reply ), slotIndex, pData + NetEndpointInternal::kHeaderSize, size - NetEndpointInternal::kHeaderSize );
            return;
        }
        if ( type == PacketType::Payload )
        {
            handlePayloadPacket( now, reply, slotIndex, reader );
            return;
        }
        ControlPacket packet{ reply, now, slotIndex };
        packet._valueA = reader.readBits64( BitMath::kUint64Bits );
        if ( type != PacketType::Disconnect )
            packet._valueB = reader.readBits64( BitMath::kUint64Bits );
        if ( reader.hasFailed() )
        {
            ++_counters._rejectedPacketCount;
            return;
        }
        handleControlPacket( type, packet, reader );
    }

    void NetEndpoint::handlePayloadPacket( MonotonicNanoseconds now, ReplyAllowance& inoutReply, const optional<int32> slotIndex, BitReader& reader )
    {
        const uint32     token = reader.readBits( BitMath::kUint32Bits );
        NetEndpointSlot* pSlot = slotIndex.has_value() ? &_slotTable.get( *slotIndex ) : nullptr;
        if ( acceptPayloadToken( now, inoutReply, PacketType::Payload, pSlot, token, false ) == false )
            return;
        readConnectionPacket( now, *pSlot, reader );
        if ( pSlot->_connection->hasReceiveOverflowed() )
            closeSlot( *slotIndex, NetDisconnectReason::ReceiveOverflow, true );
    }

    void NetEndpoint::readConnectionPacket( MonotonicNanoseconds now, NetEndpointSlot& slot, BitReader& reader )
    {
        const uint8 bRemoteDebugHold = reader.readBits( 1 ) != 0 ? SW_TRUE : SW_FALSE;
        if ( slot._connection->readPacket( now, reader ) == false )
            return;
        slot._lastReceiveTime  = now;
        slot._bRemoteDebugHold = bRemoteDebugHold;
    }

    void NetEndpoint::handleControlPacket( PacketType type, const ControlPacket& packet, BitReader& reader )
    {
        const optional<int32> slotIndex = packet._slotIndex;
        switch ( type )
        {
            case PacketType::ConnectRequest:
            {
                handleConnectRequest( packet );
                return;
            }
            case PacketType::Challenge:
            {
                if ( _role == NetPeerRole::Server || slotIndex.has_value() == false )
                    return;
                NetEndpointSlot& slot = _slotTable.get( *slotIndex );
                if ( slot._state != NetConnectionState::Connecting || packet._valueA != slot._clientSalt )
                    return;
                slot._serverSalt = packet._valueB;
                sendChallengeResponse( slot );
                slot._lastSendTime = packet._now;
                return;
            }
            case PacketType::ChallengeResponse:
            {
                handleChallengeResponse( packet, reader );
                return;
            }
            case PacketType::Accepted:
            {
                if ( _role == NetPeerRole::Server || slotIndex.has_value() == false )
                    return;
                NetEndpointSlot& slot = _slotTable.get( *slotIndex );
                if ( slot._state != NetConnectionState::Connecting || packet._valueB != slot._serverSalt )
                    return;
                if ( slot._security != nullptr && acceptSecureAccepted( reader, slot, *slotIndex, static_cast<uint32>( packet._valueA ) ) == false )
                    return; // 키 확인이 틀렸다. 연결은 그 함수 안에서 닫았다.
                if ( slot._security != nullptr )
                    _opener.installKey( *slotIndex, slot );
                slot._state           = NetConnectionState::Connected;
                slot._lastReceiveTime = packet._now;
                slot._lastSendTime    = MonotonicNanoseconds::min();
                slot._connection->setFlowIdentity( slot.getConnectionToken(), NetPeerRole::Client ); // 트레이스 흐름 id(`NetFlowLog`)의 연결 신원
                _client.accept( static_cast<int32>( packet._valueA ) );
                _listEvent.push_back( NetEndpointEvent{ 0, NetDisconnectReason::None, NetEndpointEvent::Type::Connected } );
                return;
            }
            case PacketType::Denied:
            {
                if ( _role == NetPeerRole::Server || slotIndex.has_value() == false )
                    return;
                const NetEndpointSlot& slot = _slotTable.get( *slotIndex );
                if ( slot._state != NetConnectionState::Connecting || packet._valueB != slot._clientSalt )
                    return; // 이 요청에 대한 거절이 아니다(옛 요청이나 위조).
                const NetDisconnectReason reason = NetEndpointInternal::readDeniedReason( packet._valueA );
                if ( reason != NetDisconnectReason::ServerFull )
                {
                    // 엔드포인트 잠금 안이다 — `update` 의 ScopedDeferredLog 가 잠금을 놓은 뒤에 쓴다
                    SW_LOG_WARNING_ID( "Net.ServerRefused", "NetEndpoint: server %# refused the connection (%#) — it speaks protocol 0x%08x, this client 0x%08x (game 0x%08x)",
                                       packet._reply.getAddress().toString().c_str(), EnumNameCache::getEnumName( reason ), static_cast<uint32>( packet._valueA >> 32 ), _outgoing.getPacketProtocolID(), _settings._gameID );
                }
                closeSlot( *slotIndex, reason, false );
                return;
            }
            case PacketType::Disconnect:
            {
                if ( slotIndex.has_value() && packet._valueA == _slotTable.get( *slotIndex ).getConnectionToken() )
                    closeSlot( *slotIndex, NetDisconnectReason::Remote, false );
                return;
            }
            case PacketType::Payload:
            case PacketType::PathProbe: // 평문 방식은 주소를 옮기지 않는다
            case PacketType::Count:
            {
                return;
            }
        }
    }

    void NetEndpoint::handleConnectRequest( const ControlPacket& packet )
    {
        if ( _role == NetPeerRole::Client )
            return;
        const uint32 requestProtocolID = static_cast<uint32>( packet._valueB );
        if ( requestProtocolID != _outgoing.getPacketProtocolID() )
        {
            const uint32        requestGameID = static_cast<uint32>( packet._valueB >> 32 );
            NetDisconnectReason reason        = requestGameID == _settings._gameID ? NetDisconnectReason::VersionMismatch : NetDisconnectReason::Rejected;
            // 같은 게임, 같은 버전인데 기능 마스크만 다르면 한쪽만 암호화나 토큰 결속을 켠 것이다.
            for ( uint32 mask = 0; reason == NetDisconnectReason::VersionMismatch && mask <= static_cast<uint32>( NetProtocolFeature::AllMask ); ++mask )
            {
                if ( NetProtocol::makeProtocolID( _settings._gameID, _settings._wireVersion, static_cast<NetProtocolFeature>( mask ) ) == requestProtocolID )
                    reason = NetDisconnectReason::SecurityMismatch;
            }
            ++_mismatchLogCount;
            if ( ( _mismatchLogCount & ( _mismatchLogCount - 1 ) ) == 0 )
            {
                // 엔드포인트 잠금 안이다 — `update` 의 ScopedDeferredLog 가 잠금을 놓은 뒤에 쓴다
                SW_LOG_WARNING_ID( "Net.ConnectionRefused",
                                   "NetEndpoint: refused a connection from %# (%#) — it speaks protocol 0x%08x (game 0x%08x), this server 0x%08x (game 0x%08x); %# such requests so far",
                                   packet._reply.getAddress().toString().c_str(), EnumNameCache::getEnumName( reason ), requestProtocolID, requestGameID, _outgoing.getPacketProtocolID(), _settings._gameID, _mismatchLogCount );
            }
            _outgoing.replyDenied( packet._reply, reason, packet._valueA );
            return;
        }
        if ( packet._slotIndex.has_value() )
        {
            // 이 주소는 이미 연결돼 있다. 같은 솔트면 늦게 온 중복이고(수락을 잃은 클라이언트는 요청이 아니라 챌린지 응답을 되풀이한다),
            // 다르면 새로 시작한 클라이언트다 — 옛 연결이 끝날 때까지 답하지 않는다. 암호화 방식의 수락은 요청보다 커서 요청의 몫으로는 답할 수도 없다.
            return;
        }
        if ( _slotTable.findFreeSlot().has_value() == false )
        {
            // 게임 스레드가 끊김을 꺼내면 곧 빈다 — 가득 참으로 거절하지 않고 답하지 않는다(클라이언트가 재요청 간격마다 다시 묻는다).
            // 끊고 바로 다시 붙는 클라이언트가 자기 옛 슬롯이 놓이기 전에 도착해 ServerFull 로 끝나던 경쟁이다.
            if ( _slotTable.countReleasePending() == 0 )
                _outgoing.replyDenied( packet._reply, NetDisconnectReason::ServerFull, packet._valueA );
            return;
        }
        // 슬롯을 할당하지 않고 챌린지 값만 돌려준다. 그 값은 이 주소로 보낸 패킷에만 있으므로, 되돌려 준 응답이 와야 주소가 진짜임이 확인된다.
        _outgoing.replyControl( packet._reply, PacketType::Challenge, packet._valueA, _challenge.makeToken( packet._reply.getAddress(), packet._valueA, packet._now ) );
    }

    void NetEndpoint::handleChallengeResponse( const ControlPacket& packet, BitReader& reader )
    {
        if ( _role == NetPeerRole::Client )
            return;
        if ( packet._slotIndex.has_value() )
        {
            // 이미 연결됐다. 수락을 받지 못한 클라이언트가 응답을 되풀이한 경우다. 확장 바이트(공개 키와 토큰)는 다시 읽지 않고, 보관해 둔 키 확인 태그로 같은 수락을 보낸다.
            // 슬롯 수명은 늘리지 않는다. 응답은 인증 없는 평문이고 솔트가 선에 보여, 엿본 응답을 옛 주소로 되풀이하면 끊긴 연결의 슬롯이 타임아웃 없이 산다.
            const NetEndpointSlot& slot = _slotTable.get( *packet._slotIndex );
            if ( slot._clientSalt == packet._valueA && slot._serverSalt == packet._valueB )
                replyAccepted( packet._reply, *packet._slotIndex );
            return;
        }
        // 챌린지 값을 다시 만들어 비교한다. 이번 윈도우나 바로 앞 윈도우에서 만든 값만 유효하다(5~10초).
        if ( _challenge.isTokenValid( packet._reply.getAddress(), packet._valueA, packet._valueB, packet._now ) == false )
        {
            ++_counters._rejectedPacketCount; // 위조되었거나 만료된 응답.
            return;
        }
        ConsumedChallenge* pConsumed = _consumedTable.find( packet._now, packet._valueB );
        const bool         bRecheck  = pConsumed != nullptr && pConsumed->_recheckTime.has_value() && packet._now >= *pConsumed->_recheckTime;
        if ( pConsumed != nullptr && bRecheck == false )
        {
            // 이미 키 교환까지 간 응답을 되풀이했다(닫힌 연결의 응답을 엿본 쪽, 거절을 잃은 클라이언트). 다시 계산하지 않고, 거절로 끝났으면 같은 거절만 다시 보낸다.
            ++_counters._rejectedPacketCount;
            if ( pConsumed->_deniedReason != NetDisconnectReason::None )
                _outgoing.replyDenied( packet._reply, pConsumed->_deniedReason, packet._valueA );
            return;
        }
        const optional<int32> freeSlot = _slotTable.findFreeSlot();
        if ( freeSlot.has_value() == false )
        {
            if ( _slotTable.countReleasePending() == 0 ) // 곧 빌 슬롯이 있으면 답하지 않는다 — 클라이언트가 응답을 다시 보낸다(`handleConnectRequest` 와 같다)
                _outgoing.replyDenied( packet._reply, NetDisconnectReason::ServerFull, packet._valueA );
            return;
        }
        const NetAddress& remote         = packet._reply.getAddress();
        const bool        bRemoteLimited = _settings._maxConnectionsPerRemote > 0 && remote.isLoopback() == false;
        if ( bRemoteLimited && _slotTable.countLiveFromRemote( remote ) >= _settings._maxConnectionsPerRemote )
        {
            _outgoing.replyDenied( packet._reply, NetDisconnectReason::ServerFull, packet._valueA );
            return;
        }
        const int32 freeIndex = *freeSlot;
        // 여기서부터 키 교환 · 증명 확인을 하므로 챌린지를 먼저 쓴다. 거절된 응답도 같은 챌린지로 계산을 되풀이시키지 못한다.
        // 위의 거절(빈 슬롯 없음 · 주소당 상한)은 계산이 없어 쓰지 않는다. 곧 빌 슬롯을 기다리는 클라이언트는 같은 응답을 다시 보낸다.
        // 인증기가 보류한 응답은 이미 쓴 기록으로 다시 묻는다.
        ConsumedChallenge& consumed = bRecheck ? *pConsumed : _consumedTable.consume( packet._now, packet._valueB );
        consumed._recheckTime.reset();
        // 암호화 방식에서는 주소가 확인된(챌린지를 통과한) 응답에만 X25519 를 계산한다. 토큰 결속이면 증명이 맞아야 슬롯을 할당한다.
        unique_ptr<NetSlotSecurity> security;
        uint64                      principalID = 0;
        if ( isEncrypted() && acceptSecureResponse( reader, packet, consumed, security, principalID ) == false )
            return; // 거절은 그 함수 안에서 이미 보냈다.
        NetEndpointSlot& slot = _slotTable.get( freeIndex );
        slot                  = NetEndpointSlot{};
        slot._clientSalt      = packet._valueA;
        slot._serverSalt      = packet._valueB;
        // 연결 값(아래 32 비트)이 살아 있는 다른 연결과 겹치면 열지 않는다. 열면 주소가 바뀐 이 연결의 패킷을 옛 연결의 슬롯이 받아 버린다.
        // 클라이언트는 다시 접속할 때 새 솔트를 고르므로 거절이 끝난 연결을 되살리지 않는다.
        if ( _slotTable.bindToken( freeIndex ) == false )
        {
            slot = NetEndpointSlot{};
            // 상대가 솔트를 골라 몇 번이고 일으킬 수 있으므로 한 번만 알린다
            if ( LogOnce::tryClaim( LogOnce::Type::CallSite, LogOnce::makeSiteKey() ) )
            {
                // 엔드포인트 잠금 안이다 — `update` 의 ScopedDeferredLog 가 잠금을 놓은 뒤에 쓴다
                SW_LOG_WARNING_ID( "Net.ConnectionRefused", "NetEndpoint: refused a connection from %# — its connection token collides with a live connection (further ones are not logged)",
                                   packet._reply.getAddress().toString().c_str() );
            }
            denyConsumedResponse( packet, consumed, NetDisconnectReason::Rejected );
            return;
        }
        consumed._bOpenedSlot = true;
        _slotTable.bindAddress( freeIndex, packet._reply.getAddress() );
        _slotTable.open( freeIndex, NetConnectionState::Connected );
        slot._lastReceiveTime = packet._now;
        slot._lastSendTime    = MonotonicNanoseconds::min();
        slot._connection->setFlowIdentity( slot.getConnectionToken(), NetPeerRole::Server ); // 트레이스 흐름 id(`NetFlowLog`)의 연결 신원
        slot._security    = std::move( security );
        slot._principalID = principalID;
        // 키 확인 태그는 서버에서 클라이언트로 가는 키로 빈 데이터를 봉인한 값이다. 수락을 다시 보낼 때도 같은 태그를 쓴다.
        if ( slot._security != nullptr )
        {
            (void)NetPacketSealer::sealKeyConfirmTag( *slot._security, static_cast<uint32>( freeIndex ), slot._serverSalt ); // 실패하면 0 태그라 클라이언트가 키 확인에서 끊는다.
            _opener.installKey( freeIndex, slot );
        }
        _listEvent.push_back( NetEndpointEvent{ freeIndex, NetDisconnectReason::None, NetEndpointEvent::Type::Connected } );
        _listHandshakeComplete.push_back( packet._reply.getAddress() );
        replyAccepted( packet._reply, freeIndex );
    }

    void NetEndpoint::queueSealedPacket( MonotonicNanoseconds now, PacketType type, ReplyAllowance&& reply, optional<int32> slotIndex, const uint8* pBody, int32 bodySize )
    {
        // 본문 형식은 [종류와 0][연결 값 4바이트][패킷 번호 8바이트][AEAD + 태그]다. 바이트 정렬이므로 BitReader 를 거치지 않는다.
        ByteReader   body( pBody, bodySize > 0 ? static_cast<size_t>( bodySize ) : 0 );
        const uint32 token = body.skipBytes( 1 ) ? body.readUint32() : 0u; // 모자라면 0 — 아래 연결 토큰과 맞지 않아 버린다
        // 주소의 슬롯이 이 연결이 아니면 연결 값으로 찾는다 — 상대의 주소가 바뀌었을 수 있다. 진짜인지는 여는 것이 가린다.
        const bool bOtherAddress = _role == NetPeerRole::Server && ( slotIndex.has_value() == false || static_cast<uint32>( _slotTable.get( *slotIndex ).getConnectionToken() ) != token );
        if ( bOtherAddress )
        {
            slotIndex = _slotTable.findByToken( token );
            if ( slotIndex.has_value() )
                _slotTable.markDue( *slotIndex );
        }
        NetEndpointSlot* pSlot = slotIndex.has_value() ? &_slotTable.get( *slotIndex ) : nullptr;
        if ( acceptPayloadToken( now, reply, type, pSlot, token, true ) == false )
            return;
        SealedDatagram sealed{ std::move( reply ) };
        sealed._pBody           = pBody;
        sealed._bodySize        = bodySize;
        sealed._slotIndex       = *slotIndex;
        sealed._connectionToken = pSlot->getConnectionToken();
        sealed._type            = type;
        _opener.add( std::move( sealed ) );
    }

    void NetEndpoint::SealedPacketOpener::open( uint32 protocolID )
    {
        // 그사이 다른 스레드가 연결을 닫아도 키는 다음 `update` 가 지우므로 여기서 쓰는 키가 사라지지 않고, 닫힌 연결의 평문은 `handleOpenedPacket` 이 연결 값을 보고 버린다.
        for ( SealedDatagram& sealed : _listSealed )
        {
            const size_t index  = static_cast<size_t>( sealed._slotIndex );
            const bool   bKeyed = index < _listReceiveCrypt.size() && _listReceiveCrypt[index]._connectionToken == sealed._connectionToken &&
                                  _listReceiveCrypt[index]._context._aead != nullptr;
            if ( bKeyed == false )
                continue;
            const size_t plainStart = _openedBytes.size();
            sealed._result          = NetPacketSealer::open( _listReceiveCrypt[index]._context, protocolID, sealed._pBody, sealed._bodySize, _openedBytes );
            sealed._plainOffset     = static_cast<int32>( plainStart );
            sealed._plainSize       = static_cast<int32>( _openedBytes.size() - plainStart );
        }
    }

    void NetEndpoint::SealedPacketOpener::clear()
    {
        _listSealed.clear();
        _openedBytes.secureZero();
    }

    void NetEndpoint::SealedPacketOpener::installKey( int32 slotIndex, NetEndpointSlot& slot )
    {
        const size_t index = static_cast<size_t>( slotIndex );
        if ( _listReceiveCrypt.size() <= index )
            _listReceiveCrypt.resize( index + 1 );
        ReceiveCryptSlot&       entry   = _listReceiveCrypt[index];
        NetReceiveCryptContext& receive = slot._security->_receive;
        entry._context.secureZero(); // 아직 지우지 못한 옛 연결의 키(닫힘을 남긴 뒤 다음 update 전)
        entry._context._aead = std::move( receive._aead );
        Memory::copy( entry._context._arrIv, receive._arrIv, sizeof( entry._context._arrIv ) );
        entry._connectionToken = slot.getConnectionToken();
        receive.secureZero(); // 슬롯에는 보내는 쪽만 남는다 — 다른 스레드가 슬롯을 닫아도 받는 키는 건드리지 않는다
    }

    void NetEndpoint::SealedPacketOpener::releaseKey( const ClosedReceiveCryptEntry& closed )
    {
        const size_t index = static_cast<size_t>( closed._slotIndex );
        if ( index >= _listReceiveCrypt.size() || _listReceiveCrypt[index]._connectionToken != closed._connectionToken )
            return;
        _listReceiveCrypt[index]._context.secureZero();
        _listReceiveCrypt[index]._connectionToken = 0;
    }

    void NetEndpoint::handleOpenedPacket( MonotonicNanoseconds now, SealedDatagram& sealed )
    {
        const int32 slotIndex       = sealed._slotIndex;
        const bool  bSameConnection = _slotTable.isValid( slotIndex ) && _slotTable.get( slotIndex ).isEstablished() &&
                                      _slotTable.get( slotIndex ).getConnectionToken() == sealed._connectionToken;
        if ( bSameConnection == false || sealed._result.has_value() == false )
        {
            ++_counters._rejectedPacketCount; // 연 사이에 닫혔거나 다른 연결이 그 슬롯을 받았다.
            return;
        }
        switch ( *sealed._result )
        {
            case NetPacketSealer::OpenResult::Opened:
            {
                break;
            }
            case NetPacketSealer::OpenResult::Malformed:
            {
                ++_counters._rejectedPacketCount;
                return;
            }
            case NetPacketSealer::OpenResult::Replayed:
            {
                ++_counters._replayRejectedCount;
                return;
            }
            case NetPacketSealer::OpenResult::AuthenticationFailed:
            {
                ++_counters._authenticationFailureCount; // 변조이므로 세고 버린다. 연결은 유지한다.
                return;
            }
        }
        NetEndpointSlot& slot = _slotTable.get( slotIndex );
        if ( sealed._type == PacketType::Disconnect )
        {
            if ( sealed._plainSize == 0 )
                closeSlot( slotIndex, NetDisconnectReason::Remote, false );
            return;
        }
        if ( sealed._type == PacketType::PathProbe )
        {
            handlePathProbe( slotIndex, sealed._reply.getAddress(), _opener.getPlain( sealed ), sealed._plainSize );
            return;
        }
        BitReader plainReader( _opener.getPlain( sealed ), sealed._plainSize );
        readConnectionPacket( now, slot, plainReader );
        if ( _role == NetPeerRole::Server && sealed._reply.getAddress() != slot._address )
            probePath( now, slot, sealed._reply );
        if ( slot._connection->hasReceiveOverflowed() )
            closeSlot( slotIndex, NetDisconnectReason::ReceiveOverflow, true );
    }

    void NetEndpoint::probePath( MonotonicNanoseconds now, NetEndpointSlot& slot, ReplyAllowance& inoutReply )
    {
        const NetAddress& from       = inoutReply.getAddress();
        const bool        bSameProbe = slot._probeToken != 0 && slot._probeAddress == from;
        if ( slot._probeToken != 0 && now - slot._probeTime < _settings._connectRetryInterval )
            return;
        if ( bSameProbe == false ) // 왕복이 재요청 간격보다 길어도 앞서 보낸 확인의 답이 맞도록 같은 주소에는 같은 값을 쓴다
        {
            slot._probeAddress = from;
            slot._probeToken   = _challenge.nextSalt();
        }
        slot._probeTime = now;
        uint8 arrToken[sizeof( uint64 )]{};
        ByteOrderCodec::writeUint64( arrToken, slot._probeToken );
        if ( writeSealed( slot, PacketType::PathProbe, arrToken, static_cast<int32>( sizeof( arrToken ) ) ) )
            _outgoing.reply( inoutReply );
    }

    void NetEndpoint::handlePathProbe( int32 slotIndex, const NetAddress& from, const uint8* pPlain, int32 plainSize )
    {
        NetEndpointSlot& slot = _slotTable.get( slotIndex );
        if ( plainSize != static_cast<int32>( sizeof( uint64 ) ) )
        {
            ++_counters._rejectedPacketCount;
            return;
        }
        if ( _role == NetPeerRole::Client )
        {
            uint8 arrToken[sizeof( uint64 )]{};
            Memory::copy( arrToken, pPlain, sizeof( arrToken ) ); // 봉인 스크래치가 평문 버퍼와 겹치지 않게
            if ( writeSealed( slot, PacketType::PathProbe, arrToken, static_cast<int32>( sizeof( arrToken ) ) ) )
                _outgoing.send( slot );
            return;
        }
        // 그 주소가 이미 다른 연결이면 옮기지 않는다 — 주소 하나는 연결 하나다.
        const bool bConfirmed = slot._probeToken != 0 && slot._probeAddress == from && ByteReader( pPlain, static_cast<size_t>( plainSize ) ).readUint64() == slot._probeToken &&
                                _slotTable.findByAddress( from ).has_value() == false;
        if ( bConfirmed == false )
            return;
        SW_LOG_INFO_ID( "Net.ConnectionMoved", "NetEndpoint: connection %# moved from %# to %#", slotIndex, slot._address.toMaskedString().c_str(), from.toMaskedString().c_str() );
        _slotTable.unbindAddress( slotIndex );
        _slotTable.bindAddress( slotIndex, from );
        _listHandshakeComplete.push_back( from ); // 스트림이면 새 주소는 새 연결이다 — 그 연결의 핸드셰이크 기한도 푼다
        slot._probeToken   = 0;
        slot._sendThrottle = NetSendThrottle{}; // 새 경로다 — 옛 경로의 RTT · 속도를 쓰지 않는다(RFC 9000 9.4)
    }

    void NetEndpoint::addClosedReceiveCrypt( int32 slotIndex, const NetEndpointSlot& slot )
    {
        if ( slot._security != nullptr )
            _listClosedReceiveCrypt.push_back( ClosedReceiveCryptEntry{ slot.getConnectionToken(), slotIndex } );
    }

    void NetEndpoint::resetSlots( int32 slotCount )
    {
        for ( const NetSlotTable::LiveSlot& live : _slotTable.getLiveSlots() )
        {
            addClosedReceiveCrypt( live._slotIndex, _slotTable.get( live._slotIndex ) );
        }
        _slotTable.reset( slotCount );
    }

    void NetEndpoint::closeSlot( int32 slotIndex, NetDisconnectReason reason, bool bNotifyRemote )
    {
        NetEndpointSlot& slot = _slotTable.get( slotIndex );
        if ( slot._state == NetConnectionState::Disconnected )
            return;
        if ( bNotifyRemote && slot.isEstablished() )
        {
            // 끊김 알림은 유실될 수 있으므로 몇 번 보낸다(못 받아도 상대는 타임아웃으로 안다). 암호화 방식에서는 빈 평문을 봉인하므로, 엿본 솔트로 위조할 수 없다.
            for ( int32 repeat = 0; repeat < 3; ++repeat )
            {
                if ( slot._security == nullptr )
                    _outgoing.sendControl( slot, PacketType::Disconnect, slot.getConnectionToken(), 0 );
                else if ( slot._security->_bKeysReady == SW_TRUE && writeSealed( slot, PacketType::Disconnect, nullptr, 0 ) )
                    _outgoing.send( slot );
            }
            const vector_reference<const uint8> notification = _outgoing.findLastDatagram( slot._address );
            if ( notification.empty() == false ) // 비었으면 봉인 번호가 다 떨어져 알림을 만들지 못했다
                _closingTable.add( slot._address, static_cast<uint32>( slot.getConnectionToken() ), notification, _lastUpdateTime );
        }
        const bool bWasVisible = slot.isEstablished() || _role == NetPeerRole::Client;
        // 상대나 회선이 끝낸 연결은 받아 둔 메시지를 게임 스레드가 끊김 사건을 꺼낼 때까지 남긴다. 신뢰 메시지와 끊김 알림이 두 꺼내기 사이에 함께 닿으면,
        // 확인 응답까지 한 메시지가 게임에 닿지 않았다(상대는 전달된 것으로 알고 비우기를 끝냈다). 게임이 스스로 끊은 연결(`Requested`, 비우는 중)은
        // 그 뒤로 온 것을 넘기지 않는다 — `pollInbound` 가 Connected 만 꺼내는 것과 같다.
        const bool bKeepReceived = slot._state == NetConnectionState::Connected && reason != NetDisconnectReason::Requested;
        addClosedReceiveCrypt( slotIndex, slot ); // 받는 키는 `update` 스레드가 지운다
        _slotTable.unbindAddress( slotIndex );
        // 보인 끊김은 게임 스레드가 사건을 꺼낼 때까지 번호를 다시 주지 않는다(`releaseDisconnectedSlots`). Connected 는 늘 보인 끊김이다.
        if ( bKeepReceived )
            _slotTable.closeKeepingReceived( slotIndex );
        else
            _slotTable.close( slotIndex, bWasVisible );
        slot._bRemoteDebugHold = SW_FALSE;
        if ( slot._security != nullptr )
        {
            slot._security->_keys.secureZero();
            slot._security->_keyPair.secureZero();
            slot._security.reset();
        }
        if ( bWasVisible )
            _listEvent.push_back( NetEndpointEvent{ slotIndex, reason, NetEndpointEvent::Type::Disconnected } );
        if ( _role == NetPeerRole::Client )
            _client.close( reason );
    }

    void NetEndpoint::ClosingConnectionTable::initialize( Duration holdTime, Duration resendInterval )
    {
        _listRecord.clear();
        _holdTime       = holdTime;
        _resendInterval = resendInterval;
    }

    void NetEndpoint::ClosingConnectionTable::add( const NetAddress& address, uint32 connectionToken, vector_reference<const uint8> datagram, MonotonicNanoseconds now )
    {
        if ( _listRecord.size() >= kMaxClosingCount )
            _listRecord.erase( _listRecord.begin() );
        ClosingRecord record;
        record._datagram.assign( datagram.begin(), datagram.end() );
        record._address         = address;
        record._expireTime      = now + _holdTime;
        record._nextSendTime    = now + _resendInterval;
        record._connectionToken = connectionToken;
        _listRecord.push_back( std::move( record ) );
    }

    NetEndpoint::ClosingRecord* NetEndpoint::ClosingConnectionTable::findDue( const NetAddress& address, uint32 connectionToken, MonotonicNanoseconds now )
    {
        ClosingRecord* const pRecord = VectorUtil::findIf( _listRecord, [&address, connectionToken]( const ClosingRecord& record )
        { return record._connectionToken == connectionToken && record._address == address; } );
        const bool           bDue    = pRecord != nullptr && now < pRecord->_expireTime && now >= pRecord->_nextSendTime;
        return bDue ? pRecord : nullptr;
    }

    NetEndpoint::ConsumedChallenge* NetEndpoint::ConsumedChallengeTable::find( MonotonicNanoseconds now, uint64 token )
    {
        return VectorUtil::findIf( _listConsumed, [now, token]( const ConsumedChallenge& consumed )
        { return consumed._token == token && now < consumed._expireTime; } );
    }

    NetEndpoint::ConsumedChallenge& NetEndpoint::ConsumedChallengeTable::consume( MonotonicNanoseconds now, uint64 token )
    {
        (void)VectorUtil::removeIf( _listConsumed, [now]( const ConsumedChallenge& consumed )
        { return now >= consumed._expireTime; } );
        if ( _listConsumed.size() >= kMaxConsumedCount )
        {
            // 실패한 응답이 슬롯을 연 값을 밀어내지 못하게 그것부터 버린다. 밀려난 실패 값은 한 번 더 계산될 수 있지만 새 챌린지를 받는 것과 비용이 같다.
            const optional<size_t> failedIndex = VectorUtil::findIndexBy<&ConsumedChallenge::_bOpenedSlot>( _listConsumed, false );
            VectorUtil::removeAt( _listConsumed, failedIndex.value_or( 0 ) );
        }
        _listConsumed.push_back( ConsumedChallenge{ token, now + NetChallenge::kTimeStep * 2, NetDisconnectReason::None, false, nullopt } );
        return _listConsumed.back();
    }

    void NetEndpoint::denyConsumedResponse( const ControlPacket& packet, ConsumedChallenge& inoutConsumed, NetDisconnectReason reason )
    {
        inoutConsumed._deniedReason = reason;
        _outgoing.replyDenied( packet._reply, reason, packet._valueA );
    }

    int32 NetEndpoint::sendTo( NetSendTarget target, NetChannelType channel, const uint8* pData, int32 size, NetSendMode mode )
    {
        // 통지 메시지의 크기는 연결이 본다(`Net.NotifiedMessageSize` — 비신뢰 한 조각 상한).
        if ( mode._mode != NetSendMode::Mode::Notified && NetEndpointInternal::reportOversizeMessage( channel, pData, size ) )
            return 0;
        int32          sentCount = 0;
        INetTransport* pWake     = nullptr;
        {
            const ScopedDeferredLog deferredLog;
            scoped_lock<mutex>      lock{ _mutex };
            if ( target._type == NetSendTarget::Type::Connection )
            {
                sentCount = sendLocked( target._connectionID, channel, pData, size, mode ) ? 1 : 0;
            }
            else
            {
                const vector<NetSlotTable::LiveSlot>& listLive = _slotTable.getLiveSlots();
                // 뒤에서부터 돈다 — 창이 차 닫힌 연결(`sendLocked`)은 목록에서 빠지고 뒤 칸이 당겨지는데, 뒤 칸은 이미 보냈다.
                for ( size_t position = listLive.size(); position > 0; --position )
                {
                    const int32 index = listLive[position - 1]._slotIndex;
                    if ( index != target._connectionID && sendLocked( index, channel, pData, size, mode ) )
                        ++sentCount;
                }
            }
            pWake = _schedule.consumeWakeRequest() ? _pTransport : nullptr;
        }
        wakeTransport( pWake ); // 연결 수만큼이 아니라 한 번
        return sentCount;
    }

    bool NetEndpoint::sendLocked( int32 connectionID, NetChannelType channel, const uint8* pData, int32 size, NetSendMode mode )
    {
        NetEndpointSlot* pSlot         = _slotTable.findConnected( connectionID );
        const bool       bReliable     = NetProtocol::isReliable( channel );
        const bool       bChecksWindow = pSlot != nullptr && bReliable && mode._mode == NetSendMode::Mode::FailOnFull;
        if ( bChecksWindow && pSlot->_connection->isReliableBulkWindowFull( size ) )
            return false;
        const bool bNotified = mode._mode == NetSendMode::Mode::Notified;
        const bool bQueued   = pSlot != nullptr && ( bNotified ? pSlot->_connection->sendNotifiedMessage( pData, size, mode._notifyTag, mode._order ) : pSlot->_connection->sendMessage( channel, pData, size, mode._order ) );
        if ( bQueued )
        {
            _sentTypeStats.add( pData, size );
            _slotTable.markDue( connectionID );                                      // 보낼 것이 생겼다 — 다음 유지 시각을 기다리지 않는다
            _schedule.requestWake( pSlot->_lastSendTime + _settings._sendInterval ); // 보내기 간격이 차는 때 — 자는 네트워크 스레드가 그때 깬다
            return true;
        }
        const bool bCloseOnFull = pSlot != nullptr && bReliable && mode._mode == NetSendMode::Mode::CloseOnFull && pSlot->_connection->isReliableWindowFull( size );
        if ( bCloseOnFull )
        {
            SW_LOG_WARNING_ID( "Net.ReliableOverflow", "NetEndpoint: the reliable window of connection %# is full (the peer does not acknowledge) - closing it instead of dropping a reliable message",
                               connectionID );
            closeSlot( connectionID, NetDisconnectReason::ReliableOverflow, true );
        }
        return false;
    }

    void NetEndpoint::addSentTypeStats( NetMessageTypeStatsTable& outTable ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        outTable.addTable( _sentTypeStats );
    }

    void NetEndpoint::disconnect( int32 connectionID, NetLinger linger )
    {
        // 끊김 알림은 바로 보낸다(곧 엔드포인트를 없앨 수 있다). 이 스레드의 사본으로 잠금 밖에서 보낸다.
        OutgoingBatch           batch;
        vector<FinishedConnect> listFinished;
        INetTransport*          pTransport = nullptr;
        {
            scoped_lock<mutex> lock{ _mutex };
            if ( _slotTable.isValid( connectionID ) )
            {
                NetEndpointSlot& slot     = _slotTable.get( connectionID );
                const bool       bLinger  = slot.isEstablished() && linger.getTimeout() > Duration::zero() && slot._connection->getPendingReliableCount() > 0;
                const bool       bEarlier = slot._state == NetConnectionState::Disconnecting && slot._linger <= linger.getTimeout();
                if ( bLinger == false )
                {
                    closeSlot( connectionID, NetDisconnectReason::Requested, true );
                }
                else if ( bEarlier == false )
                {
                    slot._state          = NetConnectionState::Disconnecting;
                    slot._linger         = linger.getTimeout();
                    slot._lingerDeadline = MonotonicNanoseconds::min();
                    _slotTable.markDue( connectionID );
                    _schedule.requestWake( slot._lastSendTime + _settings._sendInterval );
                }
            }
            takePending( batch, listFinished );
            pTransport = _pTransport;
        }
        sendTakenBatch( pTransport, batch, listFinished );
    }

    void NetEndpoint::disconnectAll()
    {
        OutgoingBatch           batch;
        vector<FinishedConnect> listFinished;
        INetTransport*          pTransport = nullptr;
        {
            scoped_lock<mutex> lock{ _mutex };
            const int32        slotCount = _slotTable.getCount();
            for ( int32 index = 0; index < slotCount; ++index )
            {
                closeSlot( index, NetDisconnectReason::Requested, true );
            }
            takePending( batch, listFinished );
            pTransport = _pTransport;
        }
        sendTakenBatch( pTransport, batch, listFinished );
    }

    void NetEndpoint::releaseDisconnectedSlots( const vector<NetEndpointEvent>& listEvent )
    {
        for ( const NetEndpointEvent& event : listEvent )
        {
            if ( event._type == NetEndpointEvent::Type::Disconnected && _slotTable.isValid( event._connectionID ) )
                _slotTable.release( event._connectionID );
        }
    }

    void NetEndpoint::pollInbound( NetInbound& outInbound )
    {
        outInbound.clear();
        scoped_lock<mutex> lock{ _mutex };
        // 닫힌 연결이 남긴 메시지는 그 끊김 사건보다 한 번 앞선 꺼내기에 넘긴다. 부르는 쪽은 사건을 메시지보다 먼저 처리하므로 함께 넘기면
        // 끊긴 연결의 메시지로 읽는다. 미룬 사건은 줄 앞에 남아 다음 꺼내기에 나가고, 그때까지 슬롯 번호는 붙잡혀 있다.
        size_t deferredCount = 0;
        for ( const NetEndpointEvent event : _listEvent ) // 사본이다 — 아래에서 앞 칸에 덮어쓴다
        {
            if ( appendClosedInbound( event, outInbound ) == false )
            {
                outInbound._listEvent.push_back( event );
                continue;
            }
            _listEvent[deferredCount] = event;
            ++deferredCount;
        }
        _listEvent.erase( _listEvent.begin() + static_cast<std::ptrdiff_t>( deferredCount ), _listEvent.end() );
        releaseDisconnectedSlots( outInbound._listEvent );
        for ( const NetSlotTable::LiveSlot& live : _slotTable.getLiveSlots() ) // 정원이 아니라 살아 있는 연결만(번호 순)
        {
            const int32      index = live._slotIndex;
            NetEndpointSlot& slot  = _slotTable.get( index );
            if ( slot._state != NetConnectionState::Connected )
                continue;
            const size_t firstNotification = outInbound._listDeliveryNotification.size();
            slot._connection->pollDeliveryNotifications( outInbound._listDeliveryNotification );
            for ( size_t notificationIndex = firstNotification; notificationIndex < outInbound._listDeliveryNotification.size(); ++notificationIndex )
            {
                outInbound._listDeliveryNotification[notificationIndex]._connectionID = index;
            }
            appendReceivedMessages( index, *slot._connection, outInbound );
        }
    }

    bool NetEndpoint::appendClosedInbound( const NetEndpointEvent& event, NetInbound& outInbound )
    {
        if ( event._type != NetEndpointEvent::Type::Disconnected || _slotTable.isValid( event._connectionID ) == false )
            return false;
        // 클라이언트가 사건을 꺼내기 전에 다시 걸었으면(`resetSlots`) 슬롯은 새 연결의 것이고 옛 연결이 남긴 것은 이미 없다.
        NetEndpointSlot& slot = _slotTable.get( event._connectionID );
        if ( slot.hasClosedConnection() == false )
            return false;
        // 전달 통지는 넘기지 않는다 — 끊김을 본 쪽이 남은 통지를 스스로 정리한다(두 번 알리지 않는다).
        const size_t messageCount = outInbound._listMessage.size();
        appendReceivedMessages( event._connectionID, *slot._connection, outInbound );
        return outInbound._listMessage.size() != messageCount;
    }

    void NetEndpoint::appendReceivedMessages( int32 connectionID, NetConnection& connection, NetInbound& outInbound )
    {
        for ( const NetChannelType channelType : EnumRange<NetChannelType>{} )
        {
            // 메시지를 아레나 뒤에 바로 덧붙인다(중간 버퍼를 거치지 않는다).
            size_t offset = outInbound._bytes.size();
            while ( connection.receiveMessageAppend( channelType, outInbound._bytes ) )
            {
                const size_t      end = outInbound._bytes.size();
                NetInboundMessage message;
                message._connectionID = connectionID;
                message._offset       = offset;
                message._size         = static_cast<int32>( end - offset );
                message._channel      = channelType;
                outInbound._listMessage.push_back( message );
                offset = end;
            }
        }
    }

    bool NetEndpoint::isServer() const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _role == NetPeerRole::Server;
    }

    optional<int32> NetEndpoint::getClientIndex() const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _client.getClientIndex();
    }

    uint64 NetEndpoint::getConnectionPrincipal( int32 connectionID ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        if ( _role == NetPeerRole::Client )
            return 0;
        // 0 은 "모름" 이 아니라 계정 없는 손님이라, 닫는 중 · 닫힌 슬롯도 빌 때까지 그 연결의 주체를 답한다(빈 슬롯은 0 이다)
        return _slotTable.isValid( connectionID ) ? _slotTable.get( connectionID )._principalID : 0;
    }

    NetEndpointCounters NetEndpoint::getCounters() const
    {
        scoped_lock<mutex>  lock{ _mutex };
        NetEndpointCounters counters = _counters;
        counters._connectedCount     = _slotTable.countConnected();
        counters._occupiedCount      = _slotTable.countOccupied();
        return counters;
    }

    bool NetEndpoint::isConnectionSaturated( int32 connectionID ) const
    {
        scoped_lock<mutex>     lock{ _mutex };
        const NetEndpointSlot* pSlot = _slotTable.findConnected( connectionID );
        if ( pSlot == nullptr )
            return false;
        return pSlot->_sendCredit <= 0.0 || pSlot->_connection->getQueuedUnreliableCount() > 0;
    }

    bool NetEndpoint::tryGetConnectionStats( int32 connectionID, NetConnectionStats& outStats ) const
    {
        scoped_lock<mutex>     lock{ _mutex };
        const NetEndpointSlot* pSlot = _slotTable.findConnected( connectionID );
        if ( pSlot == nullptr )
            return false;
        outStats                       = pSlot->_connection->getStats();
        outStats._pendingReliableCount = pSlot->_connection->getPendingReliableCount();
        outStats._sendBytesPerSecond   = static_cast<float32>( pSlot->_sendThrottle.getBytesPerSecond( MathUtil::max( kNetMaxPacketSize, _settings._maxBytesPerSecond ) ) );
        return true;
    }

    NetConnectionState NetEndpoint::getConnectionState( int32 connectionID ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _slotTable.isValid( connectionID ) ? _slotTable.get( connectionID )._state : NetConnectionState::Disconnected;
    }

    NetAddress NetEndpoint::getConnectionAddress( int32 connectionID ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _slotTable.isValid( connectionID ) ? _slotTable.get( connectionID )._address : NetAddress{};
    }

    int32 NetEndpoint::getConnectedCount() const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _slotTable.countConnected();
    }

    void NetEndpoint::collectConnected( vector<int32>& outListConnection ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        _slotTable.collectConnected( outListConnection );
    }
} // namespace sw
