#include "pch.h"

#include "Core/Container/SecretBuffer.h"
#include "Core/Container/vector.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Serialization/ByteOrderCodec.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Network/Security/NetPacketSealer.h"
#include "Foundation/Network/Transport/Datagram/INetTransport.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/LoopbackCluster.h"
#include "Unit/Foundation/Network/NetInboundReader.h"
#include "Unit/Foundation/Network/NetTestUtil.h"
#include "Unit/Foundation/Network/Security/FakeNetSecurityProvider.h"
#include "Unit/Foundation/Network/Security/NetReplayWindowTestAccess.h"

SW_TEST_FILE_BEGIN( TestNetPacketSealer )

// NetPacketSealer — 봉인한 본문을 반대 방향 키로 열고, 재전송 · 변조 · 짧은 본문을 결과 종류로 가른다.
// 키 유도는 양쪽이 같은 키를 만들고, 키 확인 태그와 증명 태그는 입력(슬롯 번호 · 솔트 · 토큰)이 하나라도 다르면 맞지 않는다.
// 엔드포인트는 암호화 방식으로 붙어 메시지를 주고받고(복호는 잠금 밖 — 받는 키는 update 스레드 소유), 끊긴 슬롯에 다시 붙으면 새 키로 연다.
// 암호 구현(OpenSSL)은 GameFramework 라 바이트를 섞는 가짜 제공자(`FakeNetSecurityProvider`)로 본다. 가짜 X25519 는 공개 키 = 비밀 키, 공유 비밀 = 둘의 XOR 이라 양쪽이 같은 값을 얻는다.

using namespace sw;

namespace
{
    /** @brief 클라이언트의 전송입니다 — NAT 재매핑(`_pCurrent` 를 바꾼다)과 가로챈 패킷을 남의 주소로 다시 보내는 공격(`_pRelay`)을 흉내 낸다. */
    class ReboundTransport final : public INetTransport
    {
    public:
        vector<uint8>               _lastBytes{};
        LoopbackNetwork::Transport* _pCurrent{ nullptr };
        LoopbackNetwork::Transport* _pRelay{ nullptr }; ///< 있으면 보내는 것만 이 주소에서 나간다

        bool send( const NetAddress& to, const uint8* pData, int32 size ) override
        {
            _lastBytes.assign( pData, pData + size );
            return ( _pRelay != nullptr ? _pRelay : _pCurrent )->send( to, pData, size );
        }
        bool       receive( NetAddress& outFrom, SecretBuffer& outBuffer ) override { return _pCurrent->receive( outFrom, outBuffer ); }
        NetAddress getLocalAddress() const override { return _pCurrent->getLocalAddress(); }
        void       update( MonotonicNanoseconds now ) override { _pCurrent->update( now ); }
    };

    /** @brief 모든 토큰을 거절하고 불린 횟수를 셉니다. 거절된 응답을 되풀이해도 증명 확인을 다시 하지 않는지 본다. */
    class CountingRejectAuthenticator final : public INetConnectAuthenticator
    {
    public:
        int32 _callCount{ 0 };

        NetAuthenticationResult authenticate( const uint8*, int32, NetSessionSecret&, uint64& ) override
        {
            ++_callCount;
            return NetAuthenticationResult::Rejected;
        }
    };

    /** @brief 어떤 토큰이든 정해 둔 세션 비밀과 주체로 받아들입니다(`_result` 를 보류로 바꾸면 미룬다). */
    class FixedPrincipalAuthenticator final : public INetConnectAuthenticator
    {
    public:
        NetSessionSecret        _secret{};
        uint64                  _principalID{ 0 };
        int32                   _callCount{ 0 };
        NetAuthenticationResult _result{ NetAuthenticationResult::Accepted };

        NetAuthenticationResult authenticate( const uint8*, int32, NetSessionSecret& outSecret, uint64& outPrincipalID ) override
        {
            ++_callCount;
            outSecret      = _secret;
            outPrincipalID = _principalID;
            return _result;
        }
    };

    struct NetPacketSealerTestInternal
    {
        /** @brief 키 교환 · HKDF · AEAD 를 켭니다. 나머지 연산은 쓰이지 않는다. */
        static void enableSessionCrypto( test::FakeNetSecurityProvider& provider )
        {
            provider._bKeyExchangeOk = SW_TRUE;
            provider._bDeriveOk      = SW_TRUE;
            provider._bAEADOk        = SW_TRUE;
        }

        static constexpr uint64 kClientSalt = 0x1122334455667788ull;
        static constexpr uint64 kServerSalt = 0x0102030405060708ull;
        static constexpr uint32 kProtocolID = 0xAABBCCDDu;

        /** @brief 클라이언트와 서버의 암호 상태를 같은 키로 만듭니다. */
        static bool makeKeyedPair( test::FakeNetSecurityProvider& provider, NetSlotSecurity& outClient, NetSlotSecurity& outServer )
        {
            if ( provider.tryMakeX25519KeyPair( outClient._keyPair ) == false )
                return false;
            if ( NetPacketSealer::deriveServerKeys( provider, NetAEADAlgorithm::AES256Gcm, outClient._keyPair._arrPublicKey, nullptr, kClientSalt, kServerSalt, kProtocolID,
                                                    outServer ) == false )
                return false;
            return NetPacketSealer::deriveClientKeys( provider, NetAEADAlgorithm::AES256Gcm, outServer._keyPair._arrPublicKey, nullptr, kClientSalt, kServerSalt, kProtocolID,
                                                      outClient );
        }
    };
} // namespace

