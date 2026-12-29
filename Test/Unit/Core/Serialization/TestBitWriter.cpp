#include "pch.h"

#include "Core/Math/BitUtil.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/BitWriter.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Serialization/BitReaderTestAccess.h"

#include <limits>

namespace sw
{
    /** @struct BitWriterTestAccess @brief `BitWriter` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct BitWriterTestAccess
    {
        static void writeFloat4( BitWriter& self, const float4& value )
        {
            self.writeFloat( value._x );
            self.writeFloat( value._y );
            self.writeFloat( value._z );
            self.writeFloat( value._w );
        }
        static bool isSecret( const BitWriter& self ) { return self._bSecret != 0; }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestBitWriter )

// 비트 스트림 — 범위 · 실수 · 가변 정수 · 덩어리 쓰기와 읽기, 넘침 검출, 잘라 쓰지 않는 실패, 버퍼 다시 쓰기, 와이어 배치 고정.

using namespace sw;

namespace
{
    /** @brief 테스트용 의사 난수(xorshift) — 시드가 같으면 같은 수열입니다. */
    uint32 nextBitStreamTestRandom( uint32& inoutState )
    {
        inoutState ^= inoutState << 13;
        inoutState ^= inoutState >> 17;
        inoutState ^= inoutState << 5;
        return inoutState;
    }

    /** @brief `readEnum` 테스트용 열거형 — 등록 열거자는 셋이다. */
    enum class BitStreamTestType : uint8
    {
        First = 0,
        Second,
        Third,
        Count
    };
} // namespace

SW_TEST_CASE( BitStreamTest, BitStreamPacksRangesFloatsVarIntsAndDetectsOverflow )
{
    BitWriter writer;
    writer.writeBool( true );
    SW_REQUIRE_TRUE( writer.writeInt( 73, 0, 100 ) );  // 7 비트
    SW_REQUIRE_TRUE( writer.writeInt( -5, -10, 10 ) ); // 5 비트
    writer.writeFloat( 3.25f );
    writer.writeVarUint( 300u );
    writer.writeVarInt( -70000 );
    writer.alignToByte();
    const uint8 arrRaw[3] = { 1, 2, 250 };
    writer.writeBytes( arrRaw, 3 );
    SW_EXPECT_EQUAL( 7, BitMath::computeBitsRequired( 0, 100 ) );
    SW_EXPECT_EQUAL( 5, BitMath::computeBitsRequired( -10, 10 ) );

    BitReader reader( writer.getBytes().data(), writer.getByteCount() );
    SW_EXPECT_TRUE( reader.readBool() );
    SW_EXPECT_EQUAL( 73, reader.readInt( 0, 100 ) );
    SW_EXPECT_EQUAL( -5, reader.readInt( -10, 10 ) );
    SW_EXPECT_FALSE( reader.hasFailed() );
    float32 readFloatValue{ 0.0f };
    readFloatValue = reader.readFiniteFloat();
    SW_EXPECT_FALSE( reader.hasFailed() );
    SW_EXPECT_NEAR( 3.25f, readFloatValue, 1.0e-6f );
    SW_EXPECT_EQUAL( 300, static_cast<int32>( reader.readVarUint() ) );
    SW_EXPECT_EQUAL( -70000, static_cast<int32>( reader.readVarInt() ) );
    BitReaderTestAccess::alignToByte( reader );
    uint8 arrRead[3] = {};
    SW_EXPECT_TRUE( reader.readBytes( arrRead, 3 ) );
    SW_EXPECT_EQUAL( 250, arrRead[2] );
    SW_EXPECT_FALSE( reader.hasFailed() );
    SW_EXPECT_EQUAL( 0, static_cast<int32>( reader.readBits( 32 ) ) );
    SW_EXPECT_TRUE( reader.hasFailed() );

    // 끝나지 않는 가변 정수.
    const uint8 arrBroken[2] = { 0xFF, 0xFF };
    BitReader   broken( arrBroken, 2 );
    (void)broken.readVarUint(); // 넘침을 일으키는 것이 목적이다 — 아래 단언이 본다
    SW_EXPECT_TRUE( broken.hasFailed() );
}

/**
 * @brief [BitStreamTest] 받은 실수는 유한한 값만 읽히고, uint32 가변 정수는 넘치면 잘리지 않고 깨진 읽기가 된다
 * @details NaN 은 비교가 모두 거짓이라 뒤의 범위 검사(`x > 1`)를 빠져나간다. 비트 그대로가 필요한 곳만 `readFloatBits` 를 쓴다.
 */
