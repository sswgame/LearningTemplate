#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Hash/HashUtil.h"
#include "Core/Network/Connection/NetEndpoint.h"
#include "Core/Network/Security/INetSecurityProvider.h"
#include "Core/Network/Security/NetPacketSealer.h"
#include "Core/Network/Tests/LoopbackCluster.h"
#include "Core/Network/Tests/NetTestUtil.h"
#include "Core/Network/Transport/INetTransport.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Serialization/LittleEndianUtil.h"
#include "Core/TestFramework/TestCaseRegistration.h"

#include <cstring>

// NetPacketSealer — 봉인한 본문을 반대 방향 키로 열고, 재전송 · 변조 · 짧은 본문을 결과 종류로 가른다.
// 키 유도는 양쪽이 같은 키를 만들고, 키 확인 태그와 증명 태그는 입력(슬롯 번호 · 솔트 · 토큰)이 하나라도 다르면 맞지 않는다.
// 엔드포인트는 암호화 방식으로 붙어 메시지를 주고받고(복호는 잠금 밖 — 받는 키는 update 스레드 소유), 끊긴 슬롯에 다시 붙으면 새 키로 연다.
// 암호 구현은 Engine 이라 바이트를 섞는 가짜 제공자로 본다. 가짜 X25519 는 공개 키 = 비밀 키, 공유 비밀 = 둘의 XOR 이라 양쪽이 같은 값을 얻는다.

using namespace sw;

namespace
{
    /** @brief 바이트를 FNV-1a 64 로 섞습니다. 가짜 AEAD 태그와 가짜 HKDF 출력에 씁니다. */
    struct ByteMixer
    {
        static void mix( uint64& inoutHash, const uint8* pData, int32 size )
        {
            for ( int32 index = 0; index < size; ++index )
            {
                inoutHash = HashUtil::fnvStep64( inoutHash, pData[index] );
            }
        }

        /** @brief @p hash 에서 바이트 @p size 개를 뽑습니다. */
        static void spread( uint64 hash, uint8* pOut, int32 size )
        {
            for ( int32 index = 0; index < size; ++index )
            {
                hash        = HashUtil::fnvStep64( hash, static_cast<uint64>( index ) );
                pOut[index] = static_cast<uint8>( hash >> 56 );
            }
        }
    };

    /** @brief 키 · nonce · AAD · 암호문을 섞은 값을 태그로 쓰는 가짜 AEAD 입니다. 평문은 키 첫 바이트와 XOR 합니다. */
    class MixingAEAD final : public INetAEAD
    {
    public:
        explicit MixingAEAD( const uint8* pKey ) { std::memcpy( _arrKey, pKey, sizeof( _arrKey ) ); }

        [[nodiscard]] bool seal( const uint8* pNonce, const uint8* pAad, int32 aadSize, const uint8* pPlain, int32 plainSize, uint8* pOut ) override
        {
            for ( int32 index = 0; index < plainSize; ++index )
            {
                pOut[index] = static_cast<uint8>( pPlain[index] ^ _arrKey[0] );
            }
            computeTag( pNonce, pAad, aadSize, pOut, plainSize, pOut + plainSize );
            return true;
        }

        [[nodiscard]] bool open( const uint8* pNonce, const uint8* pAad, int32 aadSize, const uint8* pCipher, int32 cipherSize, uint8* pOut ) override
        {
            const int32 plainSize = cipherSize - NetSecurityConstant::kAEADTagSize;
            if ( plainSize < 0 )
                return false;
            uint8 arrTag[NetSecurityConstant::kAEADTagSize];
            computeTag( pNonce, pAad, aadSize, pCipher, plainSize, arrTag );
            if ( std::memcmp( arrTag, pCipher + plainSize, sizeof( arrTag ) ) != 0 )
                return false;
            for ( int32 index = 0; index < plainSize; ++index )
            {
                pOut[index] = static_cast<uint8>( pCipher[index] ^ _arrKey[0] );
            }
            return true;
        }

