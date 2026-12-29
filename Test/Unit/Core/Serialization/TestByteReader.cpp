// ByteWriter · ByteReader — 리틀 엔디언 왕복, 실수 비트 보존, 남은 바이트를 넘는 읽기가 버퍼 밖을 읽지 않고 넘침으로 남는지.
#include "pch.h"

#include "Core/Serialization/ByteReader.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Serialization/ByteWriterTestAccess.h"

SW_TEST_FILE_BEGIN( TestByteReader )

using namespace sw;

SW_TEST_CASE( ByteStreamTest, WriteThenReadRoundTrips )
{
    vector<uint8> bytes;
    ByteWriter    writer{ bytes };
    writer.writeUint8( 0x7Fu );
    ByteWriterTestAccess::writeUint16( writer, 0xBEEFu );
    writer.writeUint32( 0xDEADBEEFu );
    writer.writeUint64( 0x0123456789ABCDEFull );
    writer.writeInt64( -1234567890123ll );
    writer.writeFloat32( -2.5f );
    const uint8 arrTail[3] = { 1, 2, 3 };
    writer.writeBytes( arrTail, sizeof( arrTail ) );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 + 2 + 4 + 8 + 8 + 4 + 3 ), writer.getByteCount() );
    SW_EXPECT_EQUAL( static_cast<uint8>( 0xEF ), bytes[1] ); // 낮은 바이트가 앞

    ByteReader reader{ bytes.data(), bytes.size() };
    SW_EXPECT_EQUAL( static_cast<uint8>( 0x7Fu ), reader.readUint8() );
    SW_EXPECT_EQUAL( static_cast<uint16>( 0xBEEFu ), reader.readUint16() );
    SW_EXPECT_EQUAL( 0xDEADBEEFu, reader.readUint32() );
    SW_EXPECT_EQUAL( 0x0123456789ABCDEFull, reader.readUint64() );
    SW_EXPECT_EQUAL( -1234567890123ll, reader.readInt64() );
    SW_EXPECT_EQUAL( -2.5f, reader.readFloat32() );
    uint8 arrRead[3] = {};
    SW_EXPECT_TRUE( reader.readBytes( arrRead, sizeof( arrRead ) ) );
    SW_EXPECT_EQUAL( static_cast<uint8>( 3 ), arrRead[2] );
    SW_EXPECT_EQUAL( static_cast<size_t>( 0 ), reader.getRemainingByteCount() );
    SW_EXPECT_FALSE( reader.hasFailed() );
}

/**
 * @brief [ByteStreamTest] 구간 검사는 빼서 비교해 넘치지 않고, 차원의 곱은 넘치면 false 다(개수 검사는 `ReadLimitsTest`)
 */
SW_TEST_CASE( ByteStreamTest, CountChecksDoNotOverflow )
{
    SW_EXPECT_TRUE( ByteReader::isRangeInside( 2, 3, 5 ) );
    SW_EXPECT_TRUE( ByteReader::isRangeInside( 5, 0, 5 ) ); // 끝의 빈 구간
    SW_EXPECT_FALSE( ByteReader::isRangeInside( 3, 3, 5 ) );
    SW_EXPECT_FALSE( ByteReader::isRangeInside( 6, 0, 5 ) );
    SW_EXPECT_FALSE( ByteReader::isRangeInside( 0xFFFFFFFFu, 6, 3 ) );             // 32 비트로 더하면 5 로 돌아 통과할 값
    SW_EXPECT_FALSE( ByteReader::isRangeInside( 1, ~uint64{ 0 }, ~uint64{ 0 } ) ); // 64 비트로도 넘칠 값

    uint64 product = 0;
    SW_EXPECT_TRUE( ByteReader::tryMultiplyCounts( { 65536, 65536, 16 }, product ) );
    SW_EXPECT_EQUAL( uint64{ 1 } << 36, product );
    SW_EXPECT_FALSE( ByteReader::tryMultiplyCounts( { uint64{ 1 } << 31, uint64{ 1 } << 31, 4 }, product ) ); // 2^64 — 그대로 곱하면 0
    SW_EXPECT_TRUE( ByteReader::tryMultiplyCounts( { 0, uint64{ 1 } << 63, uint64{ 1 } << 63 }, product ) );
    SW_EXPECT_EQUAL( uint64{ 0 }, product );
}