SW_TEST_CASE( NetPacketSealerTest, SealedBodyOpensOnceWithTheOppositeKey )
{
    test::FakeNetSecurityProvider provider;
    NetPacketSealerTestInternal::enableSessionCrypto( provider );
    NetSlotSecurity client;
    NetSlotSecurity server;
    SW_REQUIRE_TRUE( NetPacketSealerTestInternal::makeKeyedPair( provider, client, server ) );
    // 서버는 키를 만든 뒤 비밀 키를 지운다(공개 키는 수락을 다시 보낼 때 쓴다).
    SW_EXPECT_EQUAL( 0, static_cast<int32>( server._keyPair._arrPrivateKey[1] ) );
    SW_EXPECT_TRUE( server._keyPair._arrPublicKey[1] != 0 );

    NetPacketSealer clientSealer;
    BitWriter       writer;
    SecretBuffer    listPlain;
    listPlain.appendByte( 0xEE ); // 연 평문은 뒤에 덧붙는다 — 앞의 바이트는 그대로
    const uint8 arrPlain[] = { 10, 20, 30, 40, 50 };
    SW_REQUIRE_TRUE( clientSealer.seal( client, 5, 0xCAFEBABEu, NetPacketSealerTestInternal::kProtocolID, NetPeerRole::Client, arrPlain, 5, writer ) );
    SW_EXPECT_EQUAL( NetPacketSealer::kSecureHeadSize + 5 + NetSecurityConstant::kAEADTagSize, writer.getByteCount() );
    const vector<uint8> body( writer.getBytes().begin(), writer.getBytes().begin() + writer.getByteCount() );
    SW_EXPECT_EQUAL( 5, static_cast<int32>( body[0] ) );    // 종류
    SW_EXPECT_EQUAL( 0xBE, static_cast<int32>( body[1] ) ); // 연결 값은 리틀 엔디언
    SW_EXPECT_EQUAL( 0, static_cast<int32>( body[12] ) );   // 첫 패킷 번호 0 의 마지막 바이트(빅 엔디언)
    SW_EXPECT_EQUAL( static_cast<uint64>( 1 ), client._sendPacketNumber );

    SW_REQUIRE_TRUE( NetPacketSealer::open( server._receive, NetPacketSealerTestInternal::kProtocolID, body.data(), static_cast<int32>( body.size() ), listPlain ) ==
                     NetPacketSealer::OpenResult::Opened );
    SW_REQUIRE_EQUAL( 6, static_cast<int32>( listPlain.size() ) );
    SW_EXPECT_EQUAL( 0xEE, static_cast<int32>( listPlain.data()[0] ) );
    SW_EXPECT_TRUE( Memory::compare( listPlain.data() + 1, arrPlain, sizeof( arrPlain ) ) == 0 );

    // 같은 번호를 다시 받으면 재전송이다.
    SW_EXPECT_TRUE( NetPacketSealer::open( server._receive, NetPacketSealerTestInternal::kProtocolID, body.data(), static_cast<int32>( body.size() ), listPlain ) ==
                    NetPacketSealer::OpenResult::Replayed );
    // 같은 방향 키(서버가 서버 키로 연다)로는 열리지 않는다.
    SW_EXPECT_TRUE( NetPacketSealer::open( client._receive, NetPacketSealerTestInternal::kProtocolID, body.data(), static_cast<int32>( body.size() ), listPlain ) ==
                    NetPacketSealer::OpenResult::AuthenticationFailed );
    SW_EXPECT_EQUAL( 6, static_cast<int32>( listPlain.size() ) ); // 열지 못한 것은 덧붙지 않는다
    // 헤더와 태그보다 짧은 본문.
    SW_EXPECT_TRUE( NetPacketSealer::open( server._receive, NetPacketSealerTestInternal::kProtocolID, body.data(), NetPacketSealer::kSecureHeadSize, listPlain ) ==
                    NetPacketSealer::OpenResult::Malformed );
}

SW_TEST_CASE( NetPacketSealerTest, TamperedOrForeignBodyFailsWithoutBurningThePacketNumber )
{
    test::FakeNetSecurityProvider provider;
    NetPacketSealerTestInternal::enableSessionCrypto( provider );
    NetSlotSecurity client;
    NetSlotSecurity server;
    SW_REQUIRE_TRUE( NetPacketSealerTestInternal::makeKeyedPair( provider, client, server ) );
    NetPacketSealer sealer;
    BitWriter       writer;
    SecretBuffer    listPlain;
    const uint8     arrPlain[] = { 1, 2, 3 };
    SW_REQUIRE_TRUE( sealer.seal( client, 5, 7u, NetPacketSealerTestInternal::kProtocolID, NetPeerRole::Client, arrPlain, 3, writer ) );
    vector<uint8> body( writer.getBytes().begin(), writer.getBytes().begin() + writer.getByteCount() );

    vector<uint8> tampered = body;
    tampered[NetPacketSealer::kSecureHeadSize] ^= 0x01u;
    SW_EXPECT_TRUE( NetPacketSealer::open( server._receive, NetPacketSealerTestInternal::kProtocolID, tampered.data(), static_cast<int32>( tampered.size() ), listPlain ) ==
                    NetPacketSealer::OpenResult::AuthenticationFailed );
    // 다른 프로토콜 ID 는 AAD 가 달라 열리지 않는다.
    SW_EXPECT_TRUE( NetPacketSealer::open( server._receive, NetPacketSealerTestInternal::kProtocolID + 1, body.data(), static_cast<int32>( body.size() ), listPlain ) ==
                    NetPacketSealer::OpenResult::AuthenticationFailed );
    // 실패한 열기는 번호를 표시하지 않는다 — 진짜 패킷은 그 뒤에도 열린다.
    SW_EXPECT_TRUE( NetPacketSealer::open( server._receive, NetPacketSealerTestInternal::kProtocolID, body.data(), static_cast<int32>( body.size() ), listPlain ) ==
                    NetPacketSealer::OpenResult::Opened );
}