    private:
        void computeTag( const uint8* pNonce, const uint8* pAad, int32 aadSize, const uint8* pCipher, int32 cipherSize, uint8* pOutTag ) const
        {
            uint64 hash = HashUtil::kFNVOffset64;
            ByteMixer::mix( hash, _arrKey, static_cast<int32>( sizeof( _arrKey ) ) );
            ByteMixer::mix( hash, pNonce, NetSecurityConstant::kAEADNonceSize );
            ByteMixer::mix( hash, pAad, aadSize );
            ByteMixer::mix( hash, pCipher, cipherSize );
            ByteMixer::spread( hash, pOutTag, NetSecurityConstant::kAEADTagSize );
        }

    private:
        uint8 _arrKey[NetSecurityConstant::kAEADKeySize]{};
    };

    /** @brief 가짜 키 교환 · HKDF · AEAD 만 하는 제공자입니다. 나머지 연산은 쓰이지 않는다. */
    class MixingSecurityProvider final : public INetSecurityProvider
    {
    public:
        int32       _keyPairCount{ 0 };
        const utf8* getName() const override { return "Mixing"; }

        bool fillRandomBytes( uint8* pOut, int32 size ) override
        {
            (void)pOut;
            (void)size;
            return false;
        }
        bool makeX25519KeyPair( NetX25519KeyPair& outKeyPair ) override
        {
            ++_keyPairCount;
            for ( int32 index = 0; index < NetSecurityConstant::kX25519KeySize; ++index )
            {
                outKeyPair._arrPrivateKey[index] = static_cast<uint8>( _keyPairCount * 37 + index );
                outKeyPair._arrPublicKey[index]  = outKeyPair._arrPrivateKey[index];
            }
            return true;
        }
        bool computeX25519SharedSecret( const uint8* pPrivateKey, const uint8* pPeerPublicKey, uint8* pOutSecret ) override
        {
            for ( int32 index = 0; index < NetSecurityConstant::kX25519KeySize; ++index )
            {
                pOutSecret[index] = static_cast<uint8>( pPrivateKey[index] ^ pPeerPublicKey[index] );
            }
            return true;
        }
        bool computeHKDFSHA256( const uint8* pSecret, int32 secretSize, const uint8* pSalt, int32 saltSize, const uint8* pInfo, int32 infoSize, uint8* pOut,
                                int32 outSize ) override
        {
            uint64 hash = HashUtil::kFNVOffset64;
            ByteMixer::mix( hash, pSecret, secretSize );
            ByteMixer::mix( hash, pSalt, saltSize );
            ByteMixer::mix( hash, pInfo, infoSize );
            ByteMixer::spread( hash, pOut, outSize );
            return true;
        }
        bool computePasswordHash( const uint8* pPassword, int32 passwordSize, const uint8* pSalt, int32 saltSize, const NetPasswordHashParams& params, uint8* pOut,
                                  int32 outSize ) override
        {
            (void)pPassword;
            (void)passwordSize;
            (void)pSalt;
            (void)saltSize;
            (void)params;
            (void)pOut;
            (void)outSize;
            return false;
        }
        unique_ptr<INetAEAD> createAEAD( NetAEADAlgorithm algorithm, const uint8* pKey ) override
        {
            (void)algorithm;
            return make_unique<MixingAEAD>( pKey );
        }
        expected<unique_ptr<ITLSContext>> createTLSContext( const TLSContextConfig& settings ) override
        {
            (void)settings;
            return sw::unexpected( Error{ ErrorKind::Unsupported, "not supported" } );
        }
        [[nodiscard]] bool createSelfSignedCertificate( string_view commonName, int32 validDays, string& outCertificatePem, string& outPrivateKeyPem ) override
        {
            (void)commonName;
            (void)validDays;
            (void)outCertificatePem;
            (void)outPrivateKeyPem;
            return false;
        }
        bool computeCertificateSHA256( const string& certificatePem, string& outHex ) override
        {
            (void)certificatePem;
            (void)outHex;
            return false;
        }
        bool computeSHA256( const uint8* pData, int32 dataSize, uint8* pOutDigest ) override
        {
            (void)pData;
            (void)dataSize;
            (void)pOutDigest;
            return false;
        }
        bool verifySignature( const NetPublicKey& publicKey, const uint8* pData, int32 dataSize, const uint8* pSignature, int32 signatureSize ) override
        {
            (void)publicKey;
            (void)pData;
            (void)dataSize;
            (void)pSignature;
            (void)signatureSize;
            return false;
        }
        [[nodiscard]] bool createSigningKeyPair( NetSignatureAlgorithm algorithm, string& outPrivateKeyPem, NetPublicKey& outPublicKey ) override
        {
            (void)algorithm;
            (void)outPrivateKeyPem;
            (void)outPublicKey;
            return false;
        }
        bool signData( NetSignatureAlgorithm algorithm, string_view privateKeyPem, const uint8* pData, int32 dataSize, vector<uint8>& outSignatureBytes ) override
        {
            (void)algorithm;
            (void)privateKeyPem;
            (void)pData;
            (void)dataSize;
            (void)outSignatureBytes;
            return false;
        }
    };