/**
 * @brief [ByteStreamTest] 목록 읽기는 위조된 개수를 할당 전에 거르고, 잘리거나 원소가 거절되면 빈 목록과 실패를 남긴다
 */
SW_TEST_CASE( ByteStreamTest, ListReadsRefuseCraftedCountsAndTruncation )
{
    vector<uint8> bytes;
    ByteWriter    writer{ bytes };
    writer.writeUint32( 3 );
    writer.writeUint32( 10 );
    writer.writeUint32( 20 );
    writer.writeUint32( 30 );

    const auto readValue = []( ByteReader& reader, uint32& outValue )
    {
        outValue = reader.readUint32();
    };
    {
        ByteReader     reader{ bytes.data(), bytes.size() };
        vector<uint32> listValue;
        SW_REQUIRE_TRUE( reader.readCountedList( listValue, sizeof( uint32 ), [&]( uint32& outValue )
        { readValue( reader, outValue ); } ) );
        SW_REQUIRE_EQUAL( size_t{ 3 }, listValue.size() );
        SW_EXPECT_EQUAL( 30u, listValue[2] );
        SW_EXPECT_TRUE( reader.isFullyRead() );
    }
    // 모든 길이의 잘림: 어느 길이에서도 목록이 비고 실패다.
    for ( size_t length = 0; length < bytes.size(); ++length )
    {
        ByteReader     reader{ bytes.data(), length };
        vector<uint32> listValue{ 99u };
        SW_EXPECT_FALSE( reader.readCountedList( listValue, sizeof( uint32 ), [&]( uint32& outValue )
        { readValue( reader, outValue ); } ) );
        SW_EXPECT_TRUE( listValue.empty() );
        SW_EXPECT_TRUE( reader.hasFailed() );
    }
    // 위조된 개수: 원소를 부르기 전에 멈춘다(할당하지 않는다).
    {
        vector<uint8> crafted;
        ByteWriter    craftedWriter{ crafted };
        craftedWriter.writeUint32( 0xFFFFFFFFu );
        craftedWriter.writeUint32( 1 );
        ByteReader     reader{ crafted.data(), crafted.size() };
        vector<uint64> listValue;
        uint32         callCount = 0;
        SW_EXPECT_FALSE( reader.readCountedList( listValue, sizeof( uint64 ), [&]( uint64& )
        { ++callCount; } ) );
        SW_EXPECT_EQUAL( 0u, callCount );
    }
    // 원소가 거절하면 그 자리에서 멈춘다.
    {
        ByteReader     reader{ bytes.data(), bytes.size() };
        vector<uint32> listValue;
        uint32         callCount = 0;
        SW_EXPECT_FALSE( reader.readCountedList( listValue, sizeof( uint32 ), [&]( uint32& outValue ) -> bool
        {
            ++callCount;
            outValue = reader.readUint32();
            return outValue != 20u;
        } ) );
        SW_EXPECT_EQUAL( 2u, callCount );
        SW_EXPECT_TRUE( listValue.empty() );
    }
    // POD 표: 개수 × 크기가 넘치는 값도 거른다.
    {
        ByteReader     reader{ bytes.data(), bytes.size() };
        vector<uint32> listValue;
        SW_EXPECT_FALSE( reader.readPodList( listValue, uint64{ 1 } << 62 ) );
        SW_EXPECT_TRUE( listValue.empty() );
    }
    {
        ByteReader     reader{ bytes.data(), bytes.size() };
        vector<uint32> listValue;
        SW_REQUIRE_TRUE( reader.readPodList( listValue, 4 ) );
        SW_EXPECT_EQUAL( 3u, listValue[0] );
        SW_EXPECT_TRUE( reader.isFullyRead() );
    }
}

/**
 * @brief [ByteStreamTest] 실수 읽기는 NaN · 무한대를 0 과 실패로 답하고 위치는 넘어간다. 유한한 값은 그대로다
 */