// 예약 번호(키 확인 태그의 nonce, 2^64-1)는 봉인하지도 열지도 않는다. 고치기 전에는 2^64-2 다음 진짜 키로 봉인한 2^64-1 이 열려
// 재전송 방지 창의 `markReceived` 가 번호 감김으로 끝나지 않았다 — 세션 키를 가진 상대가 패킷 둘로 수신 스레드를 멈출 수 있었다.
SW_TEST_CASE( NetPacketSealerTest, ReservedPacketNumberIsNeitherSealedNorOpened )
{
    static constexpr uint64       kReserved = NetSessionKeys::kKeyConfirmPacketNumber;
    test::FakeNetSecurityProvider provider;
    NetPacketSealerTestInternal::enableSessionCrypto( provider );
    NetSlotSecurity client;
    NetSlotSecurity server;
    SW_REQUIRE_TRUE( NetPacketSealerTestInternal::makeKeyedPair( provider, client, server ) );
    NetPacketSealer sealer;
    BitWriter       writer;
    SecretBuffer    listPlain;
    const uint8     arrPlain[] = { 1, 2, 3 };

    client._sendPacketNumber = kReserved - 1;
    SW_REQUIRE_TRUE( sealer.seal( client, 5, 7u, NetPacketSealerTestInternal::kProtocolID, NetPeerRole::Client, arrPlain, 3, writer ) );
    const vector<uint8> lastBody( writer.getBytes().begin(), writer.getBytes().begin() + writer.getByteCount() );
    SW_REQUIRE_TRUE( NetPacketSealer::open( server._receive, NetPacketSealerTestInternal::kProtocolID, lastBody.data(), static_cast<int32>( lastBody.size() ), listPlain ) ==
                     NetPacketSealer::OpenResult::Opened );

    // 보내는 쪽 — 예약 번호에서 멈추고 0 으로 감기지 않는다(감기면 nonce 재사용).
    SW_EXPECT_FALSE( sealer.seal( client, 5, 7u, NetPacketSealerTestInternal::kProtocolID, NetPeerRole::Client, arrPlain, 3, writer ) );
    SW_EXPECT_EQUAL( kReserved, client._sendPacketNumber );

    // 받는 쪽 — 진짜 키로 봉인한(태그가 맞는) 예약 번호 본문을 손으로 만들어도 거절한다.
    vector<uint8> reservedBody( lastBody.begin(), lastBody.begin() + NetPacketSealer::kSecureHeadSize );
    for ( int32 index = 5; index < NetPacketSealer::kSecureHeadSize; ++index )
    {
        reservedBody[static_cast<size_t>( index )] = 0xFF; // 패킷 번호 8 바이트(빅 엔디언) = 2^64-1
    }
    uint8 arrAad[NetPacketSealer::kAadSize]{};
    ByteOrderCodec::writeUint32( arrAad, NetPacketSealerTestInternal::kProtocolID );
    Memory::copy( arrAad + 4, reservedBody.data(), NetPacketSealer::kSecureHeadSize );
    uint8 arrNonce[NetSecurityConstant::kAEADNonceSize]{};
    NetSessionKeys::makeNonce( client._keys._clientToServer._arrIv, kReserved, arrNonce );
    reservedBody.resize( static_cast<size_t>( NetPacketSealer::kSecureHeadSize ) + 3 + NetSecurityConstant::kAEADTagSize );
    SW_REQUIRE_TRUE( client._sendAEAD->seal( arrNonce, arrAad, NetPacketSealer::kAadSize, arrPlain, 3, reservedBody.data() + NetPacketSealer::kSecureHeadSize ) );
    SW_EXPECT_TRUE( NetPacketSealer::open( server._receive, NetPacketSealerTestInternal::kProtocolID, reservedBody.data(), static_cast<int32>( reservedBody.size() ),
                                           listPlain ) == NetPacketSealer::OpenResult::Replayed );
    SW_EXPECT_EQUAL( kReserved - 1, NetReplayWindowTestAccess::getHighest( server._receive._replayWindow ) );
}

SW_TEST_CASE( NetPacketSealerTest, KeyConfirmTagBindsSlotIndexAndServerSalt )
{
    test::FakeNetSecurityProvider provider;
    NetPacketSealerTestInternal::enableSessionCrypto( provider );
    NetSlotSecurity client;
    NetSlotSecurity server;
    SW_REQUIRE_TRUE( NetPacketSealerTestInternal::makeKeyedPair( provider, client, server ) );
    SW_REQUIRE_TRUE( NetPacketSealer::sealKeyConfirmTag( server, 3, NetPacketSealerTestInternal::kServerSalt ) );
    SW_EXPECT_TRUE( NetPacketSealer::isKeyConfirmTagValid( client, 3, NetPacketSealerTestInternal::kServerSalt, server._arrKeyConfirmTag ) );
    SW_EXPECT_FALSE( NetPacketSealer::isKeyConfirmTagValid( client, 4, NetPacketSealerTestInternal::kServerSalt, server._arrKeyConfirmTag ) );
    SW_EXPECT_FALSE( NetPacketSealer::isKeyConfirmTagValid( client, 3, NetPacketSealerTestInternal::kServerSalt + 1, server._arrKeyConfirmTag ) );
}

SW_TEST_CASE( NetPacketSealerTest, ProofTagBindsSecretSaltsKeyAndToken )
{
    test::FakeNetSecurityProvider provider;
    NetPacketSealerTestInternal::enableSessionCrypto( provider );
    NetSessionSecret secret;
    for ( int32 index = 0; index < NetSecurityConstant::kSHA256Size; ++index )
    {
        secret._arrByte[index] = static_cast<uint8>( 0xF0 ^ index );
    }
    uint8 arrPublic[NetSecurityConstant::kX25519KeySize]{};
    arrPublic[0] = 9;
    uint8 arrToken[NetSecurityConstant::kMaxTokenSize]{};
    arrToken[0] = 0x42;
    uint8 arrTag[NetSecurityConstant::kAEADTagSize]{};
    SW_REQUIRE_TRUE( NetPacketSealer::tryComputeProofTag( provider, secret, 1, 2, arrPublic, arrToken, 8, arrTag ) );
    SW_EXPECT_TRUE( NetPacketSealer::isProofTagValid( provider, secret, 1, 2, arrPublic, arrToken, 8, arrTag ) );
    SW_EXPECT_FALSE( NetPacketSealer::isProofTagValid( provider, secret, 1, 3, arrPublic, arrToken, 8, arrTag ) );
    SW_EXPECT_FALSE( NetPacketSealer::isProofTagValid( provider, secret, 1, 2, arrPublic, arrToken, 7, arrTag ) );
    NetSessionSecret otherSecret = secret;
    otherSecret._arrByte[0] ^= 0x01u;
    SW_EXPECT_FALSE( NetPacketSealer::isProofTagValid( provider, otherSecret, 1, 2, arrPublic, arrToken, 8, arrTag ) );
    // 상한을 넘는 토큰은 AAD 를 만들지 않고 거절한다(스택 버퍼를 넘지 않는다).
    SW_EXPECT_FALSE( NetPacketSealer::tryComputeProofTag( provider, secret, 1, 2, arrPublic, arrToken, NetSecurityConstant::kMaxTokenSize + 1,
                                                          arrTag ) );
}