SW_TEST_CASE( BitStreamTest, BitReaderRejectsNonFiniteFloatsAndTruncatedVarUint32 )
{
    const float32 arrNonFinite[3] = { std::numeric_limits<float32>::quiet_NaN(), std::numeric_limits<float32>::infinity(), -std::numeric_limits<float32>::infinity() };
    for ( const float32 nonFinite : arrNonFinite )
    {
        BitWriter writer;
        writer.writeFloat( nonFinite );
        BitReader finite( writer.getBytes().data(), writer.getByteCount() );
        float32   value{ 7.0f };
        value = finite.readFiniteFloat();
        SW_EXPECT_EQUAL( 0.0f, value ); // 실패하면 0 이다 — 유한하지 않은 값이 새지 않는다
        SW_EXPECT_TRUE( finite.hasFailed() );

        BitReader bits( writer.getBytes().data(), writer.getByteCount() );
        SW_EXPECT_EQUAL( BitUtil::floatToBits( nonFinite ), BitUtil::floatToBits( bits.readFloatBits() ) ); // 비트 그대로
        SW_EXPECT_FALSE( bits.hasFailed() );
    }

    // 모자란 비트도 실패다.
    const uint8 arrShort[2] = { 0, 0 };
    BitReader   shortReader( arrShort, 2 );
    SW_EXPECT_EQUAL( 0.0f, shortReader.readFiniteFloat() );
    SW_EXPECT_TRUE( shortReader.hasFailed() );

    // 10번째 묶음에 64 비트를 넘는 비트가 켜진 가변 정수 — 예전에는 시프트로 버려 UINT64_MAX 로 받았다.
    BitWriter tooWideWriter;
    BitWriter maxValueWriter;
    for ( int32 chunkIndex = 0; chunkIndex < 9; ++chunkIndex )
    {
        tooWideWriter.writeBits( 0xFFu, 8 );
        maxValueWriter.writeBits( 0xFFu, 8 );
    }
    tooWideWriter.writeBits( 0x7Fu, 8 );
    maxValueWriter.writeBits( 0x01u, 8 );
    BitReader tooWide( tooWideWriter.getBytes().data(), tooWideWriter.getByteCount() );
    SW_EXPECT_EQUAL( uint64( 0 ), tooWide.readVarUint() );
    SW_EXPECT_TRUE( tooWide.hasFailed() );
    BitReader maxValue( maxValueWriter.getBytes().data(), maxValueWriter.getByteCount() );
    SW_EXPECT_EQUAL( std::numeric_limits<uint64>::max(), maxValue.readVarUint() );
    SW_EXPECT_FALSE( maxValue.hasFailed() );

    BitWriter varWriter;
    varWriter.writeVarUint( 0xFFFFFFFFull );
    varWriter.writeVarUint( 0x100000005ull ); // 잘라 읽으면 5 가 된다
    BitReader varReader( varWriter.getBytes().data(), varWriter.getByteCount() );
    SW_EXPECT_EQUAL( 0xFFFFFFFFu, varReader.readVarUint<uint32>() );
    SW_EXPECT_FALSE( varReader.hasFailed() );
    SW_EXPECT_EQUAL( 0u, varReader.readVarUint<uint32>() );
    SW_EXPECT_TRUE( varReader.hasFailed() );
}

/**
 * @brief [BitStreamTest] 벡터 쓰기 · 읽기는 성분마다 `writeFloat` · `readFiniteFloat` 와 같은 비트이고, 성분 하나라도 유한하지 않으면 실패다
 */
SW_TEST_CASE( BitStreamTest, VectorFloatsMatchComponentFloatsAndRejectNonFinite )
{
    BitWriter writer;
    writer.writeFloat3( float3( 1.0f, -2.5f, 3.0f ) );
    BitWriterTestAccess::writeFloat4( writer, float4( 0.5f, 0.25f, -1.0f, 8.0f ) );
    BitWriter components;
    for ( const float32 value : { 1.0f, -2.5f, 3.0f, 0.5f, 0.25f, -1.0f, 8.0f } )
    {
        components.writeFloat( value );
    }
    SW_EXPECT_TRUE( writer.getBytes() == components.getBytes() );

    BitReader    reader( writer.getBytes().data(), writer.getByteCount() );
    const float3 vector3 = reader.readFiniteFloat3();
    const float4 vector4 = BitReaderTestAccess::readFiniteFloat4( reader );
    SW_EXPECT_FALSE( reader.hasFailed() );
    SW_EXPECT_TRUE( vector3 == float3( 1.0f, -2.5f, 3.0f ) ); // 성분 차례가 바뀌면 진다
    SW_EXPECT_TRUE( vector4 == float4( 0.5f, 0.25f, -1.0f, 8.0f ) );

    BitWriter nanWriter;
    nanWriter.writeFloat3( float3( 1.0f, std::numeric_limits<float32>::quiet_NaN(), 3.0f ) );
    BitReader nanReader( nanWriter.getBytes().data(), nanWriter.getByteCount() );
    (void)nanReader.readFiniteFloat3(); // 실패 깃발을 보는 것이 목적이다 — 아래 단언이 본다
    SW_EXPECT_TRUE( nanReader.hasFailed() );
}