SW_TEST_CASE( ByteStreamTest, FloatReadRefusesNonFinite )
{
    vector<uint8> bytes;
    ByteWriter    writer{ bytes };
    writer.writeUint32( 0x7FC00000u ); // NaN
    writer.writeUint32( 0x7F800000u ); // +무한대
    writer.writeUint32( 0xFF800000u ); // -무한대
    writer.writeFloat32( 1.5f );

    for ( size_t skip = 0; skip < 3; ++skip )
    {
        ByteReader reader{ bytes.data(), bytes.size() };
        SW_REQUIRE_TRUE( reader.skipBytes( skip * 4 ) );
        SW_EXPECT_EQUAL( 0.0f, reader.readFloat32() );
        SW_EXPECT_TRUE( reader.hasFailed() );
    }
    ByteReader reader{ bytes.data(), bytes.size() };
    SW_REQUIRE_TRUE( reader.skipBytes( 12 ) );
    SW_EXPECT_EQUAL( 1.5f, reader.readFloat32() );
    SW_EXPECT_TRUE( reader.isFullyRead() );
}

SW_TEST_CASE( ByteStreamTest, ShortReadOverflowsWithoutMoving )
{
    const uint8 arrByte[3] = { 0x01, 0x02, 0x03 };
    ByteReader  reader{ arrByte, sizeof( arrByte ) };
    SW_EXPECT_EQUAL( 0u, reader.readUint32() ); // 3 바이트뿐이라 읽지 않는다
    SW_EXPECT_TRUE( reader.hasFailed() );
    SW_EXPECT_EQUAL( static_cast<size_t>( 0 ), reader.getOffset() );
    SW_EXPECT_EQUAL( static_cast<uint16>( 0x0201u ), reader.readUint16() ); // 남은 바이트 안의 읽기는 이어서 된다
    SW_EXPECT_FALSE( reader.skipBytes( 2 ) );
    SW_EXPECT_TRUE( reader.skipBytes( 1 ) );

    ByteReader emptyReader{ nullptr, 16 }; // 데이터가 없으면 길이를 믿지 않는다
    SW_EXPECT_EQUAL( static_cast<size_t>( 0 ), emptyReader.getRemainingByteCount() );
    SW_EXPECT_EQUAL( 0.0f, emptyReader.readFloat32() );
    SW_EXPECT_TRUE( emptyReader.hasFailed() );
}

/**
 * @brief [ByteStreamTest] 가변 정수(LEB128 · ZigZag)는 경계값까지 왕복하고 값이 작을수록 적은 바이트를 쓴다
 */
SW_TEST_CASE( ByteStreamTest, VarIntBoundariesRoundTripInTheExpectedSize )
{
    struct UnsignedCase
    {
        uint64 _value;
        size_t _byteCount;
    };
    struct SignedCase
    {
        int64  _value;
        size_t _byteCount;
    };
    static constexpr UnsignedCase kArrUnsigned[] = { { 0, 1 }, { 1, 1 }, { 127, 1 }, { 128, 2 }, { 16383, 2 }, { 16384, 3 }, { 0xFFFFFFFFull, 5 }, { 0x123456789ABCDEFull, 9 }, { ~uint64{ 0 }, 10 } };
    static constexpr SignedCase   kArrSigned[]   = { { 0, 1 }, { -1, 1 }, { -2, 1 }, { 63, 1 }, { -64, 1 }, { -128, 2 }, { -32768, 3 }, { -2147483648ll, 5 }, { -9223372036854775807ll, 10 } };

    vector<uint8> bytes;
    ByteWriter    writer{ bytes };
    for ( const UnsignedCase& test : kArrUnsigned )
    {
        const size_t before = writer.getByteCount();
        ByteWriterTestAccess::writeVarUint( writer, test._value );
        SW_EXPECT_EQUAL( test._byteCount, writer.getByteCount() - before );
    }
    for ( const SignedCase& test : kArrSigned )
    {
        const size_t before = writer.getByteCount();
        ByteWriterTestAccess::writeVarInt( writer, test._value );
        SW_EXPECT_EQUAL( test._byteCount, writer.getByteCount() - before );
    }

    ByteReader reader{ bytes.data(), bytes.size() };
    for ( const UnsignedCase& test : kArrUnsigned )
    {
        SW_EXPECT_EQUAL( test._value, reader.readVarUint() );
    }
    for ( const SignedCase& test : kArrSigned )
    {
        SW_EXPECT_EQUAL( test._value, reader.readVarInt() );
    }
    SW_EXPECT_TRUE( reader.isFullyRead() );
}

