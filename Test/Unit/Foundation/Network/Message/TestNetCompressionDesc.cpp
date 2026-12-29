#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Math/MathUtil.h"

#include "Foundation/Compression/CompressionCodecRegistrySubsystem.h"
#include "Foundation/Compression/ICompressionCodec.h"
#include "Foundation/Network/Message/StreamMessageEndpoint.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Compression/ScopedActiveCodecRegistry.h"
#include "Unit/Foundation/Network/LoopbackStreamNetwork.h"
#include "Unit/Foundation/Network/Message/StreamEndpointPair.h"

SW_TEST_FILE_BEGIN( TestNetCompressionDesc )

// 압축 봉투 — 왕복 · 줄지 않으면 원문, 폭탄(원래 크기가 상한 초과) · 모르는 코덱 · 깨진 크기 칸은 코덱을 부르기 전에 거절, 스트림 엔드포인트는 압축 프레임을 풀어 넘기고
// 푼 크기가 몸 상한을 넘으면 ProtocolError 로 끊는다. 내장 RLE 와 테스트용 코덱(Custom)을 쓴다.

using namespace sw;

namespace
{
    /** @brief 부른 수를 세는 테스트용 코덱(id Custom) — 압축은 그대로 복사, 해제도 복사. */
    class CountingCodec final : public ICompressionCodec
    {
    public:
        int32*               _pDecompressCount{ nullptr };
        CompressionCodecType getCodecType() const override { return CompressionCodecType::Custom; }
        const utf8*          getCodecName() const override { return "Counting"; }
        size_t               compressBound( size_t uncompressedSize ) const override { return uncompressedSize; }
        size_t               decompressBound( size_t compressedSize ) const override { return compressedSize; }
        bool                 compress( const void* pSource, size_t sourceSize, void* pDestination, size_t destinationCapacity, size_t& outCompressedSize, int32 compressionLevel ) override
        {
            (void)compressionLevel;
            outCompressedSize = MathUtil::min( sourceSize, destinationCapacity );
            Memory::copy( pDestination, pSource, outCompressedSize );
            return true;
        }
        bool decompress( const void* pSource, size_t sourceSize, void* pDestination, size_t destinationCapacity, size_t& outUncompressedSize ) override
        {
            ++( *_pDecompressCount );
            outUncompressedSize = MathUtil::min( sourceSize, destinationCapacity );
            Memory::copy( pDestination, pSource, outUncompressedSize );
            return true;
        }
    };

    struct EndpointRecord final : public IStreamEndpointListener
    {
        vector<vector<uint8>>     _listMessage{};
        vector<StreamCloseReason> _listClosedReason{};
        int32                     _openedCount{ 0 };

        void onEndpointOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin ) override
        {
            (void)handle;
            (void)remote;
            (void)origin;
            ++_openedCount;
        }
        void onEndpointFrame( StreamConnectionHandle handle, StreamFrameType type, const uint8* pBody, int32 bodySize ) override
        {
            (void)handle;
            (void)type;
            _listMessage.emplace_back( pBody, pBody + bodySize );
        }
        void onEndpointClosed( StreamConnectionHandle handle, StreamCloseReason reason ) override
        {
            (void)handle;
            _listClosedReason.push_back( reason );
        }
    };

    StreamEndpointDesc::CompressionDesc makeRLESettings()
    {
        StreamEndpointDesc::CompressionDesc settings;
        settings._codec = CompressionCodecType::RLE;
        return settings;
    }
} // namespace