/**
 * @brief [BitStreamTest] 한 번에 32 비트를 넘는 비트 수는 32 로 잘라 쓰거나 읽지 않고 실패로 남는다
 * @details 예전에는 `writeBits( value, 40 )` 이 32 비트를 쓰고 조용히 넘어갔다. 쓰는 쪽이 센 비트 수와 스트림이 어긋나 뒤의 모든 필드가 밀린다.
 */
SW_TEST_CASE( BitStreamTest, BitStreamRejectsBitCountsAboveOneCall )
{
    test::ScopedAssertCapture assertCapture;

    BitWriter writer;
    writer.writeBits( 0xFFu, BitMath::kMaxBitsPerCall + 8 );
    SW_EXPECT_TRUE( writer.hasFailed() );
    SW_EXPECT_EQUAL( 0, writer.getBitCount() ); // 아무 비트도 쓰지 않았다
    writer.writeBits( 0xFFu, -1 );
    SW_EXPECT_TRUE( writer.hasFailed() );
    writer.clear();
    SW_EXPECT_FALSE( writer.hasFailed() );
    writer.writeBits( 0xFFFFFFFFu, BitMath::kMaxBitsPerCall ); // 상한은 받는다
    SW_EXPECT_FALSE( writer.hasFailed() );
    SW_EXPECT_EQUAL( BitMath::kMaxBitsPerCall, writer.getBitCount() );

    BitReader reader( writer.getBytes().data(), writer.getByteCount() );
    SW_EXPECT_EQUAL( 0u, reader.readBits( BitMath::kMaxBitsPerCall + 1 ) );
    SW_EXPECT_TRUE( reader.hasFailed() );
    if ( test::ScopedAssertCapture::kAssertsAreActive )
        SW_EXPECT_EQUAL( 3u, assertCapture.getCount() );
}

/**
 * @brief [BitStreamTest] 범위가 있는 값은 범위 밖을 잘라 쓰거나 잘라 읽지 않고 실패를 돌려준다
 * @details 예전에는 `writeInt( 500, 0, 100 )` 이 100 을 쓰고, 범위 비트로 읽은 칸이 범위를 넘으면 최댓값으로 잘라 읽었다. 깨진 패킷이나 잘못 정한 범위가
 *          경고 없이 다른 값이 된다. 실패한 쓰기는 아무 비트도 쓰지 않는다.
 */
SW_TEST_CASE( BitStreamTest, BitStreamRangedValuesFailInsteadOfClamping )
{
    BitWriter writer;
    SW_EXPECT_FALSE( writer.writeInt( 500, 0, 100 ) );
    SW_EXPECT_FALSE( writer.writeInt( -1, 0, 100 ) );
    SW_EXPECT_EQUAL( 0, writer.getBitCount() );

    // 0..100 은 7 비트라 101..127 칸을 담을 수 있다. 그 칸은 깨진 데이터다.
    BitWriter rawWriter;
    rawWriter.writeBits( 127, 7 );
    BitReader reader( rawWriter.getBytes().data(), rawWriter.getByteCount() );
    int32     readValue{ 42 };
    readValue = reader.readInt( 0, 100 );
    SW_EXPECT_EQUAL( 0, readValue ); // 실패하면 범위의 최솟값이다
    SW_EXPECT_TRUE( reader.hasFailed() );
}

/**
 * @brief [BitStreamTest] 범위 정수는 64 비트 폭까지 잘리지 않고 왕복하고, 32 비트 이하 범위는 `writeBits` 한 번과 바이트가 같다
 * @details int64 나노초 시간 길이는 몇 초 범위만 돼도 32 비트를 넘는다. 32 비트 안의 범위는 기존 와이어 · 저장 데이터와 같은 바이트여야 한다.
 */