/**
 * @brief [ByteStreamTest] 가변 정수 · 길이 붙은 글 · 바이트 · POD · 덮어쓰기가 왕복하고, 잘린 글은 false 와 넘침을 남긴다(옛 Engine BinaryStream 의 몫)
 */
SW_TEST_CASE( ByteStreamTest, VarIntsStringsPodsRoundTripAndTruncationFails )
{
    struct Header
    {
        uint32  _magic;
        float32 _scale;
    };
    sw::vector<uint8> bytes;
    sw::ByteWriter    writer{ bytes };
    writer.writeUint32( 0 ); // 뒤에 덮어쓸 자리
    ByteWriterTestAccess::writeVarUint( writer, 300u );
    ByteWriterTestAccess::writeVarInt( writer, -5 );
    writer.writeString( "hello" );
    writer.writeByteVector( { 1, 2, 3 } );
    writer.writePod( Header{ 0xABCDu, 2.5f } );
    writer.writePodAt( 0, uint32{ 7 } );

    sw::ByteReader    reader{ bytes.data(), bytes.size() };
    uint64            unsignedValue = 0;
    int32             signedValue   = 0;
    sw::string        text;
    sw::vector<uint8> listByte;
    Header            header{};
    SW_EXPECT_EQUAL( 7u, reader.readUint32() );
    unsignedValue = reader.readVarUint();
    SW_REQUIRE_FALSE( reader.hasFailed() );
    signedValue = reader.readVarInt<int32>();
    SW_REQUIRE_FALSE( reader.hasFailed() );
    text = reader.readString();
    SW_REQUIRE_FALSE( reader.hasFailed() );
    listByte = reader.readByteVector();
    SW_REQUIRE_FALSE( reader.hasFailed() );
    header = reader.readPod<Header>();
    SW_REQUIRE_FALSE( reader.hasFailed() );
    SW_EXPECT_EQUAL( uint64{ 300 }, unsignedValue );
    SW_EXPECT_EQUAL( -5, signedValue );
    SW_EXPECT_TRUE( text == "hello" );
    SW_EXPECT_EQUAL( size_t{ 3 }, listByte.size() );
    SW_EXPECT_EQUAL( 0xABCDu, header._magic );
    SW_EXPECT_EQUAL( 2.5f, header._scale );
    SW_EXPECT_FALSE( reader.hasFailed() );
    SW_EXPECT_EQUAL( size_t{ 0 }, reader.getRemainingByteCount() );

    sw::vector<uint8> truncated;
    sw::ByteWriter    shortWriter{ truncated };
    shortWriter.writeString( "hello" );
    truncated.resize( truncated.size() - 2 );
    sw::ByteReader shortReader{ truncated.data(), truncated.size() };
    text = shortReader.readString();
    SW_EXPECT_TRUE( shortReader.hasFailed() );
    SW_EXPECT_TRUE( text.empty() ); // 실패한 읽기는 빈 값이다 — 옛 값이 남지 않는다
}

/**
 * @brief [ByteStreamTest] 이미 쓴 길이를 넘는 `writePodAt` 은 범위 검사가 알리고(개발 구성) 아무것도 쓰지 않으며 쓰기 실패를 남긴다 — 경계 안 덮어쓰기는 잡히지 않는다(음성 대조)
 */
SW_TEST_CASE( ByteStreamTest, WritePodAtPastTheEndIsCheckedAndFails )
{
    vector<uint8> bytes;
    ByteWriter    writer{ bytes };
    writer.writeUint32( 0 );
    writer.writeUint32( 0 );
    {
        const test::ScopedAssertCapture assertCapture;
        writer.writePodAt( 4, uint32{ 0x11223344u } );
        SW_EXPECT_EQUAL( 0u, assertCapture.getCount() );
        SW_EXPECT_FALSE( writer.hasFailed() );
    }
    {
        const test::ScopedAssertCapture assertCapture;
        writer.writePodAt( 6, uint32{ 0xFFFFFFFFu } ); // 끝을 2 바이트 넘는다
        writer.writePodAt( 9, uint8{ 0xFF } );         // 시작부터 끝 밖
        if constexpr ( test::ScopedAssertCapture::kAssertsAreActive )
            SW_EXPECT_EQUAL( 2u, assertCapture.getCount() );
    }
    SW_EXPECT_TRUE( writer.hasFailed() ); // 배포 구성에서도 조용히 건너뛰지 않는다
    SW_REQUIRE_EQUAL( size_t( 8 ), bytes.size() );
    SW_EXPECT_EQUAL( uint8{ 0x44 }, bytes[4] );
    SW_EXPECT_EQUAL( uint8{ 0x11 }, bytes[7] );
}