SW_TEST_CASE( NetCompressionTest, EnvelopeRoundTripsAndKeepsRawWhenNotSmaller )
{
    CompressionCodecRegistrySubsystem registry;
    const vector<uint8>               repeatedBytes( 4000, 0x41 );
    SecretBuffer                      envelopeBytes;
    SW_REQUIRE_TRUE( StreamEndpointDesc::CompressionDesc::compressEnvelope( makeRLESettings(), repeatedBytes.data(), 4000, envelopeBytes, &registry ) );
    SW_EXPECT_TRUE( envelopeBytes.size() < 200 );
    SW_EXPECT_EQUAL( static_cast<int32>( CompressionCodecType::RLE ), static_cast<int32>( envelopeBytes.data()[0] ) );
    SecretBuffer restoredBytes;
    SW_REQUIRE_TRUE( StreamEndpointDesc::CompressionDesc::decompressEnvelope( envelopeBytes.data(), static_cast<int32>( envelopeBytes.size() ), 4000, 1024, restoredBytes, &registry ) );
    SW_EXPECT_TRUE( vector<uint8>( restoredBytes.data(), restoredBytes.data() + restoredBytes.size() ) == repeatedBytes );

    // 줄지 않는 바이트 — 봉투를 쓰지 않는다(부르는 쪽이 원문을 보낸다).
    vector<uint8> noiseBytes( 200 );
    uint32        seed = sw::RandomMix::kGoldenRatio32;
    for ( uint8& value : noiseBytes )
    {
        seed  = seed * 1664525u + 1013904223u;
        value = static_cast<uint8>( seed >> 24 );
    }
    SW_EXPECT_FALSE( StreamEndpointDesc::CompressionDesc::compressEnvelope( makeRLESettings(), noiseBytes.data(), 200, envelopeBytes, &registry ) );
    SW_EXPECT_TRUE( envelopeBytes.empty() );
    // 상한보다 작은 몸 · 꺼진 설정도 봉투를 쓰지 않는다.
    SW_EXPECT_FALSE( StreamEndpointDesc::CompressionDesc::compressEnvelope( makeRLESettings(), repeatedBytes.data(), 64, envelopeBytes, &registry ) );
    SW_EXPECT_FALSE( StreamEndpointDesc::CompressionDesc::compressEnvelope( StreamEndpointDesc::CompressionDesc{}, repeatedBytes.data(), 4000, envelopeBytes, &registry ) );
}

SW_TEST_CASE( NetCompressionTest, BombAndUnknownCodecAreRejectedBeforeInflating )
{
    CompressionCodecRegistrySubsystem registry;
    int32                             decompressCount = 0;
    unique_ptr<CountingCodec>         codec           = make_unique<CountingCodec>();
    codec->_pDecompressCount                          = &decompressCount;
    const Subscription codecSubscription              = registry.registerCodec( std::move( codec ) );
    SecretBuffer       restoredBytes;

    // 바르면 푼다 — 코덱이 한 번 불린다. [Custom][varuint 4][4 바이트]
    const uint8 arrValid[6] = { 255, 4, 1, 2, 3, 4 };
    SW_EXPECT_TRUE( StreamEndpointDesc::CompressionDesc::decompressEnvelope( arrValid, 6, 1024, 1024, restoredBytes, &registry ) );
    SW_EXPECT_EQUAL( 1, decompressCount );

    // 폭탄 — 원래 크기 칸(1025)이 상한(1024)을 넘는다: 크기가 거짓이어도 코덱을 부르지 않는다.
    const uint8 arrBomb[7] = { 255, 0x81, 0x08, 1, 2, 3, 4 };
    SW_EXPECT_FALSE( StreamEndpointDesc::CompressionDesc::decompressEnvelope( arrBomb, 7, 1024, 1024, restoredBytes, &registry ) );
    SW_EXPECT_EQUAL( 1, decompressCount );
    SW_EXPECT_TRUE( restoredBytes.empty() );

    // 모르는 코덱 · None 표식 · 5 바이트를 넘는 varuint · 원래 크기 0.
    const uint8 arrUnknown[6]  = { 200, 4, 1, 2, 3, 4 };
    const uint8 arrNone[6]     = { 0, 4, 1, 2, 3, 4 };
    const uint8 arrLongSize[8] = { 255, 0x80, 0x80, 0x80, 0x80, 0x80, 0x01, 1 };
    const uint8 arrZero[3]     = { 255, 0, 1 };
    SW_EXPECT_FALSE( StreamEndpointDesc::CompressionDesc::decompressEnvelope( arrUnknown, 6, 1024, 1024, restoredBytes, &registry ) );
    SW_EXPECT_FALSE( StreamEndpointDesc::CompressionDesc::decompressEnvelope( arrNone, 6, 1024, 1024, restoredBytes, &registry ) );
    SW_EXPECT_FALSE( StreamEndpointDesc::CompressionDesc::decompressEnvelope( arrLongSize, 8, 1 << 30, 1024, restoredBytes, &registry ) );
    SW_EXPECT_FALSE( StreamEndpointDesc::CompressionDesc::decompressEnvelope( arrZero, 3, 1024, 1024, restoredBytes, &registry ) );
    SW_EXPECT_EQUAL( 1, decompressCount );

    // 압축 3 바이트로는 나올 수 없는 원래 크기(8, 이 코덱의 상한은 1 배) — 상한 안이어도 할당 · 코덱 호출 전에 끊는다(B-5).
    const uint8 arrShort[5] = { 255, 8, 1, 2, 3 };
    SW_EXPECT_FALSE( StreamEndpointDesc::CompressionDesc::decompressEnvelope( arrShort, 5, 1024, 1024, restoredBytes, &registry ) );
    SW_EXPECT_TRUE( restoredBytes.empty() );
    SW_EXPECT_EQUAL( 1, decompressCount );
}