SW_TEST_CASE( BitStreamTest, BitStreamRangedIntRoundTripsInt64Width )
{
    constexpr int64 kMin      = std::numeric_limits<int64>::min();
    constexpr int64 kMax      = std::numeric_limits<int64>::max();
    constexpr int64 kAbove32  = int64{ 1 } << 32; // 33 비트 범위의 맨 위
    constexpr int64 kBelowNeg = -kAbove32 - 1;
    BitWriter       writer;
    SW_REQUIRE_TRUE( writer.writeInt( kMin, kMin, kMax ) ); // 64 비트
    SW_REQUIRE_TRUE( writer.writeInt( kMax, kMin, kMax ) );
    SW_REQUIRE_TRUE( writer.writeInt( int64{ 0 }, kMin, kMax ) );
    SW_REQUIRE_TRUE( writer.writeInt( kAbove32, int64{ 0 }, kAbove32 ) ); // 33 비트
    SW_REQUIRE_TRUE( writer.writeInt( kAbove32 - 1, int64{ 0 }, kAbove32 ) );
    SW_REQUIRE_TRUE( writer.writeInt( kBelowNeg, kBelowNeg, int64{ 0 } ) );
    SW_EXPECT_FALSE( writer.writeInt( kAbove32 + 1, int64{ 0 }, kAbove32 ) );
    SW_EXPECT_FALSE( writer.writeInt( int64{ 0 }, int64{ 1 }, int64{ 0 } ) ); // 뒤집힌 범위
    SW_EXPECT_EQUAL( 64 * 3 + 33 * 3, writer.getBitCount() );
    SW_EXPECT_FALSE( writer.hasFailed() );

    BitReader reader( writer.getBytes().data(), writer.getByteCount() );
    SW_EXPECT_EQUAL( kMin, reader.readInt( kMin, kMax ) );
    SW_EXPECT_EQUAL( kMax, reader.readInt( kMin, kMax ) );
    SW_EXPECT_EQUAL( int64{ 0 }, reader.readInt( kMin, kMax ) );
    SW_EXPECT_EQUAL( kAbove32, reader.readInt( int64{ 0 }, kAbove32 ) );
    SW_EXPECT_EQUAL( kAbove32 - 1, reader.readInt( int64{ 0 }, kAbove32 ) );
    SW_EXPECT_EQUAL( kBelowNeg, reader.readInt( kBelowNeg, int64{ 0 } ) );
    SW_EXPECT_FALSE( reader.hasFailed() );

    // 32 비트 이하 범위는 예전 `writeBits` 한 번과 같은 바이트다.
    BitWriter widened;
    SW_REQUIRE_TRUE( widened.writeInt( -5, -10, 10 ) );
    SW_REQUIRE_TRUE( widened.writeInt( int64{ 0xFFFFFFFE }, int64{ 0 }, int64{ 0xFFFFFFFF } ) );
    BitWriter narrow;
    narrow.writeBits( 5u, 5 );
    narrow.writeBits( 0xFFFFFFFEu, 32 );
    SW_EXPECT_TRUE( widened.getBytes() == narrow.getBytes() );

    // 33 비트 범위에서 범위 밖 칸은 깨진 데이터다.
    BitWriter rawWriter;
    rawWriter.writeBits64( ( uint64{ 1 } << 33 ) - 1u, 33 );
    BitReader corruptReader( rawWriter.getBytes().data(), rawWriter.getByteCount() );
    SW_EXPECT_EQUAL( int64{ 0 }, corruptReader.readInt( int64{ 0 }, kAbove32 ) );
    SW_EXPECT_TRUE( corruptReader.hasFailed() );
}

/**
 * @brief [BitStreamTest] 필요 없는 페이로드는 읽지 않고 넘긴다 — 그 뒤 필드가 제자리에서 읽히고, 모자라면 움직이지 않는다
 * @details 버릴 페이로드까지 버퍼를 잡아 읽으면 패킷마다 할당이 는다.
 */
SW_TEST_CASE( BitStreamTest, SkippedBytesLeaveTheFollowingPropertiesInPlace )
{
    BitWriter writer;
    writer.writeVarUint( 3u );
    const uint8 arrPayload[3] = { 9, 8, 7 };
    writer.writeBytes( arrPayload, 3 );
    writer.writeVarUint( 4242u );

    BitReader   reader( writer.getBytes().data(), writer.getByteCount() );
    const int32 byteCount = static_cast<int32>( reader.readVarUint() );
    SW_REQUIRE_TRUE( reader.skipBytes( byteCount ) );
    SW_EXPECT_EQUAL( 4242, static_cast<int32>( reader.readVarUint() ) );
    SW_EXPECT_FALSE( reader.hasFailed() );

    // 남은 것보다 많이 넘기라면 거부하고 자리를 지킨다.
    BitReader   shortReader( writer.getBytes().data(), 2 );
    const int32 position = shortReader.getBitPosition();
    SW_EXPECT_FALSE( shortReader.skipBytes( 3 ) );
    SW_EXPECT_EQUAL( position, shortReader.getBitPosition() );
    SW_EXPECT_TRUE( shortReader.hasFailed() );
}

/**
 * @brief [BitStreamTest] 길이 붙인 덩어리는 상한 안에서 그대로 오가고, 상한을 넘는 길이 · 비트로 바꾸면 int32 를 넘는 길이는 읽지 않는다
 * @details 서버가 길이를 255 로 잘라 읽으면 남은 바이트가 다음 입력의 길이로 읽혀 옛 틱들에 쓰레기가 들어갔다. `byteCount * 8` 이 넘쳐 작은 수가 되면
 *          넘기기가 "성공" 하고 자리가 움직이지 않았다.
 */
