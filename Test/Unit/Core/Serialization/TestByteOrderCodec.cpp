// ByteOrderCodec — 바이트 위치(리틀은 낮은 바이트, 빅은 높은 바이트가 앞), 부호 있는 값 왕복, 쓰기 · 덧붙이기가 같은 바이트를 내는지. 읽기는 `ByteReader` 로만 한다(날 읽기는 감췄다).
#include "pch.h"

#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"

#include "Framework/TestCaseRegistration.h"

#include <limits>
#include <type_traits>

SW_TEST_FILE_BEGIN( TestByteOrderCodec )

using namespace sw;

SW_TEST_CASE( ByteOrderCodecTest, ReadsLowByteFirst )
{
    const uint8 byteArray[8] = { 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08 };
    SW_EXPECT_EQUAL( static_cast<uint16>( 0x0201u ), ByteReader( byteArray, sizeof( byteArray ) ).readUint16() );
    SW_EXPECT_EQUAL( 0x04030201u, ByteReader( byteArray, sizeof( byteArray ) ).readUint32() );
    SW_EXPECT_EQUAL( 0x0807060504030201ull, ByteReader( byteArray, sizeof( byteArray ) ).readUint64() );
    SW_EXPECT_EQUAL( 0x05040302u, ByteReader( byteArray + 1, sizeof( byteArray ) - 1 ).readUint32() ); // 정렬되지 않은 주소
}

SW_TEST_CASE( ByteOrderCodecTest, WriteAndAppendProduceSameBytes )
{
    uint8 writtenArray[14] = {};
    ByteOrderCodec::writeUint16( writtenArray, 0xBEEFu );
    ByteOrderCodec::writeUint32( writtenArray + 2, 0xDEADBEEFu );
    ByteOrderCodec::writeUint64( writtenArray + 6, 0x0123456789ABCDEFull );

    vector<uint8> appendedBytes;
    ByteOrderCodec::appendUint16( appendedBytes, 0xBEEFu );
    ByteOrderCodec::appendUint32( appendedBytes, 0xDEADBEEFu );
    ByteOrderCodec::appendUint64( appendedBytes, 0x0123456789ABCDEFull );

    SW_REQUIRE_EQUAL( sizeof( writtenArray ), appendedBytes.size() );
    for ( size_t index = 0; index < appendedBytes.size(); ++index )
    {
        SW_EXPECT_EQUAL( writtenArray[index], appendedBytes[index] );
    }
    SW_EXPECT_EQUAL( static_cast<uint8>( 0xEF ), writtenArray[0] );
    SW_EXPECT_EQUAL( static_cast<uint8>( 0xEF ), writtenArray[2] );
    SW_EXPECT_EQUAL( static_cast<uint8>( 0x01 ), writtenArray[13] );
}

// 네 글자 표식은 첫 글자가 낮은 바이트다 — 리틀 엔디언으로 쓰면 파일 앞 네 바이트가 글자 순서 그대로다(DDS 표식과 같은 값).
static_assert( ByteOrderCodec::makeFourCC( "DDS " ) == 0x20534444u, "FourCC 는 파일 바이트 순서(리틀 엔디언)다" );

SW_TEST_CASE( ByteOrderCodecTest, SignedValuesRoundTrip )
{
    vector<uint8> bytes;
    ByteOrderCodec::appendInt16( bytes, static_cast<int16>( -2 ) );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), bytes.size() );
    SW_EXPECT_EQUAL( static_cast<uint8>( 0xFE ), bytes[0] );
    SW_EXPECT_EQUAL( static_cast<int16>( -2 ), ByteReader( bytes.data(), bytes.size() ).readInt16() );

    uint8 byteArray[8] = {};
    ByteOrderCodec::writeInt64( byteArray, -1234567890123ll );
    SW_EXPECT_EQUAL( -1234567890123ll, ByteReader( byteArray, sizeof( byteArray ) ).readInt64() );

    constexpr int64 kLowest = std::numeric_limits<int64>::min(); // 부호 비트 하나만 선 값
    vector<uint8>   appendedBytes;
    ByteOrderCodec::appendInt64( appendedBytes, kLowest );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 8 ), appendedBytes.size() );
    SW_EXPECT_EQUAL( static_cast<uint8>( 0x00 ), appendedBytes[0] );
    SW_EXPECT_EQUAL( static_cast<uint8>( 0x80 ), appendedBytes[7] );
    SW_EXPECT_EQUAL( kLowest, ByteReader( appendedBytes.data(), appendedBytes.size() ).readInt64() );
}