    /** @brief 클라이언트의 전송입니다 — NAT 재매핑(`_pCurrent` 를 바꾼다)과 가로챈 패킷을 남의 주소로 다시 보내는 공격(`_pRelay`)을 흉내 낸다. */
    class ReboundTransport final : public INetTransport
    {
    public:
        vector<uint8>      _lastBytes{};
        LoopbackTransport* _pCurrent{ nullptr };
        LoopbackTransport* _pRelay{ nullptr }; ///< 있으면 보내는 것만 이 주소에서 나간다

        bool send( const NetAddress& to, const uint8* pData, int32 size ) override
        {
            _lastBytes.assign( pData, pData + size );
            return ( _pRelay != nullptr ? _pRelay : _pCurrent )->send( to, pData, size );
        }
        bool       receive( NetAddress& outFrom, vector<uint8>& outBuffer ) override { return _pCurrent->receive( outFrom, outBuffer ); }
        NetAddress getLocalAddress() const override { return _pCurrent->getLocalAddress(); }
        void       update( float64 time ) override { _pCurrent->update( time ); }
    };

    struct NetPacketSealerTestInternal
    {
        static constexpr uint64 kClientSalt = 0x1122334455667788ull;
        static constexpr uint64 kServerSalt = 0x0102030405060708ull;
        static constexpr uint32 kProtocolID = 0xAABBCCDDu;