/**
 * @brief [ByteStreamTest] 데이터 없이(`nullptr`) 길이만 준 `writeBytes` 는 쓰지 않고 쓰기 실패를 남긴다. 길이 0 은 데이터가 없어도 성공이다
 */
SW_TEST_CASE( ByteStreamTest, WriteBytesWithoutDataFails )
{
    vector<uint8> bytes;
    ByteWriter    writer{ bytes };
    writer.writeBytes( nullptr, 0 );
    SW_EXPECT_FALSE( writer.hasFailed() );
    writer.writeBytes( nullptr, 4 );
    SW_EXPECT_TRUE( writer.hasFailed() );
    SW_EXPECT_TRUE( bytes.empty() );

    // 읽기도 받을 자리 없이 길이만 주면 실패이고 읽는 자리는 그대로다
    const uint8 arrSource[2] = { 7, 9 };
    ByteReader  reader{ arrSource, 2 };
    SW_EXPECT_FALSE( reader.readBytes( nullptr, 1 ) );
    SW_EXPECT_TRUE( reader.hasFailed() );
    SW_EXPECT_EQUAL( size_t( 2 ), reader.getRemainingByteCount() );
}

/**
 * @brief [ByteStreamTest] 앞 내용이 있는 버퍼에 `reserve` 를 되풀이해도 용량이 꼭 맞게가 아니라 두 배 이상으로 늘어 재할당이 로그 횟수로 끝나는지 검증
 */
SW_TEST_CASE( ByteStreamTest, ReserveOnFilledBufferGrowsGeometrically )
{
    vector<uint8> bytes;
    ByteWriter    writer{ bytes };
    writer.reserve( 64 );
    SW_EXPECT_TRUE( bytes.capacity() >= size_t( 64 ) );
    uint32 growCount = 0;
    for ( uint32 index = 0; index < 1000; ++index )
    {
        const size_t capacityBefore = bytes.capacity();
        writer.reserve( 4 );
        writer.writeUint32( index );
        if ( bytes.capacity() != capacityBefore )
        {
            ++growCount;
            SW_EXPECT_TRUE( bytes.capacity() >= capacityBefore * 2 );
        }
    }
    SW_EXPECT_EQUAL( size_t( 4000 ), bytes.size() );
    SW_EXPECT_TRUE( growCount <= 8u ); // 64 → 4000 바이트는 두 배씩 여섯 번이다. 꼭 맞게 잡으면 천 번이다
}

/**
 * @brief [ByteStreamTest] 끝 검사 `finish()` 는 끈적한 실패 하나로 판정한다 — 끝까지 읽으면 성공, 남은 바이트 · 지난 실패(읽기 부족 · markFailed)는 오류이고 뒤 읽기가 실패를 지우지 않는다
 */