/**
 * @brief [NetCompressionTest] 원래 크기가 봉투 크기의 비율 상한을 넘으면 몸 상한 안이어도 풀기 전에 거절한다. 비율에 꼭 맞는 봉투는 푼다
 */
SW_TEST_CASE( NetCompressionTest, EnvelopeOverRatioIsRejectedBeforeInflating )
{
    CompressionCodecRegistrySubsystem registry;
    const vector<uint8>               repeatedBytes( 4000, 0x41 );
    SecretBuffer                      envelopeBytes;
    SW_REQUIRE_TRUE( StreamEndpointDesc::CompressionDesc::compressEnvelope( makeRLESettings(), repeatedBytes.data(), 4000, envelopeBytes, &registry ) );
    const int32 envelopeSize = static_cast<int32>( envelopeBytes.size() );
    const int32 fitRatio     = ( 4000 + envelopeSize - 1 ) / envelopeSize; // 4000 <= 봉투 크기 x 비율 인 가장 작은 비율
    SW_REQUIRE_TRUE( fitRatio > 1 );
    SecretBuffer restoredBytes;
    SW_EXPECT_TRUE( StreamEndpointDesc::CompressionDesc::decompressEnvelope( envelopeBytes.data(), envelopeSize, 4000, fitRatio, restoredBytes, &registry ) );
    SW_EXPECT_EQUAL( size_t( 4000 ), restoredBytes.size() );
    SW_EXPECT_FALSE( StreamEndpointDesc::CompressionDesc::decompressEnvelope( envelopeBytes.data(), envelopeSize, 4000, fitRatio - 1, restoredBytes, &registry ) );
    SW_EXPECT_TRUE( restoredBytes.empty() );
}

SW_TEST_CASE( NetCompressionTest, StreamEndpointInflatesCompressedFrames )
{
    CompressionCodecRegistrySubsystem registry;
    const test::ScopedActiveCodecRegistry scopedRegistry( &registry );
    const vector<uint8>               messageBytes( 4000, 0x5A );

    StreamEndpointDesc clientSettings;
    clientSettings._compression = makeRLESettings();
    {
        EndpointRecord           serverRecord;
        EndpointRecord           clientRecord;
        test::StreamEndpointPair pair( serverRecord, clientRecord, StreamEndpointDesc{}, clientSettings, LoopbackStreamConditions{} );
        SW_REQUIRE_TRUE( pair._bReady );
        pair.step( 2 );
        SW_REQUIRE_EQUAL( 1, serverRecord._openedCount );
        SW_EXPECT_TRUE( pair._client.sendMessage( pair._clientHandle, messageBytes.data(), 4000 ) != StreamSendResult::Closed );
        pair.step( 20 );
        SW_REQUIRE_EQUAL( 1, static_cast<int32>( serverRecord._listMessage.size() ) );
        SW_EXPECT_TRUE( serverRecord._listMessage[0] == messageBytes );
        SW_EXPECT_TRUE( pair._clientTransport->getStats()._arrTotal[StreamTransportStat::SentBytes] < 4000u ); // 선 위에는 봉투
    }
    {
        // 받는 쪽 몸 상한 1024 — 압축된 몸은 작아도 푼 크기가 넘으면 풀기 전에 끊는다.
        StreamEndpointDesc serverSettings;
        serverSettings._maxFrameBodySize = 1024;
        clientSettings._maxFrameBodySize = 8000;
        EndpointRecord           serverRecord;
        EndpointRecord           clientRecord;
        test::StreamEndpointPair pair( serverRecord, clientRecord, serverSettings, clientSettings, LoopbackStreamConditions{} );
        SW_REQUIRE_TRUE( pair._bReady );
        pair.step( 2 );
        SW_EXPECT_TRUE( pair._client.sendMessage( pair._clientHandle, messageBytes.data(), 4000 ) != StreamSendResult::Closed );
        SW_EXPECT_LOG( "Stream.ClosedForError" ); // 서버가 폭탄을 보낸 스트림을 끊으며 남긴다
        pair.step( 20 );
        SW_EXPECT_TRUE( serverRecord._listMessage.empty() );
        SW_REQUIRE_EQUAL( 1, static_cast<int32>( serverRecord._listClosedReason.size() ) );
        SW_EXPECT_TRUE( serverRecord._listClosedReason[0] == StreamCloseReason::ProtocolError );
    }
}