SW_TEST_CASE( BitStreamTest, BlobRoundTripsAndRejectsOversize )
{
    vector<uint8> smallBlob( 5, uint8{ 0x5A } );
    vector<uint8> largeBlob( 300, uint8{ 0xC3 } );
    BitWriter     writer;
    writer.writeBool( true ); // 바이트 경계가 아닌 자리에서도
    writer.writeBlob( smallBlob.data(), static_cast<int32>( smallBlob.size() ) );
    writer.writeBlob( largeBlob.data(), static_cast<int32>( largeBlob.size() ) );
    writer.writeBlob( nullptr, 0 );
    writer.writeVarUint( 4242u );

    BitReader     reader( writer.getBytes().data(), writer.getByteCount() );
    vector<uint8> blob;
    SW_EXPECT_TRUE( reader.readBool() );
    SW_REQUIRE_TRUE( reader.readBlob( blob, 255 ) );
    SW_EXPECT_TRUE( blob == smallBlob );
    SW_REQUIRE_TRUE( reader.readBlob( blob, 512 ) );
    SW_EXPECT_TRUE( blob == largeBlob );
    SW_REQUIRE_TRUE( BitReaderTestAccess::skipBlob( reader, 0 ) );
    SW_EXPECT_EQUAL( 4242, static_cast<int32>( reader.readVarUint() ) );
    SW_EXPECT_FALSE( reader.hasFailed() );

    // 상한을 넘는 길이는 자르지 않고 거부한다 — 넘침으로 남아 뒤를 읽지 않는다.
    BitReader oversize( writer.getBytes().data(), writer.getByteCount() );
    (void)oversize.readBool(); // 앞의 bool 칸을 건너뛴다 — 뒤는 아래 단언이 본다
    SW_REQUIRE_TRUE( oversize.readBlob( blob, 255 ) );
    SW_EXPECT_FALSE( oversize.readBlob( blob, 255 ) );
    SW_EXPECT_TRUE( oversize.hasFailed() );
    SW_EXPECT_TRUE( blob.empty() );

    // 비트로 바꾸면 int32 를 넘는 길이 — 남은 바이트보다 많으니 거부하고 자리를 지킨다.
    BitReader   huge( writer.getBytes().data(), writer.getByteCount() );
    const int32 position = huge.getBitPosition();
    SW_EXPECT_FALSE( huge.skipBytes( 0x20000000 ) );
    SW_EXPECT_FALSE( huge.skipBytes( 0x10000001 ) );
    SW_EXPECT_EQUAL( position, huge.getBitPosition() );

    // 가변 정수 비트 수는 실제로 쓴 비트와 같다(경계마다).
    const uint64 arrValue[] = { 0u, 1u, 127u, 128u, 16383u, 16384u, 0x1FFFFFu, 0x200000u, 0xFFFFFFFFu, 0xFFFFFFFFFFFFFFFFull };
    for ( const uint64 value : arrValue )
    {
        BitWriter varWriter;
        varWriter.writeVarUint( value );
        SW_EXPECT_EQUAL( varWriter.getBitCount(), BitMath::computeVarUintBits( value ) );
    }
}

/**
 * @brief [BitStreamTest] 받은 버퍼를 이어받아 쓴 BitWriter 는 그 버퍼를 새로 잡지 않고 돌려준다 — 같은 자리에 매 프레임 써도 할당이 없다
 * @details 롤백 넷코드는 프레임마다 · 되감아 다시 돌 때마다 상태를 링 슬롯에 저장한다. 지역 BitWriter 로 써서 복사해 넘기면 저장마다
 *          버퍼 하나가 새로 잡히고 하나가 복사된다(`FightingMatch::saveState`).
 */
SW_TEST_CASE( BitStreamTest, WriterReusesTheGivenBufferAndReleasesItWithoutCopying )
{
    vector<uint8> slot;
    slot.reserve( 256 );
    slot.assign( 10, uint8{ 0xEE } );
    const uint8* pStorage = slot.data();

    BitWriter writer{ std::move( slot ) };
    SW_EXPECT_EQUAL( 0, writer.getByteCount() ); // 이어받은 내용은 버린다
    writer.writeVarUint( 77u );
    writer.writeUint32( 0xA5A5A5A5u );
    slot = writer.releaseBytes();
    SW_EXPECT_TRUE( slot.data() == pStorage ); // 같은 저장소 — 새로 잡지 않았다
    SW_EXPECT_EQUAL( 0, writer.getByteCount() );

    BitReader reader( slot.data(), static_cast<int32>( slot.size() ) );
    SW_EXPECT_EQUAL( 77, static_cast<int32>( reader.readVarUint() ) );
    SW_EXPECT_EQUAL( 0xA5A5A5A5u, reader.readUint32() );
    SW_EXPECT_FALSE( reader.hasFailed() );
}

/**
 * @brief [BitStreamTest] 비밀 쓰개는 여러 번 늘리고 되돌리고 비워도 보통 쓰개와 같은 바이트를 쓰고, 복사 · 대입한 쓰개도 비밀이다
 * @details 놓은 블록을 읽는 것은 정의되지 않은 동작이라 지우기 자체는 형식의 길(늘리기 · 되돌리기 · 비우기 · 사라짐이 모두 이 형식을 지난다)로 보장하고 여기서는 값을 본다.
 */
