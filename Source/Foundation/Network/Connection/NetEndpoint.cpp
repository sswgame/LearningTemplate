#include "pch.h"

#include "Foundation/Network/Connection/NetEndpoint.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Concurrency/Futex.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/EnumArray.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Math/MathUtil.h"
#include "Core/Process/Process.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/String/StringBuilder.h"

#include "Foundation/Network/Connection/NetConnection.h"
#include "Foundation/Network/DevOnlineExtension.h"
#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Network/Transport/INetTransport.h"
#include "Foundation/Reflection/EnumNameCache.h"

#include <chrono>
#include <cstring>
#include <mutex>
#include <thread>

namespace sw
{
    bool INetPeers::isInWorld( int32 connectionID ) const
    {
        if ( isServer() == false )
            return connectionID == 0 && getWorldGeneration() != 0;
        return _setInWorld.find( connectionID ) != _setInWorld.end();
    }

    void INetPeers::collectInWorld( vector<int32>& outListConnection ) const
    {
        outListConnection.assign( _setInWorld.begin(), _setInWorld.end() );
        VectorUtil::sort( outListConnection ); // 집합의 차례는 정해져 있지 않다
    }

    void INetPeers::setInWorld( int32 connectionID, bool bInWorld )
    {
        if ( bInWorld )
            _setInWorld.insert( connectionID );
        else
            _setInWorld.erase( connectionID );
    }

    NetSendTarget INetPeers::resolveTarget( NetSendTarget target ) const
    {
        if ( target._kind != NetSendTarget::Kind::Peers )
            return target;
        return isServer() ? NetSendTarget::all() : NetSendTarget::connection( 0 );
    }

    int32 INetPeers::send( NetSendTarget target, NetChannelKind channel, const uint8* pData, int32 size, NetSendMode mode )
    {
        if ( mode._kind == NetSendMode::Kind::Notified && channel != NetChannelKind::Unreliable )
        {
            SW_LOG_ERROR_ID( "Net.MessageNotifiedNeedsUnreliable", "INetPeers: message kind 0x%02x is not an unreliable message - delivery notices only ride unreliable messages",
                             size > 0 && pData != nullptr ? static_cast<int32>( pData[0] ) : constant::invalid_index::kInt32 );
            return 0;
        }
        return sendTo( resolveTarget( target ), channel, pData, size, mode );
    }
} // namespace sw

namespace sw
{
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
            [[nodiscard]] static bool reportOversizeMessage( NetChannelKind channel, const uint8* pData, int32 size )
            {
                const bool bCheckable = size > 0 && pData != nullptr && channel != NetChannelKind::Count;
                if ( bCheckable == false || size <= NetConnection::getMaxMessageSize( channel ) )
                    return false;
                SW_LOG_ERROR_ID( "Net.MessageTooLarge", "NetConnection: a %# byte message exceeds the %# byte limit of channel %# - not sent", size,
                                 NetConnection::getMaxMessageSize( channel ), static_cast<int32>( channel ) );
                return true;
            }

            /** @brief `sendControl` 이 쓴 순서(아래 32비트 먼저)로 64비트 값을 읽습니다. 두 번의 읽기를 한 식에 두면 순서가 정해지지 않아 문장으로 나눈다. */
            static uint64 readLowFirstUint64( BitReader& reader )
            {
                const uint64 low  = reader.readBits( 32 );
                const uint64 high = reader.readBits( 32 );
                return low | ( high << 32 );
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
                switch ( static_cast<NetDisconnectReason>( value & 0xFFu ) )
                {
                    case NetDisconnectReason::ServerFull:
                        return NetDisconnectReason::ServerFull;
                    case NetDisconnectReason::VersionMismatch:
                        return NetDisconnectReason::VersionMismatch;
                    case NetDisconnectReason::SecurityMismatch:
                        return NetDisconnectReason::SecurityMismatch;
                    case NetDisconnectReason::AuthenticationFailed:
                        return NetDisconnectReason::AuthenticationFailed;
                    case NetDisconnectReason::None:
                    case NetDisconnectReason::Requested:
                    case NetDisconnectReason::Remote:
                    case NetDisconnectReason::Timeout:
                    case NetDisconnectReason::Rejected:
                    case NetDisconnectReason::ReceiveOverflow:
                    case NetDisconnectReason::ReliableOverflow:
                    case NetDisconnectReason::Count:
                        break;
                }
                return NetDisconnectReason::Rejected;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    namespace
    {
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

            static RegistrationSlot<const NetEndpointSecurityPolicy>& getDevOnline();
            /** @brief 지금 구성의 정책입니다. 개발 등록이 없으면 배포 정책입니다. */
            static const NetEndpointSecurityPolicy& getActive();
        };

        constexpr NetEndpointSecurityPolicy kShippingPolicy{ 0, 0, 0, nullptr };
        constexpr NetEndpointSecurityPolicy kDevelopmentPolicy{ 1, 1, 1, SW_DEV_ONLY_FUNCTION( &Process::isDebuggerPresent ) }; // 배포에는 이 함수가 없다(등록도 하지 않는다)

        const NetEndpointSecurityPolicy& NetEndpointSecurityPolicy::getActive()
        {
            const NetEndpointSecurityPolicy* const pDevelopment = getDevOnline().get();
            return pDevelopment != nullptr ? *pDevelopment : kShippingPolicy;
        }
    } // namespace

    SW_DEFINE_DEV_ONLINE_EXTENSION( NetEndpointSecurityPolicy, "the development endpoint policy (encryption without a session token authenticator, debug hold)" )
    SW_REGISTER_DEV_ONLINE_EXTENSION( NetEndpointSecurityPolicy, kDevelopmentPolicy );
} // namespace sw