SW_TEST_CASE( NetPacketSealerTest, EncryptedEndpointsExchangeAndReconnectWithFreshReceiveKeys )
{
    test::FakeNetSecurityProvider provider;
    NetPacketSealerTestInternal::enableSessionCrypto( provider );
    NetEndpointDesc settings;
    settings._maxConnections      = 1; // 다시 붙을 때 같은 슬롯(0)을 받는다 — 옛 연결의 받는 키를 지우고 새 키를 넣는 길
    settings._security._mode      = NetSecurityMode::Encrypted;
    settings._security._pProvider = &provider;
    test::LoopbackCluster cluster( 5u );
    test::NetTestUtil::addServerAndClient( cluster, settings );
    SW_REQUIRE_TRUE( cluster.connectClients( 30 ) );

    for ( int32 round = 0; round < 2; ++round )
    {
        SW_REQUIRE_TRUE( cluster.getClient( 0 ).send( NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered, test::NetTestUtil::makeMessage( 100 + round ) ) );
        SW_REQUIRE_TRUE( cluster.getServer().send( NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered, test::NetTestUtil::makeMessage( 200 + round ) ) );
        cluster.run( 0.2 );
        int32          connectionID = -1;
        NetChannelType channel      = NetChannelType::Unreliable;
        SecretBuffer   buffer;
        SW_REQUIRE_TRUE( test::NetInboundReader{ cluster.getServer() }.tryReadMessage( connectionID, channel, buffer ) );
        SW_EXPECT_EQUAL( 0, connectionID );
        SW_EXPECT_EQUAL( 100 + round, test::NetTestUtil::readMessageValue( buffer ) );
        SW_REQUIRE_TRUE( test::NetInboundReader{ cluster.getClient( 0 ) }.tryReadMessage( connectionID, channel, buffer ) );
        SW_EXPECT_EQUAL( 200 + round, test::NetTestUtil::readMessageValue( buffer ) );
        if ( round == 1 )
            break;
        // 서버가 끊는다 — 봉인한 끊기 패킷을 클라이언트가 잠금 밖에서 열어 Remote 로 끊는다. 서버가 끊김 사건을 꺼내야 슬롯 0 을 다시 준다.
        cluster.getServer().disconnect( 0, NetLinger::none() );
        cluster.run( 0.2 );
        SW_REQUIRE_TRUE( cluster.getClient( 0 ).getConnectionState( 0 ) == NetConnectionState::Disconnected );
        vector<NetEndpointEvent> listEvent;
        test::NetInboundReader{ cluster.getServer() }.takeEvents( listEvent );
        test::NetInboundReader{ cluster.getClient( 0 ) }.takeEvents( listEvent );
        SW_REQUIRE_TRUE( cluster.getClient( 0 ).connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
        cluster.run( 0.3 );
        SW_REQUIRE_TRUE( cluster.isEveryLoopbackClientConnected() );
    }
    SW_EXPECT_EQUAL( static_cast<uint64>( 0 ), cluster.getServer().getCounters()._authenticationFailureCount );
    SW_EXPECT_EQUAL( static_cast<uint64>( 0 ), cluster.getClient( 0 ).getCounters()._authenticationFailureCount );
    SW_EXPECT_EQUAL( static_cast<uint64>( 0 ), cluster.getServer().getCounters()._replayRejectedCount );
}

/**
 * @brief [NetPacketSealerTest] 연결의 주체는 끊김 사건을 꺼낼 때까지 남는다 — 끊긴 연결이 남긴 메시지를 계정 없는 손님(0)의 것으로 판정하지 않는다. 꺼낸 뒤에는 0 이고, 같은 번호의 새 연결은 자기 주체를 받는다
 * @details 변이: 주체를 키와 함께 지우거나 Connected 인 연결에만 답하면, 메시지를 꺼낸 뒤와 게임이 끊은 뒤의 단언이 0 을 받아 진다.
 */
SW_TEST_CASE( NetPacketSealerTest, PrincipalOutlivesTheConnectionUntilItsDisconnectEventIsPolled )
{
    constexpr uint64              kFirstPrincipal  = 0x1111;
    constexpr uint64              kSecondPrincipal = 0x2222;
    test::FakeNetSecurityProvider provider;
    NetPacketSealerTestInternal::enableSessionCrypto( provider );
    FixedPrincipalAuthenticator authenticator;
    authenticator._secret._arrByte[0] = 0x17;
    authenticator._principalID        = kFirstPrincipal;
    NetConnectCredentials credentials;
    credentials._arrToken[0] = 0x42;
    credentials._tokenSize   = 8;
    credentials._secret      = authenticator._secret;

    NetEndpointDesc settings;
    settings._debugHold                      = NetDebugHold::Off;
    settings._maxConnections                 = 1; // 다시 붙은 연결이 같은 번호(0)를 받는다
    settings._security._mode                 = NetSecurityMode::Encrypted;
    settings._security._pProvider            = &provider;
    NetEndpointDesc serverSettings           = settings;
    serverSettings._security._pAuthenticator = &authenticator;
    test::LoopbackCluster cluster( 6u );
    SW_REQUIRE_TRUE( cluster.addEndpoint( 4000, serverSettings ).has_value() );
    SW_REQUIRE_TRUE( cluster.addEndpoint( 5000, settings ).has_value() );
    NetEndpoint& server = cluster.getServer();
    NetEndpoint& client = cluster.getClient( 0 );
    SW_REQUIRE_TRUE( server.listen() );
    SW_REQUIRE_TRUE( client.connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ), &credentials } ) );
    cluster.run( 0.5 );
    SW_REQUIRE_TRUE( server.getConnectionState( 0 ) == NetConnectionState::Connected );
    SW_EXPECT_EQUAL( kFirstPrincipal, server.getConnectionPrincipal( 0 ) );
    SW_EXPECT_EQUAL( uint64( 0 ), client.getConnectionPrincipal( 0 ) ); // 클라이언트는 주체를 모른다
    SW_EXPECT_EQUAL( uint64( 0 ), server.getConnectionPrincipal( 1 ) ); // 없는 번호
    NetInbound inbound;
    server.pollInbound( inbound ); // 연결 사건을 비운다

    // 클라이언트가 요청을 보내고 바로 나간다. 서버는 그동안 한 번도 꺼내지 않는다.
    SW_REQUIRE_TRUE( client.send( NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered, test::NetTestUtil::makeMessage( 7 ) ) );
    client.disconnect( 0, NetLinger::waitUpTo( Duration::fromSeconds( 10 ) ) );
    cluster.run( 3.0 );
    SW_REQUIRE_TRUE( server.getConnectionState( 0 ) == NetConnectionState::Disconnected );
    server.pollInbound( inbound );
    SW_REQUIRE_EQUAL( size_t( 1 ), inbound._listMessage.size() );
    SW_EXPECT_TRUE( inbound._listEvent.empty() );
    SW_EXPECT_EQUAL( kFirstPrincipal, server.getConnectionPrincipal( inbound._listMessage[0]._connectionID ) );
    server.pollInbound( inbound );
    SW_REQUIRE_EQUAL( size_t( 1 ), inbound._listEvent.size() );
    SW_EXPECT_TRUE( inbound._listEvent[0]._type == NetEndpointEvent::Type::Disconnected );
    SW_EXPECT_EQUAL( uint64( 0 ), server.getConnectionPrincipal( 0 ) );

    // 다른 계정이 같은 번호로 붙는다. 이번에는 게임이 끊는다 — 비우는 동안에도, 닫힌 뒤 사건을 꺼내기 전에도 미뤄 둔 요청의 주인은 그 계정이다.
    vector<NetEndpointEvent> listClientEvent;
    test::NetInboundReader{ client }.takeEvents( listClientEvent );
    authenticator._principalID = kSecondPrincipal;
    SW_REQUIRE_TRUE( client.connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ), &credentials } ) );
    cluster.run( 0.5 );
    SW_REQUIRE_TRUE( server.getConnectionState( 0 ) == NetConnectionState::Connected );
    SW_EXPECT_EQUAL( kSecondPrincipal, server.getConnectionPrincipal( 0 ) );
    server.pollInbound( inbound );
    server.disconnect( 0, NetLinger::waitUpTo( Duration::fromSeconds( 1 ) ) );
    SW_EXPECT_EQUAL( kSecondPrincipal, server.getConnectionPrincipal( 0 ) );
    cluster.run( 2.0 );
    SW_REQUIRE_TRUE( server.getConnectionState( 0 ) == NetConnectionState::Disconnected );
    SW_EXPECT_EQUAL( kSecondPrincipal, server.getConnectionPrincipal( 0 ) );
    server.pollInbound( inbound );
    SW_REQUIRE_EQUAL( size_t( 1 ), inbound._listEvent.size() );
    SW_EXPECT_EQUAL( uint64( 0 ), server.getConnectionPrincipal( 0 ) );
}