SW_TEST_CASE( BitStreamTest, SecretWriterWritesTheSameBytesAndStaysSecret )
{
    BitWriter plain;
    BitWriter secret = BitWriter::makeSecret();
    SW_EXPECT_FALSE( BitWriterTestAccess::isSecret( plain ) );
    SW_REQUIRE_TRUE( BitWriterTestAccess::isSecret( secret ) );
    uint32 state = 0x1234567u;
    for ( int32 index = 0; index < 600; ++index ) // 비트 쓰기 · 바이트 쓰기 모두 블록을 여러 번 늘린다
    {
        const uint32 value    = nextBitStreamTestRandom( state );
        const int32  bitCount = static_cast<int32>( value % 33u );
        plain.writeBits( value, bitCount );
        secret.writeBits( value, bitCount );
        const uint8 arrByte[3] = { static_cast<uint8>( value ), static_cast<uint8>( value >> 8 ), static_cast<uint8>( value >> 16 ) };
        plain.alignToByte();
        secret.alignToByte();
        plain.writeBytes( arrByte, 3 );
        secret.writeBytes( arrByte, 3 );
    }
    SW_EXPECT_TRUE( plain.getBytes() == secret.getBytes() );

    const int32 mark = secret.getBitCount() - 13;
    plain.truncate( mark );
    secret.truncate( mark );
    plain.writeVarUint( 300u );
    secret.writeVarUint( 300u );
    SW_EXPECT_TRUE( plain.getBytes() == secret.getBytes() );

    const BitWriter copied{ secret };
    SW_EXPECT_TRUE( BitWriterTestAccess::isSecret( copied ) );
    SW_EXPECT_TRUE( copied.getBytes() == secret.getBytes() );
    BitWriter assigned;
    assigned.writeUint32( 7u );
    assigned = secret; // 받는 쪽이 보통 쓰개여도 비밀 값을 받으면 비밀이다
    SW_EXPECT_TRUE( BitWriterTestAccess::isSecret( assigned ) );
    BitWriter moved = std::move( assigned );
    SW_EXPECT_TRUE( BitWriterTestAccess::isSecret( moved ) );
    SW_EXPECT_TRUE( moved.getBytes() == secret.getBytes() );

    secret.clear();
    SW_EXPECT_EQUAL( 0, secret.getByteCount() );
    SW_EXPECT_TRUE( BitWriterTestAccess::isSecret( secret ) ); // 비워도 비밀 쓰개로 남는다(다시 쓰는 본문도 비밀이다)
    secret.reserve( 4096 );
    secret.writeUint32( 0xA5A5A5A5u );
    BitReader reader( secret.getBytes().data(), secret.getByteCount() );
    SW_EXPECT_EQUAL( 0xA5A5A5A5u, reader.readUint32() );
    SW_EXPECT_FALSE( reader.hasFailed() );
}

/** @brief [BitStreamTest] 비밀 쓰개의 바이트를 지우지 않는 vector 로 넘기는 `releaseBytes` 는 단언으로 멈춘다 */
SW_TEST_CASE( BitStreamTest, SecretWriterRefusesToReleaseIntoAPlainVector )
{
    test::ScopedAssertCapture assertCapture;
    BitWriter                 secret = BitWriter::makeSecret();
    secret.writeUint32( 1u );
    vector<uint8> released = secret.releaseBytes();
    Memory::secureZero( released.data(), released.size() ); // 단언이 없는 구성에서 넘어온 바이트는 여기서 지운다
    if ( test::ScopedAssertCapture::kAssertsAreActive )
        SW_EXPECT_EQUAL( 1u, assertCapture.getCount() );
}

/** @brief [BitStreamTest] 써 본 뒤 되돌리면 그 앞까지만 남고 끝 바이트의 남은 비트가 0 이라, 이어 쓴 바이트가 처음부터 그렇게 쓴 것과 같다. */
SW_TEST_CASE( BitStreamTest, TruncateRewindsToAMeasuredBitCount )
{
    BitWriter expected;
    expected.writeBits( 0x5u, 3 );
    expected.writeVarUint( 300u );

    BitWriter writer;
    writer.writeBits( 0x5u, 3 );
    const int32 mark = writer.getBitCount();
    writer.writeUint32( 0xFFFFFFFFu ); // 예산을 넘었다고 치고 물린다
    writer.writeBits( 0x7u, 3 );
    writer.truncate( mark );
    SW_EXPECT_EQUAL( mark, writer.getBitCount() );
    SW_EXPECT_EQUAL( 1, writer.getByteCount() );
    SW_EXPECT_EQUAL( uint8{ 0x5 }, writer.getBytes()[0] );
    writer.writeVarUint( 300u );
    SW_EXPECT_TRUE( writer.getBytes() == expected.getBytes() );

    writer.truncate( 0 );
    SW_EXPECT_EQUAL( 0, writer.getByteCount() );
}