/**
 * @brief [NetCompressionTest] 압축 프레임도 푼 크기로 받은 줄 예산에 든다 — 작은 봉투 여럿이 한 번에 와도 예산을 넘긴 프레임에서 멈추고, 단단한 상한에 닿은 연결은 ReceiveOverflow 로 끊는다
 * @details 선 위의 봉투는 푼 크기의 수십 분의 일이라 받은 바이트로 세면 예산이 걸리지 않는다. 고치기 전에는 첫 poll 에 16 개가 모두 나왔다.
 */
SW_TEST_CASE( NetCompressionTest, InflatedFramesCountTowardTheTotalPendingBudget )
{
    CompressionCodecRegistrySubsystem     registry;
    const test::ScopedActiveCodecRegistry scopedRegistry( &registry );
    StreamEndpointDesc                    clientSettings;
    clientSettings._compression = makeRLESettings();
    {
        const vector<uint8> messageBytes( 2000, 0x5A );
        StreamEndpointDesc  serverSettings;
        serverSettings._maxTotalPendingReceiveBytes = 4096; // 푼 프레임 둘(2 x 2064)이면 넘친다
        EndpointRecord           serverRecord;
        EndpointRecord           clientRecord;
        test::StreamEndpointPair pair( serverRecord, clientRecord, serverSettings, clientSettings, LoopbackStreamConditions{} ); // 쌓인 것을 한 덩어리로 넘긴다
        SW_REQUIRE_TRUE( pair._bReady );
        pair.step( 2 );
        for ( int32 index = 0; index < 16; ++index )
        {
            SW_EXPECT_TRUE( IStreamTransport::isQueued( pair._client.sendMessage( pair._clientHandle, messageBytes.data(), 2000 ) ) );
        }
        (void)pair._serverTransport->pollIO( 0 );
        SW_EXPECT_EQUAL( 2, pair._server.poll( serverRecord ) );
        pair.step( 40 );
        SW_REQUIRE_EQUAL( 16, static_cast<int32>( serverRecord._listMessage.size() ) );
        for ( const vector<uint8>& message : serverRecord._listMessage )
        {
            SW_EXPECT_TRUE( message == messageBytes );
        }
        SW_EXPECT_TRUE( serverRecord._listClosedReason.empty() );
    }
    {
        // 상한 4 x ( 4000 + 64 ) — 푼 프레임 넷까지 든다. 다섯째 · 여섯째 연결은 풀기 전에 끊긴다.
        const vector<uint8> messageBytes( 4000, 0x5A );
        StreamEndpointDesc  serverSettings;
        serverSettings._maxFrameBodySize            = 4000;
        serverSettings._maxTotalPendingReceiveBytes = 1024;
        EndpointRecord           serverRecord;
        EndpointRecord           clientRecord;
        test::StreamEndpointPair pair( serverRecord, clientRecord, serverSettings, clientSettings, LoopbackStreamConditions{} );
        SW_REQUIRE_TRUE( pair._bReady );
        vector<StreamConnectionHandle> listClient{ pair._clientHandle };
        while ( listClient.size() < 6 )
        {
            listClient.push_back( pair._client.connect( NetAddress::makeLoopback( pair._serverTransport->getListenPort() ) ) );
        }
        pair.step( 2 );
        SW_REQUIRE_EQUAL( 6, serverRecord._openedCount );
        SW_EXPECT_LOG( "Stream.ClosedForError" );
        for ( const StreamConnectionHandle client : listClient )
        {
            SW_EXPECT_TRUE( IStreamTransport::isQueued( pair._client.sendMessage( client, messageBytes.data(), 4000 ) ) );
        }
        for ( int32 round = 0; round < 3; ++round ) // 서버는 poll 하지 않고 전송만 돈다
        {
            (void)pair._serverTransport->pollIO( 0 );
            (void)pair._clientTransport->pollIO( 0 );
        }
        SW_EXPECT_EQUAL( 4, pair._server.poll( serverRecord ) );
        SW_REQUIRE_EQUAL( 2, static_cast<int32>( serverRecord._listClosedReason.size() ) );
        SW_EXPECT_TRUE( serverRecord._listClosedReason[0] == StreamCloseReason::ReceiveOverflow );
        SW_EXPECT_TRUE( serverRecord._listClosedReason[1] == StreamCloseReason::ReceiveOverflow );
    }
}

SW_TEST_FILE_END()