namespace sw
{
    NetEndpoint::NetEndpoint()
        : _mutex{}
        , _slotTable{}
        , _challenge{}
        , _sealer{}
        , _listEvent{}
        , _pendingBatch{}
        , _packetWriter{ BitWriter::makeSecret() }
        , _connectPromise{}
        , _listFinished{}
        , _updateThread{}
        , _listReceived{}
        , _flushBatch{}
        , _listDeliver{}
        , _listSealed{}
        , _openedBytes{}
        , _listReceiveCrypt{}
        , _listClosedReceiveCrypt{}
        , _plainWriter{ BitWriter::makeSecret() }
        , _credentials{}
        , _mapAuthFailureBucket{}
        , _listDeferredWarning{}
        , _listHandshakeComplete{}
        , _listClosing{}
        , _listConsumedChallenge{}
        , _settings{}
        , _sentKindStats{}
        , _listDueSlot{}
        , _pTransport{ nullptr }
        , _rejectedPacketCount{ 0 }
        , _authenticationFailureCount{ 0 }
        , _replayRejectedCount{ 0 }
        , _mismatchLogCount{ 0 }
        , _slotVisitCount{ 0 }
        , _lastUpdateTime{ MonotonicNanoseconds::min() }
        , _nextDebuggerPollTime{}
        , _nextUpdateTime{ MonotonicNanoseconds::min() }
        , _protocolID{ 0 }
        , _updateDepth{ 0 }
        , _idleWake{ 0 }
        , _clientIndex{}
        , _receiveCursor{ 0 }
        , _role{ NetPeerRole::Client }
        , _bConnectPending{ SW_FALSE }
        , _bHasCredentials{ SW_FALSE }
        , _bDebugHold{ SW_FALSE }
        , _bWaiting{ SW_FALSE }
        , _bWakeRequested{ SW_FALSE }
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
            ScopedLock<mutex> lock{ _mutex };
            finishConnect( NetDisconnectReason::Requested );
            _pTransport = pTransport;
            _settings   = settings;
            _challenge  = challenge;
            resetSlots( 0 );
            _packetWriter.reserve( kNetMaxPacketSize );
            _pendingBatch.clear();
            _pendingBatch.reserveBytes( static_cast<size_t>( kNetMaxPacketSize ) * 4 );
            _listEvent.clear();
            _listClosing.clear();
            _listConsumedChallenge.clear();
            _rejectedPacketCount        = 0;
            _authenticationFailureCount = 0;
            _replayRejectedCount        = 0;
            _mismatchLogCount           = 0;
            _clientIndex                = nullopt;
            _role                       = NetPeerRole::Client;
            _bHasCredentials            = SW_FALSE;
            _bDebugHold                 = SW_FALSE;
            _lastUpdateTime             = MonotonicNanoseconds::min();
            _nextDebuggerPollTime       = MonotonicNanoseconds{};
            _credentials.secureZero();
            _mapAuthFailureBucket.clear();
            _plainWriter.reserve( kNetMaxPacketSize );
            _protocolID = NetProtocol::makeProtocolID( settings._gameID, settings._wireVersion, computeFeatureMask() ); // `listen` 과 `connect` 가 역할에 맞춰 다시 계산한다.
            listFinished.swap( _listFinished );
        }
        deliverFinished( listFinished );
        return true;
    }

    NetEndpoint::PacketKind NetEndpoint::peekPacketKind( const uint8* pData, int32 size )
    {
        if ( pData == nullptr || size <= NetEndpointInternal::kHeaderSize )
            return PacketKind::Count;
        BitReader    reader( pData + NetEndpointInternal::kHeaderSize, size - NetEndpointInternal::kHeaderSize );
        const uint32 type = reader.readBits( NetEndpointInternal::kTypeBits );
        return type < static_cast<uint32>( PacketKind::Count ) ? static_cast<PacketKind>( type ) : PacketKind::Count;
    }

    uint32 NetEndpoint::computePacketChecksum( uint32 headerID, const uint8* pBody, int32 size )
    {
        // `Hasher` 값의 아래 32 비트. 헤더 값(프로토콜 ID)을 먼저 섞으므로, 다른 게임이나 버전의 패킷은 체크섬부터 맞지 않는다.
        Hasher hasher;
        hasher.add( headerID ).add( pBody, size > 0 ? static_cast<size_t>( size ) : 0 );
        return static_cast<uint32>( hasher.finish() );
    }

    uint32 NetEndpoint::computeFeatureMask() const
    {
        if ( isEncrypted() == false )
            return 0;
        // 토큰 결속은 서버에 인증기가 있을 때, 클라이언트가 자격을 제시할 때 켠다. 한쪽만 켜면 프로토콜 ID가 달라져 SecurityMismatch 가 된다.
        const bool bTokenBound = _role == NetPeerRole::Server ? _settings._security._pAuthenticator != nullptr : _bHasCredentials == SW_TRUE;
        return NetProtocolFeature::kEncrypted | ( bTokenBound ? NetProtocolFeature::kTokenBound : 0u );
    }

    bool NetEndpoint::listen()
    {
        const ScopedDeferredLog deferredLog;
        ScopedLock<mutex>       lock{ _mutex };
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
        _role       = NetPeerRole::Server;
        _protocolID = NetProtocol::makeProtocolID( _settings._gameID, _settings._wireVersion, computeFeatureMask() );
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
            ScopedLock<mutex>       lock{ _mutex };
            finishConnect( NetDisconnectReason::Requested ); // 앞의 비동기 연결은 여기서 끝난다.
            bStarted = startConnect( desc );
            listFinished.swap( _listFinished );
            pWake = consumeWakeRequest();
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
            ScopedLock<mutex>       lock{ _mutex };
            finishConnect( NetDisconnectReason::Requested );
            _connectPromise  = TaskPromise<NetConnectResult>{};
            future           = _connectPromise.getFuture();
            _bConnectPending = SW_TRUE;
            if ( startConnect( desc ) == false )
                finishConnect( NetDisconnectReason::Rejected );
            listFinished.swap( _listFinished );
            pWake = consumeWakeRequest();
        }
        deliverFinished( listFinished );
        wakeTransport( pWake );
        return future;
    }

    bool NetEndpoint::startConnect( const NetConnectDesc& desc )
    {
        // 자격은 잠금 안에서 값으로 복사한다. 부른 쪽의 자격 객체는 이 호출 뒤에 없어져도 된다.
        _credentials                    = desc._pCredentials != nullptr ? *desc._pCredentials : NetConnectCredentials{};
        _bHasCredentials                = desc._pCredentials != nullptr && desc._pCredentials->_tokenSize > 0 ? SW_TRUE : SW_FALSE;
        const NetAddress& serverAddress = desc._serverAddress;
        if ( _pTransport == nullptr || serverAddress.isValid() == false )
            return false;
        if ( _bHasCredentials == SW_TRUE && _credentials._tokenSize > NetSecurityConstant::kMaxTokenSize )
        {
            SW_LOG_ERROR_ID( "NetEndpoint.NetEndpointSessionTokenBytes", "NetEndpoint: session token of %# bytes exceeds the limit of %# bytes", _credentials._tokenSize, NetSecurityConstant::kMaxTokenSize );
            return false;
        }
        _role       = NetPeerRole::Client;
        _protocolID = NetProtocol::makeProtocolID( _settings._gameID, _settings._wireVersion, computeFeatureMask() );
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
        requestWake( MonotonicNanoseconds::min() ); // 연결 요청은 지금 나간다 — 연결이 없어 상한까지 자던 스레드를 깨운다
        return true;
    }

    int32 NetEndpoint::getFramedSize() const
    {
        return NetEndpointInternal::kHeaderSize + _packetWriter.getByteCount();
    }

    void NetEndpoint::writeFrame( uint8* pPacket, uint32 headerID ) const
    {
        const vector<uint8>& body     = _packetWriter.getBytes();
        const int32          bodySize = _packetWriter.getByteCount();
        if ( bodySize > 0 )
            std::memcpy( pPacket + NetEndpointInternal::kHeaderSize, body.data(), static_cast<size_t>( bodySize ) );
        ByteOrderCodec::writeUint32( pPacket, headerID );
        ByteOrderCodec::writeUint32( pPacket + 4, computePacketChecksum( headerID, pPacket + NetEndpointInternal::kHeaderSize, bodySize ) );
    }

    void NetEndpoint::sendFramed( const NetEndpointSlot& slot, uint32 headerID )
    {
        // 보낼 배치의 바이트 뒤에 바로 만든다(헤더와 본문). 잠금을 푼 뒤 `sendBatch` 가 보낸다.
        writeFrame( _pendingBatch.addDatagram( slot, getFramedSize() ), headerID );
    }

    void NetEndpoint::replyFramed( ReplyAllowance& inoutReply, uint32 headerID )
    {
        uint8* pPacket = _pendingBatch.addReply( inoutReply, getFramedSize() );
        if ( pPacket != nullptr )
            writeFrame( pPacket, headerID );
    }

    void NetEndpoint::sendBatch( INetTransport* pTransport, const OutgoingBatch& batch )
    {
        if ( pTransport == nullptr )
            return;
        // 실패는 손실과 같다(재전송이 맡는다). 묶어서 보내면 UDP 소켓이 시스템 호출 한 번으로 보낸다(`INetTransport::sendBatch`).
        constexpr size_t kChunkSize = static_cast<size_t>( kReceiveBatchSize );
        NetDatagramView  arrView[kChunkSize];
        const size_t     total = batch.getDatagramList().size();
        for ( size_t first = 0; first < total; first += kChunkSize )
        {
            const size_t chunkCount = total - first < kChunkSize ? total - first : kChunkSize;
            for ( size_t index = 0; index < chunkCount; ++index )
            {
                const OutgoingDatagram& datagram = batch.getDatagramList()[first + index];
                arrView[index]                   = NetDatagramView{ datagram._to, batch.getData( datagram ), datagram._size };
            }
            (void)pTransport->sendBatch( arrView, static_cast<int32>( chunkCount ) );
        }
    }

    void NetEndpoint::takePending( OutgoingBatch& outBatch, vector<FinishedConnect>& outListFinished )
    {
        outBatch.clear();
        outBatch.swap( _pendingBatch );
        outListFinished.clear();
        outListFinished.swap( _listFinished );
    }

    void NetEndpoint::deliverFinished( vector<FinishedConnect>& listFinished )
    {
        for ( FinishedConnect& finished : listFinished )
        {
            finished._promise.setValue( finished._result );
        }
        listFinished.clear();
    }

    void NetEndpoint::pushEvent( const NetEndpointEvent& event )
    {
        _listEvent.push_back( event );
        if ( _role == NetPeerRole::Client )
            finishConnect( event._kind == NetEndpointEvent::Kind::Connected ? NetDisconnectReason::None : event._reason );
    }

    void NetEndpoint::finishConnect( NetDisconnectReason reason )
    {
        if ( _bConnectPending == SW_FALSE )
            return;
        _bConnectPending = SW_FALSE;
        FinishedConnect finished{
            std::move( _connectPromise ), NetConnectResult{ reason, reason == NetDisconnectReason::None ? _clientIndex : nullopt }
        };
        _listFinished.push_back( std::move( finished ) );
    }

    void NetEndpoint::writeControl( PacketKind type, uint64 valueA, uint64 valueB )
    {
        BitWriter& writer = _packetWriter;
        writer.clear();
        writer.writeBits( static_cast<uint32>( type ), NetEndpointInternal::kTypeBits );
        writer.writeBits( static_cast<uint32>( valueA ), 32 );
        writer.writeBits( static_cast<uint32>( valueA >> 32 ), 32 );
        if ( type == PacketKind::Disconnect )
            return;
        writer.writeBits( static_cast<uint32>( valueB ), 32 );
        writer.writeBits( static_cast<uint32>( valueB >> 32 ), 32 );
    }

    void NetEndpoint::sendControl( const NetEndpointSlot& slot, PacketKind type, uint64 valueA, uint64 valueB )
    {
        writeControl( type, valueA, valueB );
        sendFramed( slot, isHandshakeFramed( type ) ? NetProtocol::kHandshakeID : _protocolID );
    }

    void NetEndpoint::replyControl( ReplyAllowance& inoutReply, PacketKind type, uint64 valueA, uint64 valueB )
    {
        writeControl( type, valueA, valueB );
        replyFramed( inoutReply, isHandshakeFramed( type ) ? NetProtocol::kHandshakeID : _protocolID );
    }

    void NetEndpoint::replyDenied( ReplyAllowance& inoutReply, NetDisconnectReason reason, uint64 clientSalt )
    {
        replyControl( inoutReply, PacketKind::Denied, static_cast<uint64>( reason ) | ( static_cast<uint64>( _protocolID ) << 32 ), clientSalt );
    }

    void NetEndpoint::sendChallengeResponse( NetEndpointSlot& slot )
    {
        BitWriter& writer = _packetWriter;
        writer.clear();
        writer.writeBits( static_cast<uint32>( PacketKind::ChallengeResponse ), NetEndpointInternal::kTypeBits );
        writer.writeBits( static_cast<uint32>( slot._clientSalt ), 32 );
        writer.writeBits( static_cast<uint32>( slot._clientSalt >> 32 ), 32 );
        writer.writeBits( static_cast<uint32>( slot._serverSalt ), 32 );
        writer.writeBits( static_cast<uint32>( slot._serverSalt >> 32 ), 32 );
        if ( isEncrypted() && slot._security != nullptr )
        {
            writer.writeBytes( slot._security->_keyPair._arrPublicKey, NetSecurityConstant::kX25519KeySize );
            uint8 arrTag[NetSecurityConstant::kAEADTagSize]{}; // 자격이 없어도 0 태그를 싣는다 — 공개 키와 키 확인 태그가 든 수락이 이 응답보다 크지 않게(`ReplyAllowance`)
            if ( _bHasCredentials == SW_TRUE )
            {
                writer.writeBlob( _credentials._arrToken, _credentials._tokenSize );
                // 증명은 세션 비밀로 유도한 키로 빈 데이터를 봉인한 태그다. AAD가 이 응답의 솔트, 챌린지 값, 공개 키, 토큰이라 다른 응답에 옮겨 붙일 수 없다.
                (void)NetPacketSealer::computeProofTag( *_settings._security._pProvider, _settings._security._algorithm, _credentials._secret, slot._clientSalt,
                                                        slot._serverSalt, slot._security->_keyPair._arrPublicKey, _credentials._arrToken, _credentials._tokenSize,
                                                        arrTag ); // 실패하면 0 태그가 나가고, 서버가 증명 실패로 거절한다.
            }
            writer.writeBytes( arrTag, NetSecurityConstant::kAEADTagSize );
        }
        sendFramed( slot, _protocolID );
    }

    void NetEndpoint::replyAccepted( ReplyAllowance& inoutReply, int32 slotIndex )
    {
        const NetEndpointSlot& slot   = _slotTable.get( slotIndex );
        BitWriter&             writer = _packetWriter;
        writer.clear();
        writer.writeBits( static_cast<uint32>( PacketKind::Accepted ), NetEndpointInternal::kTypeBits );
        writer.writeBits( static_cast<uint32>( slotIndex ), 32 );
        writer.writeBits( 0u, 32 );
        writer.writeBits( static_cast<uint32>( slot._serverSalt ), 32 );
        writer.writeBits( static_cast<uint32>( slot._serverSalt >> 32 ), 32 );
        if ( isEncrypted() && slot._security != nullptr )
        {
            writer.writeBytes( slot._security->_keyPair._arrPublicKey, NetSecurityConstant::kX25519KeySize );
            writer.writeBytes( slot._security->_arrKeyConfirmTag, NetSecurityConstant::kAEADTagSize );
        }
        replyFramed( inoutReply, _protocolID );
    }

    bool NetEndpoint::acceptSecureResponse( BitReader& reader, const ControlPacket& packet, ConsumedChallenge& inoutConsumed, unique_ptr<NetSlotSecurity>& outSecurity )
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
            ++_rejectedPacketCount;
            return false;
        }
        NetSessionSecret  secret;
        uint64            principalID = 0;
        const NetAddress& remote      = packet._reply.getAddress();
        if ( bTokenBound )
        {
            // 이 주소가 실패 몫을 다 썼으면 인증기를 부르지 않는다(인증기는 엔드포인트 잠금을 쥔 채 돈다).
            const bool  bRemoteLimited = isAuthFailureLimited( remote, packet._now );
            const int32 tokenSize      = static_cast<int32>( listToken.size() );
            const bool  bKnown         = bRemoteLimited == false && _settings._security._pAuthenticator->findSessionSecret( listToken.data(), tokenSize, secret, principalID ) &&
                                NetPacketSealer::isProofTagValid( provider, _settings._security._algorithm, secret, clientSalt, challenge, arrClientPublic, listToken.data(),
                                                                  tokenSize, arrProof );
            if ( bKnown == false )
            {
                ++_authenticationFailureCount;
                recordAuthFailure( remote, packet._now );
                denyConsumedResponse( packet, inoutConsumed, NetDisconnectReason::AuthenticationFailed );
                return false;
            }
        }
        unique_ptr<NetSlotSecurity> security = make_unique<NetSlotSecurity>();
        if ( NetPacketSealer::deriveServerKeys( provider, _settings._security._algorithm, arrClientPublic, bTokenBound ? &secret : nullptr, clientSalt, challenge, _protocolID,
                                                *security ) == false )
        {
            ++_authenticationFailureCount; // 작은 차수 공개 키 같은 경우.
            recordAuthFailure( remote, packet._now );
            denyConsumedResponse( packet, inoutConsumed, NetDisconnectReason::AuthenticationFailed );
            return false;
        }
        security->_principalID = principalID;
        security->_bKeysReady  = SW_TRUE;
        outSecurity            = std::move( security );
        return true;
    }

    bool NetEndpoint::isAuthFailureLimited( const NetAddress& remote, MonotonicNanoseconds now ) const
    {
        const auto found = _mapAuthFailureBucket.find( remote.makeLimitKey() );
        return found != _mapAuthFailureBucket.end() && found->second.computeTokenCount( now ) <= 0;
    }

    void NetEndpoint::recordAuthFailure( const NetAddress& remote, MonotonicNanoseconds now )
    {
        const uint64 limitKey = remote.makeLimitKey();
        auto         found    = _mapAuthFailureBucket.find( limitKey );
        if ( found == _mapAuthFailureBucket.end() )
        {
            if ( _mapAuthFailureBucket.size() >= NetEndpointInternal::kMaxAuthFailureAddresses )
            {
                for ( auto iterator = _mapAuthFailureBucket.begin(); iterator != _mapAuthFailureBucket.end(); )
                {
                    if ( iterator->second.isFull( now ) )
                        iterator = _mapAuthFailureBucket.erase( iterator ); // 다 찬 버킷은 새로 만든 것과 같다
                    else
                        ++iterator;
                }
                if ( _mapAuthFailureBucket.size() >= NetEndpointInternal::kMaxAuthFailureAddresses )
                    return; // 주소를 바꿔 가며 채운 표다 — 새 주소는 세지 않는다(그 대신 정상 주소를 막지 않는다)
            }
            found = _mapAuthFailureBucket.emplace( limitKey, TokenBucket<MonotonicNanoseconds>{} ).first;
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
                                                            _bHasCredentials == SW_TRUE ? &_credentials._secret : nullptr, slot._clientSalt, slot._serverSalt, _protocolID,
                                                            security ) &&
                         NetPacketSealer::isKeyConfirmTagValid( security, serverIndex, slot._serverSalt, arrTag );
        if ( bOk == false )
        {
            ++_authenticationFailureCount;
            closeSlot( slotIndex, NetDisconnectReason::AuthenticationFailed, false );
            return false;
        }
        security._keyPair.secureZero();
        security._bKeysReady = SW_TRUE;
        // 세션 비밀 · 토큰은 키를 유도한 뒤로 쓰지 않는다(다시 보낼 챌린지 응답도 없다) — 프로세스 메모리에 남기지 않는다. `_bHasCredentials` 는 프로토콜 id 의 일부라 둔다.
        _credentials.secureZero();
        return true;
    }

    bool NetEndpoint::writeSealed( NetEndpointSlot& slot, PacketKind type, const uint8* pPlain, int32 plainSize )
    {
        return _sealer.seal( *slot._security, static_cast<uint8>( type ), static_cast<uint32>( slot.getConnectionToken() ), _protocolID, _role, pPlain, plainSize,
                             _packetWriter );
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
            const bool bSealed = writeSealed( slot, PacketKind::Payload, _plainWriter.getBytes().data(), _plainWriter.getByteCount() );
            if ( bSealed )
                sendFramed( slot, _protocolID );
            if ( bSealed && maxBytes > 0 )
                slot._sendCredit -= static_cast<float64>( getFramedSize() ); // 헤더만 담은 패킷(확인 · 연결 유지)은 제어 몫이라 빼지 않는다
            slot._lastSendTime = now;
            return;
        }
        BitWriter& writer = _packetWriter;
        writer.clear();
        writer.writeBits( static_cast<uint32>( PacketKind::Payload ), NetEndpointInternal::kTypeBits );
        // 연결 값(두 솔트를 섞은 값)으로 같은 주소의 옛 연결이나 위조 패킷을 걸러 낸다.
        writer.writeBits( static_cast<uint32>( slot.getConnectionToken() ), 32 );
        writer.writeBits( _bDebugHold == SW_TRUE ? 1u : 0u, 1 ); // 디버거 대기 비트.
        // 대역폭 토큰을 다 썼으면 헤더(확인과 연결 유지)만 보내고, 메시지는 다음 전송으로 미룬다.
        const int32 maxBytes = slot._sendCredit > 0.0 ? kNetMaxPacketSize - NetEndpointInternal::kHeaderSize : 0;
        slot._connection->writePacket( now, writer, maxBytes, _settings._keepAliveInterval, _settings._maxUnreliableAge );
        sendFramed( slot, _protocolID );
        if ( maxBytes > 0 )
            slot._sendCredit -= static_cast<float64>( getFramedSize() ); // 헤더만 담은 패킷(확인 · 연결 유지)은 제어 몫이라 빼지 않는다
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
            }
            _slotTable.markAllDue(); // 기한을 시계에서 셈했으니 민 시계로 다시 센다
        }
        _lastUpdateTime = now;
    }

    Duration NetEndpoint::computeTimeout( const NetEndpointSlot& slot ) const
    {
        if ( slot._bRemoteDebugHold == SW_FALSE || NetEndpointSecurityPolicy::getActive()._bHonorRemoteDebugHold == 0 )
            return _settings._timeout;
        return MathUtil::max( _settings._timeout, _settings._debugHoldTimeout );
    }

    bool NetEndpoint::isDebugHoldAnnounced() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _bDebugHold == SW_TRUE;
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

    NetEndpoint::PayloadTokenResult NetEndpoint::classifyPayloadToken( NetPeerRole role, PacketKind type, const NetEndpointSlot* pSlot, uint32 token, bool bSealed )
    {
        const bool bSameToken = pSlot != nullptr && token == static_cast<uint32>( pSlot->getConnectionToken() );
        // 봉인 패킷은 키가 준비된 슬롯만, 평문 패킷은 암호 상태가 없는 슬롯만 받는다. 섞이면 봉인 방식 연결에 평문 데이터를 밀어 넣을 수 있다.
        const bool bSecurityMatches = pSlot != nullptr && ( bSealed ? pSlot->_security != nullptr && pSlot->_security->_bKeysReady == SW_TRUE : pSlot->_security == nullptr );
        const bool bSlotMatches     = bSameToken && bSecurityMatches;
        if ( bSlotMatches && pSlot->isEstablished() )
            return PayloadTokenResult::Accept;
        if ( type != PacketKind::Payload )
            return PayloadTokenResult::Drop;
        // 서버는 수락했지만 클라이언트가 Accepted 를 받지 못한 경우다. 수락에만 서버가 지정한 번호가 있어 데이터 패킷으로는 연결로 인정하지 않고,
        // 응답을 다시 보내 서버가 수락을 다시 보내게 한다.
        const bool bClientAwaitingAccept = role == NetPeerRole::Client && bSameToken && pSlot->_state == NetConnectionState::Connecting && pSlot->_serverSalt != 0;
        return bClientAwaitingAccept ? PayloadTokenResult::ResendResponse : PayloadTokenResult::RespondClosing;
    }

    bool NetEndpoint::waitForReceive( MonotonicNanoseconds now, Duration maxWait )
    {
        INetTransport* pTransport = nullptr;
        Duration       wait{};
        {
            ScopedLock<mutex> lock{ _mutex };
            pTransport = _pTransport;
            wait       = computeWait( now, _nextUpdateTime, maxWait );
            _bWaiting  = SW_TRUE; // 이 뒤에 앞당기는 쪽은 깨운다(`requestWake`) — 앞이면 위의 자는 시간에 이미 들어갔다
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
                (void)Futex::waitFor( _idleWake, 0, static_cast<uint32>( MathUtil::min<int64>( maxWait.toMilliseconds(), MathUtil::kMaxInt32 - 1 ) ) + 1 );
            _idleWake.store( 0, std::memory_order_release );
        }
        ScopedLock<mutex> lock{ _mutex };
        _bWaiting       = SW_FALSE;
        _bWakeRequested = SW_FALSE;
        return bReceived;
    }

    void NetEndpoint::wake()
    {
        INetTransport* pTransport = nullptr;
        {
            ScopedLock<mutex> lock{ _mutex };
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

    MonotonicNanoseconds NetEndpoint::getNextUpdateTime() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _nextUpdateTime;
    }

    void NetEndpoint::requestWake( MonotonicNanoseconds dueTime )
    {
        if ( dueTime >= _nextUpdateTime )
            return; // 이미 그 전에 깬다 — 메시지마다 깨우지 않는다
        _nextUpdateTime = dueTime;
        if ( _bWaiting == SW_TRUE )
            _bWakeRequested = SW_TRUE;
    }

    INetTransport* NetEndpoint::consumeWakeRequest()
    {
        if ( _bWakeRequested == SW_FALSE )
            return nullptr;
        _bWakeRequested = SW_FALSE;
        return _pTransport;
    }

    void NetEndpoint::wakeTransport( INetTransport* pTransport )
    {
        if ( pTransport != nullptr )
            pTransport->wake();
    }

    void NetEndpoint::update( MonotonicNanoseconds now )
    {
        const uint32 depth = _updateDepth.fetch_add( 1, std::memory_order_acq_rel );
        SW_ASSERT( depth == 0 && "NetEndpoint::update called from two threads at once" );
        (void)depth;
        _updateThread.assumeHeld(); // 한 번에 한 스레드만 update 를 돈다(위 단언) — 그 스레드가 update 스레드 역할이다
        INetTransport* pTransport = nullptr;
        {
            ScopedLock<mutex> lock{ _mutex };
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
                ScopedLock<mutex> lock{ _mutex };
                updateDebugHold( now );
                releaseClosedReceiveCrypt();
            }
            for ( int32 first = 0; first < receivedCount; first += kReceiveBatchSize )
            {
                const int32 last = MathUtil::min( receivedCount, first + kReceiveBatchSize );
                _listSealed.clear();
                uint32 protocolID = 0;
                {
                    const ScopedDeferredLog deferredLog;
                    ScopedLock<mutex>       lock{ _mutex };
                    protocolID = _protocolID;
                    for ( int32 index = first; index < last; ++index )
                    {
                        handlePacket( now, _listReceived[static_cast<size_t>( index )] );
                    }
                }
                if ( _listSealed.empty() )
                    continue;
                openSealedPackets( protocolID );
                const ScopedDeferredLog deferredLog;
                ScopedLock<mutex>       lock{ _mutex };
                for ( SealedDatagram& sealed : _listSealed )
                {
                    handleOpenedPacket( now, sealed );
                }
                _openedBytes.secureZero(); // 연결이 메시지를 제 버퍼로 옮겼다 — 평문을 다음 update 까지 들고 있지 않는다
            }
            vector<DeferredWarning> listWarning;
            vector<NetAddress>      listHandshakeComplete;
            {
                const ScopedDeferredLog deferredLog;
                ScopedLock<mutex>       lock{ _mutex };
                updateSlots( now );
                takePending( _flushBatch, _listDeliver );
                listWarning.swap( _listDeferredWarning );
                listHandshakeComplete.swap( _listHandshakeComplete );
            }
            for ( const NetAddress& remote : listHandshakeComplete ) // 잠금 밖 — 스트림 전송은 자기 잠금을 쥔다
            {
                pTransport->markHandshakeComplete( remote );
            }
            for ( const DeferredWarning& warning : listWarning ) // 잠금을 놓은 뒤에 쓴다 — 잠금은 잎이다
            {
                switch ( warning._kind )
                {
                    case DeferredWarningKind::ConnectionRefused:
                    {
                        SW_LOG_WARNING_ID( "Net.ConnectionRefused", "%#", warning._text.c_str() );
                        break;
                    }
                    case DeferredWarningKind::ServerRefused:
                    {
                        SW_LOG_WARNING_ID( "Net.ServerRefused", "%#", warning._text.c_str() );
                        break;
                    }
                }
            }
            // 3) 보내기와 비동기 연결 결과 전달(잠금 밖).
            sendBatch( pTransport, _flushBatch );
            deliverFinished( _listDeliver );
        }
        _updateDepth.fetch_sub( 1, std::memory_order_acq_rel );
    }

    void NetEndpoint::updateSlots( MonotonicNanoseconds now )
    {
        // 기한이 된 연결만 본다(감사 N-8). 기한은 다녀간 뒤 `computeNextDueTime` 이 정하고, 받은 패킷 · 넣은 메시지가 `markDue` 로 앞당긴다.
        // 언리얼은 틱마다 모든 연결을 `TickFlush` 하고, 여기서는 보낼 시각 · 타임아웃이 된 것만 돈다 — 깨어날 때마다 정원 N 을 훑지 않는다.
        _slotTable.collectDueSlots( now, _listDueSlot );
        _slotVisitCount += static_cast<uint64>( _listDueSlot.size() );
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
                            sendControl( slot, PacketKind::ConnectRequest, slot._clientSalt,
                                         ( static_cast<uint64>( _settings._gameID ) << 32 ) | _protocolID );
                        }
                        slot._lastSendTime = now;
                    }
                    break;
                }
                case NetConnectionState::Connected:
                case NetConnectionState::Disconnecting:
                {
                    if ( now - slot._lastReceiveTime > computeTimeout( slot ) )
                    {
                        closeSlot( index, NetDisconnectReason::Timeout, false );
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
                _slotTable.setDueTime( index, computeNextDueTime( now, slot, _settings, computeTimeout( slot ) ) );
        }
        // 디버거 확인 시각은 넣지 않는다 — 그 비트는 데이터 패킷에만 실리고, 연결이 있으면 유지 간격마다 돈다.
        _nextUpdateTime = _slotTable.getNextDueTime();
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
        const bool   bRejectedPacket = size <= NetEndpointInternal::kHeaderSize || ( headerID != _protocolID && headerID != NetProtocol::kHandshakeID ) ||
                                     checksum != computePacketChecksum( headerID, pData + NetEndpointInternal::kHeaderSize, size - NetEndpointInternal::kHeaderSize );
        if ( bRejectedPacket )
        {
            ++_rejectedPacketCount; // 다른 버전, 다른 게임, 깨진 패킷.
            return;
        }
        BitReader        reader( pData + NetEndpointInternal::kHeaderSize, size - NetEndpointInternal::kHeaderSize );
        const PacketKind type = static_cast<PacketKind>( reader.readBits( NetEndpointInternal::kTypeBits ) );
        if ( type >= PacketKind::Count || isHandshakeFramed( type ) != ( headerID == NetProtocol::kHandshakeID ) )
        {
            ++_rejectedPacketCount;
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
        if ( type == PacketKind::Payload )
        {
            handlePayloadPacket( now, reply, slotIndex, reader );
            return;
        }
        ControlPacket packet{ reply, now, slotIndex };
        packet._valueA = NetEndpointInternal::readLowFirstUint64( reader );
        if ( type != PacketKind::Disconnect )
            packet._valueB = NetEndpointInternal::readLowFirstUint64( reader );
        if ( reader.hasFailed() )
        {
            ++_rejectedPacketCount;
            return;
        }
        handleControlPacket( type, packet, reader );
    }

    void NetEndpoint::handlePayloadPacket( MonotonicNanoseconds now, ReplyAllowance& inoutReply, const optional<int32>& slotIndex, BitReader& reader )
    {
        const uint32     token = reader.readBits( 32 );
        NetEndpointSlot* pSlot = slotIndex.has_value() ? &_slotTable.get( *slotIndex ) : nullptr;
        switch ( classifyPayloadToken( _role, PacketKind::Payload, pSlot, token, false ) )
        {
            case PayloadTokenResult::Accept:
            {
                break;
            }
            case PayloadTokenResult::ResendResponse:
            {
                // 이 패킷에 든 신뢰 메시지는 확인하지 않았으므로 서버가 다시 보낸다.
                sendChallengeResponse( *pSlot );
                pSlot->_lastSendTime = now;
                return;
            }
            case PayloadTokenResult::RespondClosing:
            {
                ++_rejectedPacketCount;
                resendClosing( now, inoutReply, token );
                return;
            }
            case PayloadTokenResult::Drop:
            {
                ++_rejectedPacketCount;
                return;
            }
        }
        NetEndpointSlot& slot             = *pSlot;
        const uint8      bRemoteDebugHold = reader.readBits( 1 ) != 0 ? SW_TRUE : SW_FALSE;
        if ( slot._connection->readPacket( now, reader ) )
        {
            slot._lastReceiveTime  = now;
            slot._bRemoteDebugHold = bRemoteDebugHold;
        }
        if ( slot._connection->hasReceiveOverflowed() )
            closeSlot( *slotIndex, NetDisconnectReason::ReceiveOverflow, true );
    }

    void NetEndpoint::handleControlPacket( PacketKind type, const ControlPacket& packet, BitReader& reader )
    {
        const optional<int32> slotIndex = packet._slotIndex;
        switch ( type )
        {
            case PacketKind::ConnectRequest:
            {
                handleConnectRequest( packet );
                return;
            }
            case PacketKind::Challenge:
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
            case PacketKind::ChallengeResponse:
            {
                handleChallengeResponse( packet, reader );
                return;
            }
            case PacketKind::Accepted:
            {
                if ( _role == NetPeerRole::Server || slotIndex.has_value() == false )
                    return;
                NetEndpointSlot& slot = _slotTable.get( *slotIndex );
                if ( slot._state != NetConnectionState::Connecting || packet._valueB != slot._serverSalt )
                    return;
                if ( slot._security != nullptr && acceptSecureAccepted( reader, slot, *slotIndex, static_cast<uint32>( packet._valueA ) ) == false )
                    return; // 키 확인이 틀렸다. 연결은 그 함수 안에서 닫았다.
                if ( slot._security != nullptr )
                    installReceiveCrypt( *slotIndex, slot );
                slot._state           = NetConnectionState::Connected;
                slot._lastReceiveTime = packet._now;
                slot._lastSendTime    = MonotonicNanoseconds::min();
                slot._connection->setFlowIdentity( slot.getConnectionToken(), NetPeerRole::Client ); // 트레이스 흐름 id(`NetFlowLog`)의 연결 신원
                _clientIndex = static_cast<int32>( packet._valueA );
                pushEvent( NetEndpointEvent{ 0, NetDisconnectReason::None, NetEndpointEvent::Kind::Connected } );
                return;
            }
            case PacketKind::Denied:
            {
                if ( _role == NetPeerRole::Server || slotIndex.has_value() == false )
                    return;
                const NetEndpointSlot& slot = _slotTable.get( *slotIndex );
                if ( slot._state != NetConnectionState::Connecting || packet._valueB != slot._clientSalt )
                    return; // 이 요청에 대한 거절이 아니다(옛 요청이나 위조).
                const NetDisconnectReason reason = NetEndpointInternal::readDeniedReason( packet._valueA );
                if ( reason != NetDisconnectReason::ServerFull )
                {
                    StringBuilder<constant::buffer::kMax512> text;
                    text.appendFormat( "NetEndpoint: server %# refused the connection (%#) — it speaks protocol 0x%08x, this client 0x%08x (game 0x%08x)",
                                       packet._reply.getAddress().toString().c_str(), getEnumName( reason ), static_cast<uint32>( packet._valueA >> 32 ), _protocolID, _settings._gameID );
                    _listDeferredWarning.push_back( DeferredWarning{ DeferredWarningKind::ServerRefused, string( text.c_str() ) } ); // 엔드포인트 잠금 안이다 — 로그는 `update` 가 잠금을 놓은 뒤에 쓴다
                }
                closeSlot( *slotIndex, reason, false );
                return;
            }
            case PacketKind::Disconnect:
            {
                if ( slotIndex.has_value() && packet._valueA == _slotTable.get( *slotIndex ).getConnectionToken() )
                    closeSlot( *slotIndex, NetDisconnectReason::Remote, false );
                return;
            }
            case PacketKind::Payload:
            case PacketKind::PathProbe: // 평문 방식은 주소를 옮기지 않는다
            case PacketKind::Count:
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
        if ( requestProtocolID != _protocolID )
        {
            const uint32        requestGameID = static_cast<uint32>( packet._valueB >> 32 );
            NetDisconnectReason reason        = requestGameID == _settings._gameID ? NetDisconnectReason::VersionMismatch : NetDisconnectReason::Rejected;
            // 같은 게임, 같은 버전인데 기능 마스크만 다르면 한쪽만 암호화나 토큰 결속을 켠 것이다.
            for ( uint32 mask = 0; reason == NetDisconnectReason::VersionMismatch && mask <= NetProtocolFeature::kAllMask; ++mask )
            {
                if ( NetProtocol::makeProtocolID( _settings._gameID, _settings._wireVersion, mask ) == requestProtocolID )
                    reason = NetDisconnectReason::SecurityMismatch;
            }
            ++_mismatchLogCount;
            if ( ( _mismatchLogCount & ( _mismatchLogCount - 1 ) ) == 0 )
            {
                StringBuilder<constant::buffer::kMax512> text;
                text.appendFormat( "NetEndpoint: refused a connection from %# (%#) — it speaks protocol 0x%08x (game 0x%08x), this server 0x%08x (game 0x%08x); %# such requests so far",
                                   packet._reply.getAddress().toString().c_str(), getEnumName( reason ), requestProtocolID, requestGameID, _protocolID, _settings._gameID, _mismatchLogCount );
                _listDeferredWarning.push_back( DeferredWarning{ DeferredWarningKind::ConnectionRefused, string( text.c_str() ) } ); // 엔드포인트 잠금 안이다 — 로그는 `update` 가 잠금을 놓은 뒤에 쓴다
            }
            replyDenied( packet._reply, reason, packet._valueA );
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
                replyDenied( packet._reply, NetDisconnectReason::ServerFull, packet._valueA );
            return;
        }
        // 슬롯을 할당하지 않고 챌린지 값만 돌려준다. 그 값은 이 주소로 보낸 패킷에만 있으므로, 되돌려 준 응답이 와야 주소가 진짜임이 확인된다.
        replyControl( packet._reply, PacketKind::Challenge, packet._valueA, _challenge.makeToken( packet._reply.getAddress(), packet._valueA, packet._now ) );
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
            ++_rejectedPacketCount; // 위조되었거나 만료된 응답.
            return;
        }
        const ConsumedChallenge* pConsumed = findConsumedChallenge( packet._now, packet._valueB );
        if ( pConsumed != nullptr )
        {
            // 이미 키 교환까지 간 응답을 되풀이했다(닫힌 연결의 응답을 엿본 쪽, 거절을 잃은 클라이언트). 다시 계산하지 않고, 거절로 끝났으면 같은 거절만 다시 보낸다.
            ++_rejectedPacketCount;
            if ( pConsumed->_deniedReason != NetDisconnectReason::None )
                replyDenied( packet._reply, pConsumed->_deniedReason, packet._valueA );
            return;
        }
        const optional<int32> freeSlot = _slotTable.findFreeSlot();
        if ( freeSlot.has_value() == false )
        {
            if ( _slotTable.countReleasePending() == 0 ) // 곧 빌 슬롯이 있으면 답하지 않는다 — 클라이언트가 응답을 다시 보낸다(`handleConnectRequest` 와 같다)
                replyDenied( packet._reply, NetDisconnectReason::ServerFull, packet._valueA );
            return;
        }
        const NetAddress& remote         = packet._reply.getAddress();
        const bool        bRemoteLimited = _settings._maxConnectionsPerRemote > 0 && remote.isLoopback() == false;
        if ( bRemoteLimited && _slotTable.countLiveFromRemote( remote ) >= _settings._maxConnectionsPerRemote )
        {
            replyDenied( packet._reply, NetDisconnectReason::ServerFull, packet._valueA );
            return;
        }
        const int32 freeIndex = *freeSlot;
        // 여기서부터 키 교환 · 증명 확인을 하므로 챌린지를 먼저 쓴다. 거절된 응답도 같은 챌린지로 계산을 되풀이시키지 못한다.
        // 위의 거절(빈 슬롯 없음 · 주소당 상한)은 계산이 없어 쓰지 않는다. 곧 빌 슬롯을 기다리는 클라이언트는 같은 응답을 다시 보낸다.
        ConsumedChallenge& consumed = consumeChallenge( packet._now, packet._valueB );
        // 암호화 방식에서는 주소가 확인된(챌린지를 통과한) 응답에만 X25519 를 계산한다. 토큰 결속이면 증명이 맞아야 슬롯을 할당한다.
        unique_ptr<NetSlotSecurity> security;
        if ( isEncrypted() && acceptSecureResponse( reader, packet, consumed, security ) == false )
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
            if ( LogOnce::tryClaim( LogOnceKind::CallSite, LogOnce::makeSiteKey( __FILE__, sizeof( __FILE__ ) - 1, __LINE__ ) ) )
            {
                StringBuilder<constant::buffer::kMax512> text;
                text.appendFormat( "NetEndpoint: refused a connection from %# — its connection token collides with a live connection (further ones are not logged)", packet._reply.getAddress().toString().c_str() );
                _listDeferredWarning.push_back( DeferredWarning{ DeferredWarningKind::ConnectionRefused, string( text.c_str() ) } ); // 엔드포인트 잠금 안이다 — 로그는 `update` 가 잠금을 놓은 뒤에 쓴다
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
        slot._security = std::move( security );
        // 키 확인 태그는 서버에서 클라이언트로 가는 키로 빈 데이터를 봉인한 값이다. 수락을 다시 보낼 때도 같은 태그를 쓴다.
        if ( slot._security != nullptr )
        {
            (void)NetPacketSealer::sealKeyConfirmTag( *slot._security, static_cast<uint32>( freeIndex ), slot._serverSalt ); // 실패하면 0 태그라 클라이언트가 키 확인에서 끊는다.
            installReceiveCrypt( freeIndex, slot );
        }
        pushEvent( NetEndpointEvent{ freeIndex, NetDisconnectReason::None, NetEndpointEvent::Kind::Connected } );
        _listHandshakeComplete.push_back( packet._reply.getAddress() );
        replyAccepted( packet._reply, freeIndex );
    }

    void NetEndpoint::queueSealedPacket( MonotonicNanoseconds now, PacketKind type, ReplyAllowance&& reply, optional<int32> slotIndex, const uint8* pBody, int32 bodySize )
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
        switch ( classifyPayloadToken( _role, type, pSlot, token, true ) )
        {
            case PayloadTokenResult::Accept:
            {
                break;
            }
            case PayloadTokenResult::ResendResponse:
            {
                sendChallengeResponse( *pSlot );
                pSlot->_lastSendTime = now;
                return;
            }
            case PayloadTokenResult::RespondClosing:
            {
                ++_rejectedPacketCount;
                resendClosing( now, reply, token );
                return;
            }
            case PayloadTokenResult::Drop:
            {
                ++_rejectedPacketCount;
                return;
            }
        }
        SealedDatagram sealed{ std::move( reply ) };
        sealed._pBody           = pBody;
        sealed._bodySize        = bodySize;
        sealed._slotIndex       = *slotIndex;
        sealed._connectionToken = pSlot->getConnectionToken();
        sealed._type            = type;
        _listSealed.push_back( std::move( sealed ) );
    }

    void NetEndpoint::openSealedPackets( uint32 protocolID )
    {
        // 잠금이 없다 — 받는 키(`_listReceiveCrypt`)와 평문 버퍼는 이 스레드만 만진다. 그사이 다른 스레드가 연결을 닫아도 키는 다음 `update` 가 지우므로
        // 여기서 쓰는 키가 사라지지 않고, 닫힌 연결의 평문은 `handleOpenedPacket` 이 연결 값을 보고 버린다.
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

    void NetEndpoint::handleOpenedPacket( MonotonicNanoseconds now, SealedDatagram& sealed )
    {
        const int32 slotIndex       = sealed._slotIndex;
        const bool  bSameConnection = _slotTable.isValid( slotIndex ) && _slotTable.get( slotIndex ).isEstablished() &&
                                     _slotTable.get( slotIndex ).getConnectionToken() == sealed._connectionToken;
        if ( bSameConnection == false || sealed._result.has_value() == false )
        {
            ++_rejectedPacketCount; // 연 사이에 닫혔거나 다른 연결이 그 슬롯을 받았다.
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
                ++_rejectedPacketCount;
                return;
            }
            case NetPacketSealer::OpenResult::Replayed:
            {
                ++_replayRejectedCount;
                return;
            }
            case NetPacketSealer::OpenResult::AuthenticationFailed:
            {
                ++_authenticationFailureCount; // 변조이므로 세고 버린다. 연결은 유지한다.
                return;
            }
        }
        NetEndpointSlot& slot = _slotTable.get( slotIndex );
        if ( sealed._type == PacketKind::Disconnect )
        {
            if ( sealed._plainSize == 0 )
                closeSlot( slotIndex, NetDisconnectReason::Remote, false );
            return;
        }
        if ( sealed._type == PacketKind::PathProbe )
        {
            handlePathProbe( slotIndex, sealed._reply.getAddress(), _openedBytes.data() + sealed._plainOffset, sealed._plainSize );
            return;
        }
        BitReader   plainReader( _openedBytes.data() + sealed._plainOffset, sealed._plainSize );
        const uint8 bRemoteDebugHold = plainReader.readBits( 1 ) != 0 ? SW_TRUE : SW_FALSE;
        if ( slot._connection->readPacket( now, plainReader ) )
        {
            slot._lastReceiveTime  = now;
            slot._bRemoteDebugHold = bRemoteDebugHold;
        }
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
        if ( writeSealed( slot, PacketKind::PathProbe, arrToken, static_cast<int32>( sizeof( arrToken ) ) ) )
            replyFramed( inoutReply, _protocolID );
    }

    void NetEndpoint::handlePathProbe( int32 slotIndex, const NetAddress& from, const uint8* pPlain, int32 plainSize )
    {
        NetEndpointSlot& slot = _slotTable.get( slotIndex );
        if ( plainSize != static_cast<int32>( sizeof( uint64 ) ) )
        {
            ++_rejectedPacketCount;
            return;
        }
        if ( _role == NetPeerRole::Client )
        {
            uint8 arrToken[sizeof( uint64 )]{};
            std::memcpy( arrToken, pPlain, sizeof( arrToken ) ); // 봉인 스크래치가 평문 버퍼와 겹치지 않게
            if ( writeSealed( slot, PacketKind::PathProbe, arrToken, static_cast<int32>( sizeof( arrToken ) ) ) )
                sendFramed( slot, _protocolID );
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

    void NetEndpoint::installReceiveCrypt( int32 slotIndex, NetEndpointSlot& slot )
    {
        const size_t index = static_cast<size_t>( slotIndex );
        if ( _listReceiveCrypt.size() <= index )
            _listReceiveCrypt.resize( index + 1 );
        ReceiveCryptSlot&       entry   = _listReceiveCrypt[index];
        NetReceiveCryptContext& receive = slot._security->_receive;
        entry._context.secureZero(); // 아직 지우지 못한 옛 연결의 키(닫힘을 남긴 뒤 다음 update 전)
        entry._context._aead = std::move( receive._aead );
        std::memcpy( entry._context._arrIv, receive._arrIv, sizeof( entry._context._arrIv ) );
        entry._connectionToken = slot.getConnectionToken();
        receive.secureZero(); // 슬롯에는 보내는 쪽만 남는다 — 다른 스레드가 슬롯을 닫아도 받는 키는 건드리지 않는다
    }

    void NetEndpoint::releaseClosedReceiveCrypt()
    {
        for ( const ClosedReceiveCryptEntry& closed : _listClosedReceiveCrypt )
        {
            const size_t index = static_cast<size_t>( closed._slotIndex );
            if ( index < _listReceiveCrypt.size() && _listReceiveCrypt[index]._connectionToken == closed._connectionToken )
            {
                _listReceiveCrypt[index]._context.secureZero();
                _listReceiveCrypt[index]._connectionToken = 0;
            }
        }
        _listClosedReceiveCrypt.clear();
    }

    void NetEndpoint::addClosedReceiveCrypt( int32 slotIndex, const NetEndpointSlot& slot )
    {
        if ( slot._security != nullptr )
            _listClosedReceiveCrypt.push_back( ClosedReceiveCryptEntry{ slot.getConnectionToken(), slotIndex } );
    }

    void NetEndpoint::resetSlots( int32 slotCount )
    {
        for ( const NetLiveSlot& live : _slotTable.getLiveSlots() )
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
                    sendControl( slot, PacketKind::Disconnect, slot.getConnectionToken(), 0 );
                else if ( slot._security->_bKeysReady == SW_TRUE && writeSealed( slot, PacketKind::Disconnect, nullptr, 0 ) )
                    sendFramed( slot, _protocolID );
            }
            addClosingRecord( slot );
        }
        const bool bWasVisible = slot.isEstablished() || _role == NetPeerRole::Client;
        addClosedReceiveCrypt( slotIndex, slot ); // 받는 키는 `update` 스레드가 지운다
        _slotTable.unbindAddress( slotIndex );
        _slotTable.close( slotIndex, bWasVisible ); // 보인 끊김은 게임 스레드가 사건을 꺼낼 때까지 번호를 다시 주지 않는다(`releaseDisconnectedSlots`)
        slot._bRemoteDebugHold = SW_FALSE;
        if ( slot._security != nullptr )
        {
            slot._security->_keys.secureZero();
            slot._security->_keyPair.secureZero();
            slot._security.reset();
        }
        if ( bWasVisible )
            pushEvent( NetEndpointEvent{ slotIndex, reason, NetEndpointEvent::Kind::Disconnected } );
        if ( _role == NetPeerRole::Client )
        {
            _clientIndex = nullopt;
            _credentials.secureZero(); // 다시 걸 때는 `connect` 가 자격을 새로 받는다
        }
    }

    void NetEndpoint::addClosingRecord( const NetEndpointSlot& slot )
    {
        const vector<OutgoingDatagram>& listDatagram = _pendingBatch.getDatagramList();
        if ( listDatagram.empty() || listDatagram.back()._to != slot._address )
            return; // 봉인 번호가 다 떨어져 알림을 만들지 못했다
        if ( _listClosing.size() >= kMaxClosingCount )
            _listClosing.erase( _listClosing.begin() );
        const OutgoingDatagram& datagram = listDatagram.back();
        const uint8*            pData    = _pendingBatch.getData( datagram );
        ClosingRecord           record;
        record._datagram.assign( pData, pData + datagram._size );
        record._address         = slot._address;
        record._expireTime      = _lastUpdateTime + _settings._timeout;
        record._nextSendTime    = _lastUpdateTime + _settings._connectRetryInterval;
        record._connectionToken = static_cast<uint32>( slot.getConnectionToken() );
        _listClosing.push_back( std::move( record ) );
    }

    const NetEndpoint::ConsumedChallenge* NetEndpoint::findConsumedChallenge( MonotonicNanoseconds now, uint64 token ) const
    {
        return VectorUtil::findIf( _listConsumedChallenge, [now, token]( const ConsumedChallenge& consumed )
        { return consumed._token == token && now < consumed._expireTime; } );
    }

    NetEndpoint::ConsumedChallenge& NetEndpoint::consumeChallenge( MonotonicNanoseconds now, uint64 token )
    {
        (void)VectorUtil::removeIf( _listConsumedChallenge, [now]( const ConsumedChallenge& consumed )
        { return now >= consumed._expireTime; } );
        if ( _listConsumedChallenge.size() >= kMaxConsumedChallengeCount )
        {
            // 실패한 응답이 슬롯을 연 값을 밀어내지 못하게 그것부터 버린다. 밀려난 실패 값은 한 번 더 계산될 수 있지만 새 챌린지를 받는 것과 비용이 같다.
            const optional<size_t> failedIndex = VectorUtil::findIndexBy<&ConsumedChallenge::_bOpenedSlot>( _listConsumedChallenge, false );
            VectorUtil::removeAt( _listConsumedChallenge, failedIndex.value_or( 0 ) );
        }
        _listConsumedChallenge.push_back( ConsumedChallenge{ token, now + NetChallenge::kWindow * 2, NetDisconnectReason::None, false } );
        return _listConsumedChallenge.back();
    }

    void NetEndpoint::denyConsumedResponse( const ControlPacket& packet, ConsumedChallenge& inoutConsumed, NetDisconnectReason reason )
    {
        inoutConsumed._deniedReason = reason;
        replyDenied( packet._reply, reason, packet._valueA );
    }

    void NetEndpoint::resendClosing( MonotonicNanoseconds now, ReplyAllowance& inoutReply, uint32 connectionToken )
    {
        for ( ClosingRecord& record : _listClosing )
        {
            if ( record._connectionToken != connectionToken || record._address != inoutReply.getAddress() )
                continue;
            if ( now >= record._expireTime || now < record._nextSendTime )
                return;
            uint8* pPacket = _pendingBatch.addReply( inoutReply, static_cast<int32>( record._datagram.size() ) );
            if ( pPacket == nullptr )
                return;
            record._nextSendTime = now + _settings._connectRetryInterval;
            std::memcpy( pPacket, record._datagram.data(), record._datagram.size() );
            return;
        }
    }

    int32 NetEndpoint::sendTo( NetSendTarget target, NetChannelKind channel, const uint8* pData, int32 size, NetSendMode mode )
    {
        // 통지 메시지의 크기는 연결이 본다(`Net.NotifiedMessageSize` — 비신뢰 한 조각 상한).
        if ( mode._kind != NetSendMode::Kind::Notified && NetEndpointInternal::reportOversizeMessage( channel, pData, size ) )
            return 0;
        int32          sentCount = 0;
        INetTransport* pWake     = nullptr;
        {
            const ScopedDeferredLog deferredLog;
            ScopedLock<mutex>       lock{ _mutex };
            if ( target._kind == NetSendTarget::Kind::Connection )
            {
                sentCount = sendLocked( target._connectionID, channel, pData, size, mode ) ? 1 : 0;
            }
            else
            {
                const vector<NetLiveSlot>& listLive = _slotTable.getLiveSlots();
                // 뒤에서부터 돈다 — 창이 차 닫힌 연결(`sendLocked`)은 목록에서 빠지고 뒤 칸이 당겨지는데, 뒤 칸은 이미 보냈다.
                for ( size_t position = listLive.size(); position > 0; --position )
                {
                    const int32 index = listLive[position - 1]._slotIndex;
                    if ( index != target._connectionID && sendLocked( index, channel, pData, size, mode ) )
                        ++sentCount;
                }
            }
            pWake = consumeWakeRequest();
        }
        wakeTransport( pWake ); // 연결 수만큼이 아니라 한 번
        return sentCount;
    }

    bool NetEndpoint::sendLocked( int32 connectionID, NetChannelKind channel, const uint8* pData, int32 size, NetSendMode mode )
    {
        NetEndpointSlot* pSlot         = _slotTable.findConnected( connectionID );
        const bool       bReliable     = channel == NetChannelKind::ReliableOrdered || channel == NetChannelKind::ReliableUnordered;
        const bool       bChecksWindow = pSlot != nullptr && bReliable && mode._kind == NetSendMode::Kind::FailOnFull;
        if ( bChecksWindow && pSlot->_connection->isReliableBulkWindowFull( size ) )
            return false;
        const bool bNotified = mode._kind == NetSendMode::Kind::Notified;
        const bool bQueued   = pSlot != nullptr && ( bNotified ? pSlot->_connection->sendNotifiedMessage( pData, size, mode._notifyTag ) : pSlot->_connection->sendMessage( channel, pData, size ) );
        if ( bQueued )
        {
            _sentKindStats.add( pData, size );
            _slotTable.markDue( connectionID );                            // 보낼 것이 생겼다 — 다음 유지 시각을 기다리지 않는다
            requestWake( pSlot->_lastSendTime + _settings._sendInterval ); // 보내기 간격이 차는 때 — 자는 네트워크 스레드가 그때 깬다
            return true;
        }
        const bool bCloseOnFull = pSlot != nullptr && bReliable && mode._kind == NetSendMode::Kind::CloseOnFull && pSlot->_connection->isReliableWindowFull( size );
        if ( bCloseOnFull )
        {
            SW_LOG_WARNING_ID( "Net.ReliableOverflow", "NetEndpoint: the reliable window of connection %# is full (the peer does not acknowledge) - closing it instead of dropping a reliable message",
                               connectionID );
            closeSlot( connectionID, NetDisconnectReason::ReliableOverflow, true );
        }
        return false;
    }

    void NetEndpoint::addSentKindStats( NetMessageKindStatsTable& outTable ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        outTable.addTable( _sentKindStats );
    }

    bool NetEndpoint::receiveMessage( int32& outConnectionID, NetChannelKind& outChannel, SecretBuffer& outBuffer )
    {
        ScopedLock<mutex> lock{ _mutex };
        const int32       slotCount = _slotTable.getCount();
        for ( int32 step = 0; step < slotCount; ++step )
        {
            const int32      index = ( _receiveCursor + step ) % slotCount;
            NetEndpointSlot& slot  = _slotTable.get( index );
            if ( slot._state != NetConnectionState::Connected )
                continue;
            for ( const NetChannelKind channelKind : EnumRange<NetChannelKind>{} )
            {
                if ( slot._connection->receiveMessage( channelKind, outBuffer ) )
                {
                    outConnectionID = index;
                    outChannel      = channelKind;
                    _receiveCursor  = index; // 다음에는 같은 연결부터 이어서 비운다.
                    return true;
                }
            }
        }
        _receiveCursor = slotCount > 0 ? ( _receiveCursor + 1 ) % slotCount : 0;
        return false;
    }

    void NetEndpoint::disconnect( int32 connectionID, NetLinger linger )
    {
        // 끊김 알림은 바로 보낸다(곧 엔드포인트를 없앨 수 있다). 이 스레드의 사본으로 잠금 밖에서 보낸다.
        OutgoingBatch           batch;
        vector<FinishedConnect> listFinished;
        INetTransport*          pTransport = nullptr;
        {
            ScopedLock<mutex> lock{ _mutex };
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
                    requestWake( slot._lastSendTime + _settings._sendInterval );
                }
            }
            takePending( batch, listFinished );
            pTransport = _pTransport;
        }
        sendBatch( pTransport, batch );
        deliverFinished( listFinished );
    }

    void NetEndpoint::disconnectAll()
    {
        OutgoingBatch           batch;
        vector<FinishedConnect> listFinished;
        INetTransport*          pTransport = nullptr;
        {
            ScopedLock<mutex> lock{ _mutex };
            const int32       slotCount = _slotTable.getCount();
            for ( int32 index = 0; index < slotCount; ++index )
            {
                closeSlot( index, NetDisconnectReason::Requested, true );
            }
            takePending( batch, listFinished );
            pTransport = _pTransport;
        }
        sendBatch( pTransport, batch );
        deliverFinished( listFinished );
    }

    void NetEndpoint::releaseDisconnectedSlots( const vector<NetEndpointEvent>& listEvent )
    {
        for ( const NetEndpointEvent& event : listEvent )
        {
            if ( event._kind == NetEndpointEvent::Kind::Disconnected && _slotTable.isValid( event._connectionID ) )
                _slotTable.release( event._connectionID );
        }
    }

    void NetEndpoint::pollEvents( vector<NetEndpointEvent>& outListEvent )
    {
        ScopedLock<mutex> lock{ _mutex };
        releaseDisconnectedSlots( _listEvent );
        outListEvent.insert( outListEvent.end(), _listEvent.begin(), _listEvent.end() );
        _listEvent.clear();
    }

    void NetEndpoint::pollInbound( NetInbound& outInbound )
    {
        outInbound.clear();
        ScopedLock<mutex> lock{ _mutex };
        outInbound._listEvent.swap( _listEvent );
        releaseDisconnectedSlots( outInbound._listEvent );
        for ( const NetLiveSlot& live : _slotTable.getLiveSlots() ) // 정원이 아니라 살아 있는 연결만(번호 순)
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
            for ( const NetChannelKind channelKind : EnumRange<NetChannelKind>{} )
            {
                // 메시지를 아레나 뒤에 바로 덧붙인다(중간 버퍼를 거치지 않는다).
                int32 offset = static_cast<int32>( outInbound._bytes.size() );
                while ( slot._connection->receiveMessageAppend( channelKind, outInbound._bytes ) )
                {
                    const int32       end = static_cast<int32>( outInbound._bytes.size() );
                    NetInboundMessage message;
                    message._connectionID = index;
                    message._offset       = offset;
                    message._size         = end - offset;
                    message._channel      = channelKind;
                    outInbound._listMessage.push_back( message );
                    offset = end;
                }
            }
        }
    }

    bool NetEndpoint::isServer() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _role == NetPeerRole::Server;
    }

    optional<int32> NetEndpoint::getClientIndex() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _clientIndex;
    }

    uint64 NetEndpoint::getRejectedPacketCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _rejectedPacketCount;
    }

    uint64 NetEndpoint::getConnectionPrincipal( int32 connectionID ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        if ( _role == NetPeerRole::Client )
            return 0;
        const NetEndpointSlot* pSlot = _slotTable.findConnected( connectionID );
        return pSlot != nullptr && pSlot->_security != nullptr ? pSlot->_security->_principalID : 0;
    }

    uint64 NetEndpoint::getAuthenticationFailureCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _authenticationFailureCount;
    }

    uint64 NetEndpoint::getReplayRejectedCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _replayRejectedCount;
    }

    NetEndpointCounters NetEndpoint::getCounters() const
    {
        ScopedLock<mutex>   lock{ _mutex };
        NetEndpointCounters counters;
        counters._rejectedPacketCount        = _rejectedPacketCount;
        counters._authenticationFailureCount = _authenticationFailureCount;
        counters._replayRejectedCount        = _replayRejectedCount;
        counters._connectedCount             = _slotTable.countConnected();
        return counters;
    }

    uint64 NetEndpoint::getSlotVisitCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _slotVisitCount;
    }

    uint32 NetEndpoint::getProtocolID() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _protocolID;
    }

    bool NetEndpoint::isConnectionSaturated( int32 connectionID ) const
    {
        ScopedLock<mutex>      lock{ _mutex };
        const NetEndpointSlot* pSlot = _slotTable.findConnected( connectionID );
        if ( pSlot == nullptr )
            return false;
        return pSlot->_sendCredit <= 0.0 || pSlot->_connection->getQueuedUnreliableCount() > 0;
    }

    bool NetEndpoint::getConnectionStats( int32 connectionID, NetConnectionStats& outStats ) const
    {
        ScopedLock<mutex>      lock{ _mutex };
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
        ScopedLock<mutex> lock{ _mutex };
        return _slotTable.isValid( connectionID ) ? _slotTable.get( connectionID )._state : NetConnectionState::Disconnected;
    }

    const NetConnection* NetEndpoint::findConnection( int32 connectionID ) const
    {
        ScopedLock<mutex>      lock{ _mutex };
        const NetEndpointSlot* pSlot = _slotTable.findConnected( connectionID );
        return pSlot != nullptr ? pSlot->_connection.get() : nullptr;
    }

    NetAddress NetEndpoint::getConnectionAddress( int32 connectionID ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _slotTable.isValid( connectionID ) ? _slotTable.get( connectionID )._address : NetAddress{};
    }

    int32 NetEndpoint::getConnectedCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _slotTable.countConnected();
    }

    void NetEndpoint::collectConnected( vector<int32>& outListConnection ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        _slotTable.collectConnected( outListConnection );
    }
} // namespace sw