SW_TEST_CASE( BitStreamTest, BitStreamKeepsWireLayoutAndRoundTripsRandomProperties )
{
    // 선 위의 비트 배치는 바꾸지 않는다 — 바이트 단위로 빨라진 쓰기가 옛 비트 단위 쓰기와 같은 바이트를 낸다.
    BitWriter   writer;
    const uint8 arrRaw[5] = { 1, 2, 3, 0xFE, 0x80 };
    writer.writeBits( 5, 3 );
    writer.writeBool( true );
    writer.writeBits( 0xABCDE, 20 );
    SW_REQUIRE_TRUE( writer.writeInt( -7, -100, 100 ) );
    writer.writeFloat( 3.25f );
    writer.writeBits( 1150, 11 ); // 바이트 경계가 아닌 11 비트 칸(1.5 를 -10..10 에서 0.01 간격으로 양자화한 번호)
    writer.writeVarUint( 300u );
    writer.writeVarInt( -12345 );
    writer.writeBytes( arrRaw, 5 ); // 바이트 경계가 아닌 곳
    writer.writeBits( 0xFFFFFFFFu, 32 );
    writer.alignToByte();
    writer.writeBytes( arrRaw, 3 ); // 바이트 경계
    const uint8 arrExpected[] = { 0xED, 0xCD, 0xAB, 0x5D, 0x00, 0x00, 0x50, 0x40, 0x7E, 0x64, 0x15, 0x88, 0x07, 0x0E,
                                  0x08, 0x10, 0x18, 0xF0, 0x07, 0xFC, 0xFF, 0xFF, 0xFF, 0x07, 0x01, 0x02, 0x03 };
    SW_REQUIRE_EQUAL( static_cast<int32>( sizeof( arrExpected ) ), writer.getByteCount() );
    SW_EXPECT_EQUAL( 216, writer.getBitCount() );
    for ( size_t index = 0; index < sizeof( arrExpected ); ++index )
    {
        SW_EXPECT_EQUAL( static_cast<int32>( arrExpected[index] ), static_cast<int32>( writer.getBytes()[index] ) );
    }

    // 무작위 — 폭 1..32 비트와 경계를 가리지 않는 바이트 덩어리를 섞어 쓰고 그대로 읽는다. 쓰기를 비워도 다시 쓸 수 있다.
    uint32 state = 0x2545F491u;
    for ( int32 round = 0; round < 500; ++round )
    {
        writer.clear();
        uint32      arrValue[48]{};
        int32       arrWidth[48]{};
        uint8       arrBlob[48][6]{};
        const int32 fieldCount = 1 + static_cast<int32>( nextBitStreamTestRandom( state ) % 48 );
        for ( int32 field = 0; field < fieldCount; ++field )
        {
            if ( nextBitStreamTestRandom( state ) % 4 == 0 )
            {
                arrWidth[field] = -static_cast<int32>( nextBitStreamTestRandom( state ) % 7 ); // 0..6 바이트
                for ( int32 byteIndex = 0; byteIndex < -arrWidth[field]; ++byteIndex )
                {
                    arrBlob[field][byteIndex] = static_cast<uint8>( nextBitStreamTestRandom( state ) );
                }
                writer.writeBytes( arrBlob[field], -arrWidth[field] );
                continue;
            }
            arrWidth[field] = 1 + static_cast<int32>( nextBitStreamTestRandom( state ) % 32 );
            arrValue[field] = nextBitStreamTestRandom( state ) & ( arrWidth[field] == 32 ? 0xFFFFFFFFu : ( 1u << arrWidth[field] ) - 1u );
            writer.writeBits( arrValue[field], arrWidth[field] );
        }
        BitReader reader( writer.getBytes().data(), writer.getByteCount() );
        for ( int32 field = 0; field < fieldCount; ++field )
        {
            if ( arrWidth[field] <= 0 )
            {
                uint8 arrRead[6]{};
                SW_REQUIRE_TRUE( reader.readBytes( arrRead, -arrWidth[field] ) );
                for ( int32 byteIndex = 0; byteIndex < -arrWidth[field]; ++byteIndex )
                {
                    SW_REQUIRE_EQUAL( static_cast<int32>( arrBlob[field][byteIndex] ), static_cast<int32>( arrRead[byteIndex] ) );
                }
                continue;
            }
            SW_REQUIRE_TRUE( reader.readBits( arrWidth[field] ) == arrValue[field] );
        }
        SW_REQUIRE_FALSE( reader.hasFailed() );
        SW_EXPECT_TRUE( reader.getBitsRemaining() < 8 );
    }
}

/**
 * @brief [BitStreamTest] 손 본문 읽기 도우미 — 등록 밖 열거자 · 상한 넘는 개수 · 남는 비트는 false 이고 넘침으로 표시한다
 */