/** @brief [NetPacketSealerTest] 클라이언트의 주소가 바뀌면(이동망 · NAT 재매핑) 서버가 새 주소를 확인하고 연결을 이어 간다 — 주소로만 찾으면 5 초 뒤 끊긴다 */
SW_TEST_CASE( NetPacketSealerTest, EncryptedConnectionFollowsTheClientToANewAddress )
{
    test::FakeNetSecurityProvider provider;
    NetPacketSealerTestInternal::enableSessionCrypto( provider );
    NetEndpointDesc settings;
    settings._debugHold           = NetDebugHold::Off;
    settings._security._mode      = NetSecurityMode::Encrypted;
    settings._security._pProvider = &provider;
    LoopbackNetwork             network;
    LoopbackNetwork::Transport* pServerTransport = network.createEndpoint( 4000 );
    LoopbackNetwork::Transport* pOldTransport    = network.createEndpoint( 4001 );
    LoopbackNetwork::Transport* pNewTransport    = network.createEndpoint( 4002 );
    LoopbackNetwork::Transport* pOtherTransport  = network.createEndpoint( 4003 ); // 공격자
    ReboundTransport            clientTransport;
    clientTransport._pCurrent = pOldTransport;
    NetEndpoint server;
    NetEndpoint client;
    SW_REQUIRE_TRUE( server.initialize( pServerTransport, settings ) );
    SW_REQUIRE_TRUE( client.initialize( &clientTransport, settings ) );
    SW_REQUIRE_TRUE( server.listen() );
    SW_REQUIRE_TRUE( client.connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    MonotonicNanoseconds time = MonotonicNanoseconds{};
    const auto           run  = [&]( float64 seconds )
    {
        for ( int32 frameIndex = 0; static_cast<float64>( frameIndex ) / 60.0 < seconds; ++frameIndex )
        {
            time += Duration::fromSeconds( 1 ) / 60;
            client.update( time );
            server.update( time );
        }
    };
    run( 0.5 );
    SW_REQUIRE_TRUE( client.getConnectionState( 0 ) == NetConnectionState::Connected );
    SW_EXPECT_TRUE( server.getConnectionAddress( 0 ) == NetAddress::makeLoopback( 4001 ) );

    clientTransport._pCurrent = pNewTransport;
    run( 10.0 );
    SW_REQUIRE_TRUE( server.getConnectionState( 0 ) == NetConnectionState::Connected );
    SW_REQUIRE_TRUE( client.getConnectionState( 0 ) == NetConnectionState::Connected );
    SW_EXPECT_TRUE( server.getConnectionAddress( 0 ) == NetAddress::makeLoopback( 4002 ) );
    SW_REQUIRE_TRUE( server.send( NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered, test::NetTestUtil::makeMessage( 77 ) ) );
    run( 0.3 );
    int32          connectionID = -1;
    NetChannelType channel      = NetChannelType::Unreliable;
    SecretBuffer   buffer;
    SW_REQUIRE_TRUE( test::NetInboundReader{ client }.tryReadMessage( connectionID, channel, buffer ) );
    SW_EXPECT_EQUAL( 77, test::NetTestUtil::readMessageValue( buffer ) );

    // 가로챈 진짜 패킷이 남의 주소에서 온다 — 경로 확인에 답하지 못하므로 트래픽을 돌리지 못한다.
    clientTransport._pRelay = pOtherTransport;
    run( 3.0 );
    SW_EXPECT_TRUE( server.getConnectionState( 0 ) == NetConnectionState::Connected );
    SW_EXPECT_TRUE( server.getConnectionAddress( 0 ) == NetAddress::makeLoopback( 4002 ) );
    clientTransport._pRelay = nullptr;
    run( 1.0 );
    // 이미 받은 패킷을 다시 보내면 재전송 창이 거른다 — 묻지도 않는다.
    const uint64 replayedCount = server.getCounters()._replayRejectedCount;
    SW_EXPECT_TRUE( pOtherTransport->send( NetAddress::makeLoopback( 4000 ), clientTransport._lastBytes.data(), static_cast<int32>( clientTransport._lastBytes.size() ) ) );
    run( 0.5 );
    SW_EXPECT_EQUAL( replayedCount + 1, server.getCounters()._replayRejectedCount );
    SW_EXPECT_TRUE( server.getConnectionAddress( 0 ) == NetAddress::makeLoopback( 4002 ) );
    SW_EXPECT_EQUAL( static_cast<uint64>( 0 ), server.getCounters()._authenticationFailureCount );
}

/**
 * @brief [NetPacketSealerTest] 암호화 방식에서도 답이 부른 패킷보다 크지 않다 — 키와 태그가 붙는 수락, 자른 응답의 되풀이, 새 주소의 경로 확인, 닫힌 연결의 봉인된 끊김 알림
 */
SW_TEST_CASE( NetPacketSealerTest, EncryptedRepliesNeverExceedWhatAskedForThem )
{
    using PacketType = NetEndpoint::PacketType;
    using test::NetTestUtil;
    test::FakeNetSecurityProvider provider;
    NetPacketSealerTestInternal::enableSessionCrypto( provider );
    NetEndpointDesc settings;
    settings._debugHold           = NetDebugHold::Off;
    settings._security._mode      = NetSecurityMode::Encrypted;
    settings._security._pProvider = &provider;
    LoopbackNetwork             network;
    test::RecordingTransport    serverTransport( network.createEndpoint( 4000 ) );
    LoopbackNetwork::Transport* pClient = network.createEndpoint( 5000 );
    LoopbackNetwork::Transport* pOther  = network.createEndpoint( 6000 );
    test::RecordingTransport    clientTransport( pClient );
    NetEndpoint                 server;
    NetEndpoint                 client;
    SW_REQUIRE_TRUE( server.initialize( &serverTransport, settings ) );
    SW_REQUIRE_TRUE( client.initialize( &clientTransport, settings ) );
    SW_REQUIRE_TRUE( server.listen() );
    SW_REQUIRE_TRUE( client.connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    MonotonicNanoseconds time = MonotonicNanoseconds{};
    const auto           run  = [&]( int32 frameCount )
    {
        for ( int32 frame = 0; frame < frameCount; ++frame )
        {
            time += Duration::fromSeconds( 1 ) / 60;
            client.update( time );
            server.update( time );
        }
    };
    run( 30 );
    SW_REQUIRE_TRUE( client.getConnectionState( 0 ) == NetConnectionState::Connected );
    const vector<uint8> request  = clientTransport.findLastSent( PacketType::ConnectRequest );
    const vector<uint8> response = clientTransport.findLastSent( PacketType::ChallengeResponse );
    SW_EXPECT_TRUE( serverTransport.findLastSent( PacketType::Challenge ).size() <= request.size() );
    SW_EXPECT_TRUE( serverTransport.findLastSent( PacketType::Accepted ).size() <= response.size() );

    // 요청과, 솔트까지만 남긴 응답에는 그보다 큰 수락을 보내지 않는다. 온전한 응답에는 하나씩 보낸다.
    serverTransport.clear();
    NetTestUtil::sendRaw( *pClient, request, 10 );
    NetTestUtil::sendRaw( *pClient, NetTestUtil::resizePacket( response, static_cast<int32>( request.size() ) ), 10 );
    run( 2 );
    SW_EXPECT_EQUAL( 0, serverTransport.sumSent( PacketType::Accepted )._sentCount );
    NetTestUtil::sendRaw( *pClient, response, 3 );
    run( 2 );
    SW_EXPECT_EQUAL( 3, serverTransport.sumSent( PacketType::Accepted )._sentCount );
    SW_EXPECT_TRUE( serverTransport.sumSent( PacketType::Accepted )._sentBytes <= 3 * static_cast<int32>( response.size() ) );

    // 진짜 패킷이 남의 주소에서 온다 — 경로 확인은 재요청 간격마다 하나이고 그 주소에서 온 것보다 많지 않다.
    serverTransport.clear();
    clientTransport._pRelay = pOther;
    run( 60 );
    clientTransport._pRelay                        = nullptr;
    const test::RecordingTransport::Traffic probed = serverTransport.getTraffic( pOther->getLocalAddress() );
    SW_EXPECT_TRUE( probed._sentCount > 0 );
    SW_EXPECT_TRUE( probed._sentCount <= static_cast<int32>( 1.0 / settings._connectRetryInterval.toSeconds() ) + 1 );
    SW_EXPECT_TRUE( probed._sentBytes <= probed._receivedBytes );

    // 닫힌 연결에 쏟는 봉인된 패킷 — 봉인된 끊김 알림도 재요청 간격마다 하나다.
    const vector<uint8> payload = clientTransport.findLastSent( PacketType::Payload );
    SW_REQUIRE_TRUE( payload.empty() == false );
    server.disconnect( 0, NetLinger::none() );
    serverTransport.clear();
    for ( int32 frame = 0; frame < 60; ++frame )
    {
        time += Duration::fromSeconds( 1 ) / 60;
        NetTestUtil::sendRaw( *pClient, payload, 5 );
        server.update( time );
    }
    const test::RecordingTransport::Traffic closed = serverTransport.getTraffic( pClient->getLocalAddress() );
    SW_EXPECT_TRUE( closed._sentCount > 0 );
    SW_EXPECT_TRUE( closed._sentCount <= static_cast<int32>( 1.0 / settings._connectRetryInterval.toSeconds() ) + 1 );
    SW_EXPECT_TRUE( closed._sentBytes <= closed._receivedBytes );
    SW_EXPECT_TRUE( serverTransport.findLastSent( PacketType::Disconnect ).size() <= payload.size() );
}

/**
 * @brief [NetPacketSealerTest] 거절된 챌린지 응답도 챌린지를 쓴다. 같은 응답을 되풀이하면 증명 확인 · 키 교환 없이 같은 거절만 받고, 새로 붙으면(새 챌린지) 다시 확인한다
 * @details 변이: 챌린지를 슬롯을 열 때만 쓰면 되풀이마다 인증기가 불려 호출 수가 6 이 된다.
 */
SW_TEST_CASE( NetPacketSealerTest, RejectedChallengeResponseIsNotCheckedTwice )
{
    using PacketType = NetEndpoint::PacketType;
    using test::NetTestUtil;
    SW_EXPECT_LOG( "Net.ServerRefused" ); // 서버가 모든 토큰을 거절하는 시험이라 클라이언트가 거절 경고를 남긴다
    test::FakeNetSecurityProvider provider;
    NetPacketSealerTestInternal::enableSessionCrypto( provider );
    CountingRejectAuthenticator authenticator;
    NetEndpointDesc             settings;
    settings._debugHold                      = NetDebugHold::Off;
    settings._security._mode                 = NetSecurityMode::Encrypted;
    settings._security._pProvider            = &provider;
    NetEndpointDesc serverSettings           = settings;
    serverSettings._security._pAuthenticator = &authenticator;
    LoopbackNetwork             network;
    test::RecordingTransport    serverTransport( network.createEndpoint( 4000 ) );
    LoopbackNetwork::Transport* pClient = network.createEndpoint( 5000 );
    test::RecordingTransport    clientTransport( pClient );
    NetEndpoint                 server;
    NetEndpoint                 client;
    SW_REQUIRE_TRUE( server.initialize( &serverTransport, serverSettings ) );
    SW_REQUIRE_TRUE( client.initialize( &clientTransport, settings ) );
    SW_REQUIRE_TRUE( server.listen() );
    NetConnectCredentials credentials;
    credentials._arrToken[0] = 0x42;
    credentials._tokenSize   = 8;
    SW_REQUIRE_TRUE( client.connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ), &credentials } ) );
    MonotonicNanoseconds time = MonotonicNanoseconds{};
    const auto           run  = [&]( int32 frameCount )
    {
        for ( int32 frame = 0; frame < frameCount; ++frame )
        {
            time += Duration::fromSeconds( 1 ) / 60;
            client.update( time );
            server.update( time );
        }
    };
    run( 30 );
    SW_REQUIRE_TRUE( client.getConnectionState( 0 ) == NetConnectionState::Disconnected ); // 서버가 모르는 토큰으로 거절했다
    SW_REQUIRE_EQUAL( 1, authenticator._callCount );
    const vector<uint8> response = clientTransport.findLastSent( PacketType::ChallengeResponse );
    SW_REQUIRE_TRUE( response.empty() == false );

    // 거절을 잃은 클라이언트처럼 같은 응답을 되풀이한다.
    serverTransport.clear();
    NetTestUtil::sendRaw( *pClient, response, 5 );
    run( 2 );
    SW_EXPECT_EQUAL( 1, authenticator._callCount );
    SW_EXPECT_EQUAL( 5, serverTransport.sumSent( PacketType::Denied )._sentCount );
    SW_EXPECT_EQUAL( static_cast<uint64>( 1 ), server.getCounters()._authenticationFailureCount );

    // 음성 대조: 막는 것은 같은 챌린지의 되풀이뿐이다. 새 연결은 새 솔트 · 새 챌린지라 다시 확인한다.
    SW_REQUIRE_TRUE( client.connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ), &credentials } ) );
    run( 30 );
    SW_EXPECT_EQUAL( 2, authenticator._callCount );
}