SW_TEST_CASE( ByteStreamTest, FinishReportsStickyFailureAndTrailingBytes )
{
    vector<uint8> bytes;
    ByteWriter    writer{ bytes };
    writer.writeUint32( 7 );
    writer.writeUint8( 1 );
    {
        ByteReader reader{ bytes.data(), bytes.size() };
        SW_EXPECT_EQUAL( 7u, reader.readUint32() );
        SW_EXPECT_FALSE( reader.finish().has_value() ); // 1 바이트가 남았다
        SW_EXPECT_EQUAL( uint8( 1 ), reader.readUint8() );
        SW_EXPECT_TRUE( reader.finish().has_value() );
    }
    {
        ByteReader reader{ bytes.data(), bytes.size() };
        SW_EXPECT_EQUAL( uint64( 0 ), reader.readUint64() ); // 8 바이트가 없다 — 0 을 돌려주고 실패를 세운다
        SW_EXPECT_EQUAL( 7u, reader.readUint32() );          // 실패 뒤에도 읽을 수는 있지만
        SW_EXPECT_EQUAL( uint8( 1 ), reader.readUint8() );
        SW_EXPECT_FALSE( reader.finish().has_value() ); // 실패는 끈적하다 — 끝까지 읽어도 지워지지 않는다
    }
    {
        ByteReader reader{ bytes.data(), bytes.size() };
        (void)reader.readUint32(); // 읽는 자리만 옮긴다 — 볼 것은 아래 markFailed 다
        (void)reader.readUint8(); // 위와 같다
        reader.markFailed(); // 값이 형식에 맞지 않을 때 부르는 쪽이 세운다 — 같은 깃발이다
        SW_EXPECT_FALSE( reader.finish().has_value() );
        SW_EXPECT_TRUE( reader.hasFailed() );
    }
}

namespace
{
    /** @brief 출력 인자 꼴(`reader.readX( out )`)을 부를 수 있으면 true — 값 읽기만 남았는지 컴파일 때 본다. */
    template <typename T, typename = void>
    struct HasOutParamPodRead : std::false_type
    {
    };
    template <typename T>
    struct HasOutParamPodRead<T, std::void_t<decltype( std::declval<T&>().readPod( std::declval<uint32&>() ) )>> : std::true_type
    {
    };
    template <typename T, typename = void>
    struct HasOutParamStringRead : std::false_type
    {
    };
    template <typename T>
    struct HasOutParamStringRead<T, std::void_t<decltype( std::declval<T&>().readString( std::declval<string&>() ) )>> : std::true_type
    {
    };
    static_assert( HasOutParamPodRead<ByteReader>::value == false, "ByteReader::readPod returns the value - no output parameter" );
    static_assert( HasOutParamStringRead<ByteReader>::value == false, "ByteReader::readString returns the value - no output parameter" );
} // namespace

/**
 * @brief 끝을 넘는 값 읽기는 값 초기화한 결과(0 · 빈 값 · nullptr)를 돌려주고 끈적한 실패를 세운다 — 버퍼 밖을 읽지 않고 옛 값도 남지 않는다.
 * @details 변이: `readPod` 가 모자란 바이트에도 복사하면 버퍼 밖을 읽고(ASan) 값이 0 이 아니다. `readCount` 가 거른 개수 대신 적힌 개수를 돌려주면 1000000 이 나온다.
 */
SW_TEST_CASE( ByteStreamTest, ValueReadsPastTheEndReturnEmptyAndFail )
{
    vector<uint8> bytes;
    ByteWriter    writer{ bytes };
    writer.writeUint32( 1000000u ); // 원소 백만 개라고 적었지만 뒤에 바이트가 없다
    {
        ByteReader reader{ bytes.data(), bytes.size() };
        SW_EXPECT_EQUAL( 0u, reader.readCount( 4 ) );
        SW_EXPECT_TRUE( reader.hasFailed() );
    }
    {
        ByteReader reader{ bytes.data(), bytes.size() };
        SW_EXPECT_EQUAL( uint64( 0 ), reader.readPod<uint64>() );
        SW_EXPECT_TRUE( reader.hasFailed() );
        SW_EXPECT_EQUAL( size_t( 0 ), reader.getOffset() ); // 모자란 읽기는 자리를 옮기지 않는다
    }
    {
        ByteReader reader{ bytes.data(), bytes.size() };
        SW_EXPECT_TRUE( reader.readString().empty() ); // 길이 백만, 내용 없음
        SW_EXPECT_TRUE( reader.hasFailed() );
        SW_EXPECT_FALSE( reader.finish().has_value() );
    }
    {
        ByteReader reader{ bytes.data(), bytes.size() };
        SW_EXPECT_TRUE( reader.readView( 5 ) == nullptr );
        SW_EXPECT_TRUE( reader.readByteVector().empty() ); // 실패 뒤의 읽기도 빈 값이다
        SW_EXPECT_EQUAL( uint64( 0 ), reader.readVarUint() );
        SW_EXPECT_TRUE( reader.hasFailed() );
    }
}

SW_TEST_FILE_END()