SW_TEST_CASE( BitStreamTest, HandBodyReadHelpersRejectOutOfRangeAndTrailingBits )
{
    BitWriter writer;
    writer.writeBits( 2, 2 ); // Third
    writer.writeBits( 3, 2 ); // Count — 등록 밖
    BitReader         enumReader( writer.getBytes().data(), writer.getByteCount() );
    BitStreamTestType type = BitStreamTestType::First;
    type                   = BitReaderTestAccess::readEnum<BitStreamTestType>( enumReader, 2 );
    SW_EXPECT_FALSE( enumReader.hasFailed() );
    SW_EXPECT_TRUE( type == BitStreamTestType::Third );
    type = BitReaderTestAccess::readEnum<BitStreamTestType>( enumReader, 2 );
    SW_EXPECT_TRUE( type == BitStreamTestType::First ); // 실패하면 0 번 열거자다 — 등록 밖 값이 새지 않는다
    SW_EXPECT_TRUE( enumReader.hasFailed() );

    writer.clear();
    writer.writeVarUint( 8u );
    writer.writeVarUint( 9u );
    BitReader countReader( writer.getBytes().data(), writer.getByteCount() );
    uint32    count = 0;
    count           = countReader.readCount( 8 );
    SW_EXPECT_FALSE( countReader.hasFailed() );
    SW_EXPECT_EQUAL( 8u, count );
    SW_EXPECT_EQUAL( 0u, countReader.readCount( 8 ) );
    SW_EXPECT_TRUE( countReader.hasFailed() );

    // 다 읽었으면 참, 한 바이트가 남거나 채움 비트가 0 이 아니면 거짓이다.
    writer.clear();
    writer.writeVarUint( 5u );
    BitReader exactReader( writer.getBytes().data(), writer.getByteCount() );
    (void)exactReader.readVarUint(); // 읽는 자리만 끝으로 옮긴다
    SW_EXPECT_TRUE( exactReader.readEnd() );
    writer.writeBits( 0xFFu, 8 );
    BitReader trailingReader( writer.getBytes().data(), writer.getByteCount() );
    (void)trailingReader.readVarUint(); // 읽는 자리만 옮긴다 — 뒤에 한 바이트가 남는다
    SW_EXPECT_FALSE( trailingReader.readEnd() );
    SW_EXPECT_TRUE( trailingReader.hasFailed() );
    writer.clear();
    writer.writeBits( 0x7u, 3 );
    BitReader paddingReader( writer.getBytes().data(), writer.getByteCount() );
    (void)paddingReader.readBits( 1 ); // 읽는 자리만 옮긴다
    SW_EXPECT_FALSE( paddingReader.readEnd() ); // 남은 2 비트가 0 이 아니다
}

/**
 * @brief [BitStreamTest] 이동된 쓰개는 빈 쓰개라 다시 쓰면 처음부터 쓴 것과 같은 바이트다. 쓸 수 없는 쓰기(데이터 없는 바이트 · 쓰지 않은 자리 덮어쓰기)는 실패로 남는다
 * @details 변이: 이동 생성자가 비트 수를 남기면 다시 쓴 바이트 앞에 0 바이트가 깔리고, `overwriteByte` 가 밖을 조용히 건너뛰면 `hasFailed` 가 거짓이다.
 */
SW_TEST_CASE( BitStreamTest, MovedFromWriterIsEmptyAndUnwritableWritesFail )
{
    BitWriter source;
    source.writeUint32( 0xDEADBEEFu );
    source.writeBits( 0xFFu, 8 );
    const BitWriter moved{ std::move( source ) };
    SW_EXPECT_EQUAL( 40, moved.getBitCount() );
    SW_EXPECT_EQUAL( 0, source.getBitCount() ); // 이동된 원본을 다시 쓰는 것이 테스트 대상이다
    source.writeBits( 0x5u, 3 );
    BitWriter fresh;
    fresh.writeBits( 0x5u, 3 );
    SW_EXPECT_TRUE( source.getBytes() == fresh.getBytes() );
    SW_EXPECT_FALSE( source.hasFailed() );

    BitWriter writer;
    writer.writeBits( 0xABu, 8 );
    writer.writeBits( 0x1u, 4 );
    writer.overwriteByte( 0, 0x11u ); // 다 쓴 바이트는 바꾼다
    SW_EXPECT_FALSE( writer.hasFailed() );
    SW_EXPECT_EQUAL( uint8{ 0x11 }, writer.getBytes()[0] );
    writer.overwriteByte( 1, 0x22u ); // 반만 쓴 바이트
    SW_EXPECT_TRUE( writer.hasFailed() );
    SW_EXPECT_EQUAL( uint8{ 0x1 }, writer.getBytes()[1] );

    writer.clear();
    writer.writeBytes( nullptr, 4 );
    SW_EXPECT_TRUE( writer.hasFailed() );
    SW_EXPECT_EQUAL( 0, writer.getBitCount() );
    writer.clear();
    writer.writeBytes( nullptr, -1 );
    SW_EXPECT_TRUE( writer.hasFailed() );
}

SW_TEST_FILE_END()