/**
 * @brief [NetPacketSealerTest] 인증기가 보류한 응답에는 답하지 않고, 받을 수 있게 되면 같은 접속이 새 티켓 없이 붙는다. 쏟아부은 되풀이는 다시 묻지 않고, 증명이 틀리면 보류 중에도 거절한다
 * @details 고치기 전에는 배정 명단을 읽기 전에 온 접속이 거절돼 클라이언트가 티켓을 새로 받아야 했다.
 */
SW_TEST_CASE( NetPacketSealerTest, PendingAuthenticationWaitsForTheSameResponse )
{
    using PacketType = NetEndpoint::PacketType;
    using test::NetTestUtil;
    SW_EXPECT_LOG( "Net.ServerRefused" ); // 마지막 접속은 세션 비밀이 틀려 거절된다
    test::FakeNetSecurityProvider provider;
    NetPacketSealerTestInternal::enableSessionCrypto( provider );
    FixedPrincipalAuthenticator authenticator;
    authenticator._secret._arrByte[0] = 0x17;
    authenticator._principalID        = 7;
    authenticator._result             = NetAuthenticationResult::Pending;
    NetEndpointDesc settings;
    settings._debugHold                      = NetDebugHold::Off;
    settings._security._mode                 = NetSecurityMode::Encrypted;
    settings._security._pProvider            = &provider;
    NetEndpointDesc serverSettings           = settings;
    serverSettings._security._pAuthenticator = &authenticator;
    LoopbackNetwork             network;
    test::RecordingTransport    serverTransport( network.createEndpoint( 4000 ) );
    LoopbackNetwork::Transport* pClient = network.createEndpoint( 5000 );
    test::RecordingTransport    clientTransport( pClient );
    NetEndpoint                 server;
    NetEndpoint                 client;
    SW_REQUIRE_TRUE( server.initialize( &serverTransport, serverSettings ) );
    SW_REQUIRE_TRUE( client.initialize( &clientTransport, settings ) );
    SW_REQUIRE_TRUE( server.listen() );
    NetConnectCredentials credentials;
    credentials._arrToken[0] = 0x42;
    credentials._tokenSize   = 8;
    credentials._secret      = authenticator._secret;
    SW_REQUIRE_TRUE( client.connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ), &credentials } ) );
    MonotonicNanoseconds time = MonotonicNanoseconds{};
    const auto           run  = [&]( int32 frameCount )
    {
        for ( int32 frame = 0; frame < frameCount; ++frame )
        {
            time += Duration::fromSeconds( 1 ) / 60;
            client.update( time );
            server.update( time );
        }
    };
    run( 60 );
    SW_EXPECT_TRUE( client.getConnectionState( 0 ) == NetConnectionState::Connecting );
    SW_EXPECT_EQUAL( 0, serverTransport.sumSent( PacketType::Denied )._sentCount );
    SW_EXPECT_TRUE( authenticator._callCount > 1 ); // 되풀이한 응답마다 다시 물었다
    SW_EXPECT_EQUAL( static_cast<uint64>( 0 ), server.getCounters()._authenticationFailureCount );

    const vector<uint8> response = clientTransport.findLastSent( PacketType::ChallengeResponse );
    SW_REQUIRE_TRUE( response.empty() == false );
    const int32 callCount = authenticator._callCount;
    NetTestUtil::sendRaw( *pClient, response, 50 );
    run( 1 );
    SW_EXPECT_TRUE( authenticator._callCount <= callCount + 1 );

    authenticator._result = NetAuthenticationResult::Accepted;
    run( 30 );
    SW_REQUIRE_TRUE( client.getConnectionState( 0 ) == NetConnectionState::Connected );
    SW_EXPECT_EQUAL( uint64( 7 ), server.getConnectionPrincipal( 0 ) );

    // 엿본 토큰만 가진 쪽은 세션 비밀이 없어 증명이 틀린다.
    authenticator._result = NetAuthenticationResult::Pending;
    test::RecordingTransport otherTransport( network.createEndpoint( 5001 ) );
    NetEndpoint              other;
    SW_REQUIRE_TRUE( other.initialize( &otherTransport, settings ) );
    credentials._secret._arrByte[0] = 0x18;
    SW_REQUIRE_TRUE( other.connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ), &credentials } ) );
    for ( int32 frame = 0; frame < 30; ++frame )
    {
        time += Duration::fromSeconds( 1 ) / 60;
        other.update( time );
        client.update( time );
        server.update( time );
    }
    SW_EXPECT_TRUE( other.getConnectionState( 0 ) == NetConnectionState::Disconnected );
    SW_EXPECT_EQUAL( static_cast<uint64>( 1 ), server.getCounters()._authenticationFailureCount );
}