SW_TEST_CASE( ByteOrderCodecTest, BigEndianPutsHighByteFirst )
{
    const uint8 byteArray[8] = { 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08 };
    SW_EXPECT_EQUAL( static_cast<uint16>( 0x0102u ), ByteReader( byteArray, sizeof( byteArray ) ).readUint16<ByteOrder::Big>() );
    SW_EXPECT_EQUAL( 0x01020304u, ByteReader( byteArray, sizeof( byteArray ) ).readUint32<ByteOrder::Big>() );
    SW_EXPECT_EQUAL( 0x0102030405060708ull, ByteReader( byteArray, sizeof( byteArray ) ).readUint64<ByteOrder::Big>() );

    vector<uint8> bytes;
    ByteOrderCodec::appendUint16<ByteOrder::Big>( bytes, 0xBEEFu );
    ByteOrderCodec::appendUint32<ByteOrder::Big>( bytes, 0xDEADBEEFu );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 6 ), bytes.size() );
    SW_EXPECT_EQUAL( static_cast<uint8>( 0xBE ), bytes[0] );
    SW_EXPECT_EQUAL( static_cast<uint8>( 0xDE ), bytes[2] );
    SW_EXPECT_EQUAL( static_cast<uint8>( 0xEF ), bytes[5] );
    ByteReader reader( bytes.data(), bytes.size() );
    SW_EXPECT_EQUAL( static_cast<uint16>( 0xBEEFu ), reader.readUint16<ByteOrder::Big>() );
    SW_EXPECT_EQUAL( 0xDEADBEEFu, reader.readUint32<ByteOrder::Big>() );
    SW_EXPECT_FALSE( reader.hasFailed() );
}

namespace
{
    // 날 읽기(`ByteOrderCodec::read*`)는 비공개다 — 바깥이 부르면 컴파일 오류여야 한다(접근 검사는 치환 실패다). 읽기는 범위를 보는 `ByteReader` 만 한다.
    template <typename T, typename = void>
    struct IsRawReadCallable : std::false_type
    {
    };
    template <typename T>
    struct IsRawReadCallable<T, std::void_t<decltype( T::readUint32( std::declval<const uint8*>() ) )>> : std::true_type
    {
    };
    static_assert( IsRawReadCallable<sw::ByteOrderCodec>::value == false, "ByteOrderCodec::read* must stay private - read through ByteReader" );
} // namespace

SW_TEST_CASE( ByteOrderCodecTest, CountReadStopsAtRemainingBytes )
{
    vector<uint8> bytes;
    ByteOrderCodec::appendUint32( bytes, 1000000u ); // 원소 백만 개라고 적었지만 뒤에 바이트가 없다
    ByteReader shortReader( bytes.data(), bytes.size() );
    uint32     count = 7;
    count            = shortReader.readCount( 4 );
    SW_EXPECT_TRUE( shortReader.hasFailed() );
    SW_EXPECT_EQUAL( 0u, count ); // 실패하면 0 — 할당 크기로 쓰여도 아무것도 잡지 않는다

    ByteOrderCodec::appendUint32( bytes, 0xAABBCCDDu );
    bytes[0] = 1;
    bytes[1] = bytes[2] = bytes[3] = 0;
    ByteReader fullReader( bytes.data(), bytes.size() );
    count = fullReader.readCount( 4 );
    SW_EXPECT_FALSE( fullReader.hasFailed() );
    SW_EXPECT_EQUAL( 1u, count );
}

SW_TEST_FILE_END()