        /** @brief 클라이언트와 서버의 암호 상태를 같은 키로 만듭니다. */
        static bool makeKeyedPair( MixingSecurityProvider& provider, NetSlotSecurity& outClient, NetSlotSecurity& outServer )
        {
            if ( provider.makeX25519KeyPair( outClient._keyPair ) == false )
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
    MixingSecurityProvider provider;
    NetSlotSecurity        client;
    NetSlotSecurity        server;
    SW_REQUIRE_TRUE( NetPacketSealerTestInternal::makeKeyedPair( provider, client, server ) );
    // 서버는 키를 만든 뒤 비밀 키를 지운다(공개 키는 수락을 다시 보낼 때 쓴다).
    SW_EXPECT_EQUAL( 0, static_cast<int32>( server._keyPair._arrPrivateKey[1] ) );
    SW_EXPECT_TRUE( server._keyPair._arrPublicKey[1] != 0 );

    NetPacketSealer clientSealer;
    BitWriter       writer;
    vector<uint8>   listPlain( 1, 0xEE ); // 연 평문은 뒤에 덧붙는다 — 앞의 바이트는 그대로
    const uint8     arrPlain[] = { 10, 20, 30, 40, 50 };
    SW_REQUIRE_TRUE( clientSealer.seal( client, 5, 0xCAFEBABEu, NetPacketSealerTestInternal::kProtocolID, false, arrPlain, 5, writer ) );
    SW_EXPECT_EQUAL( NetPacketSealer::kSecureHeadSize + 5 + NetSecurityConstant::kAEADTagSize, writer.getByteCount() );
    const vector<uint8> body( writer.getBytes().begin(), writer.getBytes().begin() + writer.getByteCount() );
    SW_EXPECT_EQUAL( 5, static_cast<int32>( body[0] ) );    // 종류
    SW_EXPECT_EQUAL( 0xBE, static_cast<int32>( body[1] ) ); // 연결 값은 리틀 엔디언
    SW_EXPECT_EQUAL( 0, static_cast<int32>( body[12] ) );   // 첫 패킷 번호 0 의 마지막 바이트(빅 엔디언)
    SW_EXPECT_EQUAL( static_cast<uint64>( 1 ), client._sendPacketNumber );

    SW_REQUIRE_TRUE( NetPacketSealer::open( server._receive, NetPacketSealerTestInternal::kProtocolID, body.data(), static_cast<int32>( body.size() ), listPlain ) ==
                     NetPacketSealer::OpenResult::Opened );
    SW_REQUIRE_EQUAL( 6, static_cast<int32>( listPlain.size() ) );
    SW_EXPECT_EQUAL( 0xEE, static_cast<int32>( listPlain[0] ) );
    SW_EXPECT_TRUE( std::memcmp( listPlain.data() + 1, arrPlain, sizeof( arrPlain ) ) == 0 );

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
    MixingSecurityProvider provider;
    NetSlotSecurity        client;
    NetSlotSecurity        server;
    SW_REQUIRE_TRUE( NetPacketSealerTestInternal::makeKeyedPair( provider, client, server ) );
    NetPacketSealer sealer;
    BitWriter       writer;
    vector<uint8>   listPlain;
    const uint8     arrPlain[] = { 1, 2, 3 };
    SW_REQUIRE_TRUE( sealer.seal( client, 5, 7u, NetPacketSealerTestInternal::kProtocolID, false, arrPlain, 3, writer ) );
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
    static constexpr uint64 kReserved = NetSessionKeys::kKeyConfirmPacketNumber;
    MixingSecurityProvider  provider;
    NetSlotSecurity         client;
    NetSlotSecurity         server;
    SW_REQUIRE_TRUE( NetPacketSealerTestInternal::makeKeyedPair( provider, client, server ) );
    NetPacketSealer sealer;
    BitWriter       writer;
    vector<uint8>   listPlain;
    const uint8     arrPlain[] = { 1, 2, 3 };

    client._sendPacketNumber = kReserved - 1;
    SW_REQUIRE_TRUE( sealer.seal( client, 5, 7u, NetPacketSealerTestInternal::kProtocolID, false, arrPlain, 3, writer ) );
    const vector<uint8> lastBody( writer.getBytes().begin(), writer.getBytes().begin() + writer.getByteCount() );
    SW_REQUIRE_TRUE( NetPacketSealer::open( server._receive, NetPacketSealerTestInternal::kProtocolID, lastBody.data(), static_cast<int32>( lastBody.size() ), listPlain ) ==
                     NetPacketSealer::OpenResult::Opened );

    // 보내는 쪽 — 예약 번호에서 멈추고 0 으로 감기지 않는다(감기면 nonce 재사용).
    SW_EXPECT_FALSE( sealer.seal( client, 5, 7u, NetPacketSealerTestInternal::kProtocolID, false, arrPlain, 3, writer ) );
    SW_EXPECT_EQUAL( kReserved, client._sendPacketNumber );

    // 받는 쪽 — 진짜 키로 봉인한(태그가 맞는) 예약 번호 본문을 손으로 만들어도 거절한다.
    vector<uint8> reservedBody( lastBody.begin(), lastBody.begin() + NetPacketSealer::kSecureHeadSize );
    for ( int32 index = 5; index < NetPacketSealer::kSecureHeadSize; ++index )
    {
        reservedBody[static_cast<size_t>( index )] = 0xFF; // 패킷 번호 8 바이트(빅 엔디언) = 2^64-1
    }
    uint8 arrAad[NetPacketSealer::kAadSize]{};
    LittleEndianUtil::writeUint32( arrAad, NetPacketSealerTestInternal::kProtocolID );
    std::memcpy( arrAad + 4, reservedBody.data(), NetPacketSealer::kSecureHeadSize );
    uint8 arrNonce[NetSecurityConstant::kAEADNonceSize]{};
    NetSessionKeys::makeNonce( client._keys._clientToServer._arrIv, kReserved, arrNonce );
    reservedBody.resize( static_cast<size_t>( NetPacketSealer::kSecureHeadSize + 3 + NetSecurityConstant::kAEADTagSize ) );
    SW_REQUIRE_TRUE( client._sendAEAD->seal( arrNonce, arrAad, NetPacketSealer::kAadSize, arrPlain, 3, reservedBody.data() + NetPacketSealer::kSecureHeadSize ) );
    SW_EXPECT_TRUE( NetPacketSealer::open( server._receive, NetPacketSealerTestInternal::kProtocolID, reservedBody.data(), static_cast<int32>( reservedBody.size() ),
                                           listPlain ) == NetPacketSealer::OpenResult::Replayed );
    SW_EXPECT_EQUAL( kReserved - 1, server._receive._replayWindow.getHighest() );
}

SW_TEST_CASE( NetPacketSealerTest, KeyConfirmTagBindsSlotIndexAndServerSalt )
{
    MixingSecurityProvider provider;
    NetSlotSecurity        client;
    NetSlotSecurity        server;
    SW_REQUIRE_TRUE( NetPacketSealerTestInternal::makeKeyedPair( provider, client, server ) );
    SW_REQUIRE_TRUE( NetPacketSealer::sealKeyConfirmTag( server, 3, NetPacketSealerTestInternal::kServerSalt ) );
    SW_EXPECT_TRUE( NetPacketSealer::isKeyConfirmTagValid( client, 3, NetPacketSealerTestInternal::kServerSalt, server._arrKeyConfirmTag ) );
    SW_EXPECT_FALSE( NetPacketSealer::isKeyConfirmTagValid( client, 4, NetPacketSealerTestInternal::kServerSalt, server._arrKeyConfirmTag ) );
    SW_EXPECT_FALSE( NetPacketSealer::isKeyConfirmTagValid( client, 3, NetPacketSealerTestInternal::kServerSalt + 1, server._arrKeyConfirmTag ) );
}

SW_TEST_CASE( NetPacketSealerTest, ProofTagBindsSecretSaltsKeyAndToken )
{
    MixingSecurityProvider provider;
    NetSessionSecret       secret;
    for ( int32 index = 0; index < NetSecurityConstant::kSHA256Size; ++index )
    {
        secret._arrByte[index] = static_cast<uint8>( 0xF0 ^ index );
    }
    uint8 arrPublic[NetSecurityConstant::kX25519KeySize]{};
    arrPublic[0] = 9;
    uint8 arrToken[NetSecurityConstant::kMaxTokenSize]{};
    arrToken[0] = 0x42;
    uint8 arrTag[NetSecurityConstant::kAEADTagSize]{};
    SW_REQUIRE_TRUE( NetPacketSealer::computeProofTag( provider, NetAEADAlgorithm::AES256Gcm, secret, 1, 2, arrPublic, arrToken, 8, arrTag ) );
    SW_EXPECT_TRUE( NetPacketSealer::isProofTagValid( provider, NetAEADAlgorithm::AES256Gcm, secret, 1, 2, arrPublic, arrToken, 8, arrTag ) );
    SW_EXPECT_FALSE( NetPacketSealer::isProofTagValid( provider, NetAEADAlgorithm::AES256Gcm, secret, 1, 3, arrPublic, arrToken, 8, arrTag ) );
    SW_EXPECT_FALSE( NetPacketSealer::isProofTagValid( provider, NetAEADAlgorithm::AES256Gcm, secret, 1, 2, arrPublic, arrToken, 7, arrTag ) );
    NetSessionSecret otherSecret = secret;
    otherSecret._arrByte[0] ^= 0x01u;
    SW_EXPECT_FALSE( NetPacketSealer::isProofTagValid( provider, NetAEADAlgorithm::AES256Gcm, otherSecret, 1, 2, arrPublic, arrToken, 8, arrTag ) );
    // 상한을 넘는 토큰은 AAD 를 만들지 않고 거절한다(스택 버퍼를 넘지 않는다).
    SW_EXPECT_FALSE( NetPacketSealer::computeProofTag( provider, NetAEADAlgorithm::AES256Gcm, secret, 1, 2, arrPublic, arrToken, NetSecurityConstant::kMaxTokenSize + 1,
                                                       arrTag ) );
}

SW_TEST_CASE( NetPacketSealerTest, EncryptedEndpointsExchangeAndReconnectWithFreshReceiveKeys )
{
    MixingSecurityProvider provider;
    NetEndpointConfig      settings;
    settings._maxConnections      = 1; // 다시 붙을 때 같은 슬롯(0)을 받는다 — 옛 연결의 받는 키를 지우고 새 키를 넣는 길
    settings._security._mode      = NetSecurityMode::Encrypted;
    settings._security._pProvider = &provider;
    test::LoopbackCluster cluster( 5u );
    test::NetTestUtil::addServerAndClient( cluster, settings );
    SW_REQUIRE_TRUE( cluster.connectClients( 30 ) );

    for ( int32 round = 0; round < 2; ++round )
    {
        SW_REQUIRE_TRUE( cluster.getClient( 0 ).sendMessage( 0, NetChannelKind::ReliableOrdered, test::NetTestUtil::makeMessage( 100 + round ) ) );
        SW_REQUIRE_TRUE( cluster.getServer().sendMessage( 0, NetChannelKind::ReliableOrdered, test::NetTestUtil::makeMessage( 200 + round ) ) );
        cluster.run( 0.2 );
        int32          connectionID = -1;
        NetChannelKind channel      = NetChannelKind::Unreliable;
        vector<uint8>  buffer;
        SW_REQUIRE_TRUE( cluster.getServer().receiveMessage( connectionID, channel, buffer ) );
        SW_EXPECT_EQUAL( 0, connectionID );
        SW_EXPECT_EQUAL( 100 + round, test::NetTestUtil::readMessageValue( buffer ) );
        SW_REQUIRE_TRUE( cluster.getClient( 0 ).receiveMessage( connectionID, channel, buffer ) );
        SW_EXPECT_EQUAL( 200 + round, test::NetTestUtil::readMessageValue( buffer ) );
        if ( round == 1 )
            break;
        // 서버가 끊는다 — 봉인한 끊기 패킷을 클라이언트가 잠금 밖에서 열어 Remote 로 끊는다. 서버가 끊김 사건을 꺼내야 슬롯 0 을 다시 준다.
        cluster.getServer().disconnect( 0, NetLinger::none() );
        cluster.run( 0.2 );
        SW_REQUIRE_TRUE( cluster.getClient( 0 ).getConnectionState( 0 ) == NetConnectionState::Disconnected );
        vector<NetEndpointEvent> listEvent;
        cluster.getServer().pollEvents( listEvent );
        cluster.getClient( 0 ).pollEvents( listEvent );
        SW_REQUIRE_TRUE( cluster.getClient( 0 ).connect( NetAddress::makeLoopback( 4000 ) ) );
        cluster.run( 0.3 );
        SW_REQUIRE_TRUE( cluster.areClientsConnected() );
    }
    SW_EXPECT_EQUAL( static_cast<uint64>( 0 ), cluster.getServer().getAuthenticationFailureCount() );
    SW_EXPECT_EQUAL( static_cast<uint64>( 0 ), cluster.getClient( 0 ).getAuthenticationFailureCount() );
    SW_EXPECT_EQUAL( static_cast<uint64>( 0 ), cluster.getServer().getReplayRejectedCount() );
}

/** @brief [NetPacketSealerTest] 클라이언트의 주소가 바뀌면(이동망 · NAT 재매핑) 서버가 새 주소를 확인하고 연결을 이어 간다 — 주소로만 찾으면 5 초 뒤 끊긴다 */
SW_TEST_CASE( NetPacketSealerTest, EncryptedConnectionFollowsTheClientToANewAddress )
{
    MixingSecurityProvider provider;
    NetEndpointConfig      settings;
    settings._debugHold           = NetDebugHold::Off;
    settings._security._mode      = NetSecurityMode::Encrypted;
    settings._security._pProvider = &provider;
    LoopbackNetwork    network;
    LoopbackTransport* pServerTransport = network.createEndpoint( 4000 );
    LoopbackTransport* pOldTransport    = network.createEndpoint( 4001 );
    LoopbackTransport* pNewTransport    = network.createEndpoint( 4002 );
    LoopbackTransport* pOtherTransport  = network.createEndpoint( 4003 ); // 공격자
    ReboundTransport   clientTransport;
    clientTransport._pCurrent = pOldTransport;
    NetEndpoint server;
    NetEndpoint client;
    SW_REQUIRE_TRUE( server.initialize( pServerTransport, settings ) );
    SW_REQUIRE_TRUE( client.initialize( &clientTransport, settings ) );
    SW_REQUIRE_TRUE( server.listen() );
    SW_REQUIRE_TRUE( client.connect( NetAddress::makeLoopback( 4000 ) ) );
    float64    time = 0.0;
    const auto run  = [&]( float64 seconds )
    {
        for ( float64 elapsed = 0.0; elapsed < seconds; elapsed += 1.0 / 60.0 )
        {
            time += 1.0 / 60.0;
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
    SW_REQUIRE_TRUE( server.sendMessage( 0, NetChannelKind::ReliableOrdered, test::NetTestUtil::makeMessage( 77 ) ) );
    run( 0.3 );
    int32          connectionID = -1;
    NetChannelKind channel      = NetChannelKind::Unreliable;
    vector<uint8>  buffer;
    SW_REQUIRE_TRUE( client.receiveMessage( connectionID, channel, buffer ) );
    SW_EXPECT_EQUAL( 77, test::NetTestUtil::readMessageValue( buffer ) );

    // 가로챈 진짜 패킷이 남의 주소에서 온다 — 경로 확인에 답하지 못하므로 트래픽을 돌리지 못한다.
    clientTransport._pRelay = pOtherTransport;
    run( 3.0 );
    SW_EXPECT_TRUE( server.getConnectionState( 0 ) == NetConnectionState::Connected );
    SW_EXPECT_TRUE( server.getConnectionAddress( 0 ) == NetAddress::makeLoopback( 4002 ) );
    clientTransport._pRelay = nullptr;
    run( 1.0 );
    // 이미 받은 패킷을 다시 보내면 재전송 창이 거른다 — 묻지도 않는다.
    const uint64 replayedCount = server.getReplayRejectedCount();
    SW_EXPECT_TRUE( pOtherTransport->send( NetAddress::makeLoopback( 4000 ), clientTransport._lastBytes.data(), static_cast<int32>( clientTransport._lastBytes.size() ) ) );
    run( 0.5 );
    SW_EXPECT_EQUAL( replayedCount + 1, server.getReplayRejectedCount() );
    SW_EXPECT_TRUE( server.getConnectionAddress( 0 ) == NetAddress::makeLoopback( 4002 ) );
    SW_EXPECT_EQUAL( static_cast<uint64>( 0 ), server.getAuthenticationFailureCount() );
}

/**
 * @brief [NetPacketSealerTest] 암호화 방식에서도 답이 부른 패킷보다 크지 않다 — 키와 태그가 붙는 수락, 자른 응답의 되풀이, 새 주소의 경로 확인, 닫힌 연결의 봉인된 끊김 알림
 */
SW_TEST_CASE( NetPacketSealerTest, EncryptedRepliesNeverExceedWhatAskedForThem )
{
    using PacketKind = NetEndpoint::PacketKind;
    using test::NetTestUtil;
    MixingSecurityProvider provider;
    NetEndpointConfig      settings;
    settings._debugHold           = NetDebugHold::Off;
    settings._security._mode      = NetSecurityMode::Encrypted;
    settings._security._pProvider = &provider;
    LoopbackNetwork          network;
    test::RecordingTransport serverTransport( network.createEndpoint( 4000 ) );
    LoopbackTransport*       pClient = network.createEndpoint( 5000 );
    LoopbackTransport*       pOther  = network.createEndpoint( 6000 );
    test::RecordingTransport clientTransport( pClient );
    NetEndpoint              server;
    NetEndpoint              client;
    SW_REQUIRE_TRUE( server.initialize( &serverTransport, settings ) );
    SW_REQUIRE_TRUE( client.initialize( &clientTransport, settings ) );
    SW_REQUIRE_TRUE( server.listen() );
    SW_REQUIRE_TRUE( client.connect( NetAddress::makeLoopback( 4000 ) ) );
    float64    time = 0.0;
    const auto run  = [&]( int32 frameCount )
    {
        for ( int32 frame = 0; frame < frameCount; ++frame )
        {
            time += 1.0 / 60.0;
            client.update( time );
            server.update( time );
        }
    };
    run( 30 );
    SW_REQUIRE_TRUE( client.getConnectionState( 0 ) == NetConnectionState::Connected );
    const vector<uint8> request  = clientTransport.findLastSent( PacketKind::ConnectRequest );
    const vector<uint8> response = clientTransport.findLastSent( PacketKind::ChallengeResponse );
    SW_EXPECT_TRUE( serverTransport.findLastSent( PacketKind::Challenge ).size() <= request.size() );
    SW_EXPECT_TRUE( serverTransport.findLastSent( PacketKind::Accepted ).size() <= response.size() );

    // 요청과, 솔트까지만 남긴 응답에는 그보다 큰 수락을 보내지 않는다. 온전한 응답에는 하나씩 보낸다.
    serverTransport.clear();
    NetTestUtil::sendRaw( *pClient, request, 10 );
    NetTestUtil::sendRaw( *pClient, NetTestUtil::resizePacket( response, static_cast<int32>( request.size() ) ), 10 );
    run( 2 );
    SW_EXPECT_EQUAL( 0, serverTransport.sumSent( PacketKind::Accepted )._sentCount );
    NetTestUtil::sendRaw( *pClient, response, 3 );
    run( 2 );
    SW_EXPECT_EQUAL( 3, serverTransport.sumSent( PacketKind::Accepted )._sentCount );
    SW_EXPECT_TRUE( serverTransport.sumSent( PacketKind::Accepted )._sentBytes <= 3 * static_cast<int32>( response.size() ) );

    // 진짜 패킷이 남의 주소에서 온다 — 경로 확인은 재요청 간격마다 하나이고 그 주소에서 온 것보다 많지 않다.
    serverTransport.clear();
    clientTransport._pRelay = pOther;
    run( 60 );
    clientTransport._pRelay                        = nullptr;
    const test::RecordingTransport::Traffic probed = serverTransport.getTraffic( pOther->getLocalAddress() );
    SW_EXPECT_TRUE( probed._sentCount > 0 );
    SW_EXPECT_TRUE( probed._sentCount <= static_cast<int32>( 1.0 / settings._connectRetryInterval ) + 1 );
    SW_EXPECT_TRUE( probed._sentBytes <= probed._receivedBytes );

    // 닫힌 연결에 쏟는 봉인된 패킷 — 봉인된 끊김 알림도 재요청 간격마다 하나다.
    const vector<uint8> payload = clientTransport.findLastSent( PacketKind::Payload );
    SW_REQUIRE_TRUE( payload.empty() == false );
    server.disconnect( 0, NetLinger::none() );
    serverTransport.clear();
    for ( int32 frame = 0; frame < 60; ++frame )
    {
        time += 1.0 / 60.0;
        NetTestUtil::sendRaw( *pClient, payload, 5 );
        server.update( time );
    }
    const test::RecordingTransport::Traffic closed = serverTransport.getTraffic( pClient->getLocalAddress() );
    SW_EXPECT_TRUE( closed._sentCount > 0 );
    SW_EXPECT_TRUE( closed._sentCount <= static_cast<int32>( 1.0 / settings._connectRetryInterval ) + 1 );
    SW_EXPECT_TRUE( closed._sentBytes <= closed._receivedBytes );
    SW_EXPECT_TRUE( serverTransport.findLastSent( PacketKind::Disconnect ).size() <= payload.size() );
}

/** @brief [NetPacketSealerTest] 세션 비밀은 사라질 때 바이트를 지운다 — 핸드셰이크가 스택에 둔 사본이 남지 않는다 */
SW_TEST_CASE( NetPacketSealerTest, SessionSecretIsWipedOnDestruction )
{
    alignas( NetSessionSecret ) uint8 arrStorage[sizeof( NetSessionSecret )]{};
    NetSessionSecret* const           pSecret = new ( arrStorage ) NetSessionSecret{};
    std::memset( pSecret->_arrByte, 0xAB, sizeof( pSecret->_arrByte ) );
    pSecret->~NetSessionSecret();
    for ( const uint8 value : arrStorage )
    {
        SW_EXPECT_EQUAL( uint8( 0 ), value );
    }
}