/**
 * @brief [NetPacketSealerTest] 한 주소의 인증 실패가 몫(몰아서 10 번)을 넘으면 서버는 인증기를 부르지 않고 같은 거절로 답한다
 * @details 고치기 전에는 주소별 셈이 없어 새 챌린지로 다시 붙을 때마다 인증기(엔드포인트 잠금을 쥔 채 도는 조회)가 불렸다 — 호출 수가 12 가 되어 진다.
 */
SW_TEST_CASE( NetPacketSealerTest, AuthenticationFailuresPerAddressAreLimited )
{
    constexpr int32 kAttemptCount = 12;
    SW_EXPECT_LOG( "Net.ServerRefused" ); // 서버가 모든 토큰을 거절하는 시험이라 클라이언트가 거절 경고를 남긴다
    test::FakeNetSecurityProvider provider;
    NetPacketSealerTestInternal::enableSessionCrypto( provider );
    CountingRejectAuthenticator authenticator;
    NetEndpointDesc             settings;
    settings._debugHold                      = NetDebugHold::Off;
    settings._security._mode                 = NetSecurityMode::Encrypted;
    settings._security._pProvider            = &provider;
    NetEndpointDesc serverSettings           = settings;
    serverSettings._security._pAuthenticator = &authenticator;
    LoopbackNetwork network;
    NetEndpoint     server;
    NetEndpoint     client;
    SW_REQUIRE_TRUE( server.initialize( network.createEndpoint( 4000 ), serverSettings ) );
    SW_REQUIRE_TRUE( client.initialize( network.createEndpoint( 5000 ), settings ) );
    SW_REQUIRE_TRUE( server.listen() );
    NetConnectCredentials credentials;
    credentials._arrToken[0]  = 0x42;
    credentials._tokenSize    = 8;
    MonotonicNanoseconds time = MonotonicNanoseconds{};
    for ( int32 attempt = 0; attempt < kAttemptCount; ++attempt ) // 12 번 x 20 프레임 = 4 초 — 버킷이 하나 다시 차는 6 초 안이다
    {
        SW_REQUIRE_TRUE( client.connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ), &credentials } ) );
        for ( int32 frame = 0; frame < 20; ++frame )
        {
            time += Duration::fromSeconds( 1 ) / 60;
            client.update( time );
            server.update( time );
        }
        SW_REQUIRE_TRUE( client.getConnectionState( 0 ) == NetConnectionState::Disconnected );
    }
    SW_EXPECT_EQUAL( 10, authenticator._callCount );
    SW_EXPECT_EQUAL( static_cast<uint64>( kAttemptCount ), server.getCounters()._authenticationFailureCount );
}

/** @brief [NetPacketSealerTest] 세션 비밀은 사라질 때 바이트를 지운다 — 핸드셰이크가 스택에 둔 사본이 남지 않는다 */
SW_TEST_CASE( NetPacketSealerTest, SessionSecretIsWipedOnDestruction )
{
    alignas( NetSessionSecret ) uint8 arrStorage[sizeof( NetSessionSecret )]{};
    NetSessionSecret* const           pSecret = new ( arrStorage ) NetSessionSecret{};
    Memory::set( pSecret->_arrByte, 0xAB, sizeof( pSecret->_arrByte ) );
    pSecret->~NetSessionSecret();
    for ( const uint8 value : arrStorage )
    {
        SW_EXPECT_EQUAL( uint8( 0 ), value );
    }
}

SW_TEST_FILE_END()
