#include "pch.h"

#include "Core/Container/SecretBuffer.h"

#include "Game/Framework/Runtime/Online/HTTP/HPACKDecoder.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestHPACK )

// HPACKTest — HTTP/2 헤더 압축(RFC 7541). 부록 C 의 예제 바이트(허프만 · 동적 표가 이어지는 세 요청)를 풀고, 표 밖 색인 · 상한을 넘는 표 크기 · 깨진 블록을 거절한다(nogpu).

namespace
{
    /** @brief 동적 표의 항목 수와 크기를 `PROPERTY( Transient )` 개발 구성 칸으로 읽는 테스트 창구입니다. */
    struct HPACKDecoderTestAccess
    {
        static constexpr const utf8* kListDynamicField = "_listDynamic";
        static constexpr const utf8* kDynamicSizeField = "_dynamicSize";

        static size_t getDynamicTableCount( const sw::HPACKDecoder& decoder ) { return sw::test::ReflectedFieldRead::readReference<sw::deque<sw::HTTPHeader>>( decoder, kListDynamicField ).size(); }
        static uint32 getDynamicTableSize( const sw::HPACKDecoder& decoder ) { return sw::test::ReflectedFieldRead::read<uint32>( decoder, kDynamicSizeField ); }
    };

    sw::vector<uint8> fromHex( sw::string_view hex )
    {
        sw::vector<uint8> listByte;
        uint32            nibbleCount = 0;
        uint8             current     = 0;
        for ( const utf8 ch : hex )
        {
            int32 value = -1;
            if ( '0' <= ch && ch <= '9' )
                value = ch - '0';
            else if ( 'a' <= ch && ch <= 'f' )
                value = ch - 'a' + 10;
            if ( value < 0 )
                continue; // 공백
            current = static_cast<uint8>( ( current << 4 ) | value );
            if ( ++nibbleCount % 2 == 0 )
                listByte.push_back( current );
        }
        return listByte;
    }

    bool decode( sw::HPACKDecoder& decoder, sw::string_view hex, sw::vector<sw::HTTPHeader>& outListHeader )
    {
        const sw::vector<uint8> listByte = fromHex( hex );
        return decoder.decode( listByte.data(), listByte.size(), outListHeader ).has_value();
    }

    void expectHeader( const sw::vector<sw::HTTPHeader>& listHeader, size_t index, sw::string_view name, sw::string_view value )
    {
        SW_REQUIRE_TRUE( index < listHeader.size() );
        SW_EXPECT_EQUAL( sw::string( name ), listHeader[index]._name );
        SW_EXPECT_EQUAL( sw::string( value ), listHeader[index]._value );
    }
} // namespace

/**
 * @brief [HPACKTest] RFC 7541 C.4 — 허프만으로 쓴 세 요청을 한 디코더로 차례로 풀면 동적 표가 이어져 같은 헤더가 나온다
 */
SW_TEST_CASE( HPACKTest, DecodesRFC7541HuffmanRequests )
{
    sw::HPACKDecoder           decoder;
    sw::vector<sw::HTTPHeader> listHeader;

    SW_REQUIRE_TRUE( decode( decoder, "8286 8441 8cf1 e3c2 e5f2 3a6b a0ab 90f4 ff", listHeader ) );
    SW_REQUIRE_EQUAL( size_t( 4 ), listHeader.size() );
    expectHeader( listHeader, 0, ":method", "GET" );
    expectHeader( listHeader, 1, ":scheme", "http" );
    expectHeader( listHeader, 2, ":path", "/" );
    expectHeader( listHeader, 3, ":authority", "www.example.com" );
    SW_EXPECT_EQUAL( uint32( 57 ), HPACKDecoderTestAccess::getDynamicTableSize( decoder ) );

    SW_REQUIRE_TRUE( decode( decoder, "8286 84be 5886 a8eb 1064 9cbf", listHeader ) );
    SW_REQUIRE_EQUAL( size_t( 5 ), listHeader.size() );
    expectHeader( listHeader, 3, ":authority", "www.example.com" ); // 동적 표에서
    expectHeader( listHeader, 4, "cache-control", "no-cache" );

    SW_REQUIRE_TRUE( decode( decoder, "8287 85bf 4088 25a8 49e9 5ba9 7d7f 8925 a849 e95b b8e8 b4bf", listHeader ) );
    SW_REQUIRE_EQUAL( size_t( 5 ), listHeader.size() );
    expectHeader( listHeader, 1, ":scheme", "https" );
    expectHeader( listHeader, 2, ":path", "/index.html" );
    expectHeader( listHeader, 4, "custom-key", "custom-value" );
    SW_EXPECT_EQUAL( size_t( 3 ), HPACKDecoderTestAccess::getDynamicTableCount( decoder ) );
    SW_EXPECT_EQUAL( uint32( 164 ), HPACKDecoderTestAccess::getDynamicTableSize( decoder ) );
}

/**
 * @brief [HPACKTest] 쓴 블록을 다시 풀면 같은 헤더이고, 대문자 이름은 쓰지 않는다
 */
SW_TEST_CASE( HPACKTest, EncoderRoundTrips )
{
    const sw::vector<sw::HTTPHeader> listHeader{
        {     ":method",             "POST"},
        {       ":path",        "/v1/token"},
        {"content-type", "application/json"},
        {     "x-trace",           "abc123"}
    };
    sw::SecretBuffer block;
    SW_REQUIRE_TRUE( sw::HPACKEncoder::encode( listHeader, block ) );

    sw::HPACKDecoder           decoder;
    sw::vector<sw::HTTPHeader> decoded;
    SW_REQUIRE_TRUE( decoder.decode( block.data(), block.size(), decoded ) );
    SW_REQUIRE_EQUAL( listHeader.size(), decoded.size() );
    for ( size_t index = 0; index < listHeader.size(); ++index )
    {
        expectHeader( decoded, index, listHeader[index]._name, listHeader[index]._value );
    }

    sw::SecretBuffer refused;
    SW_EXPECT_FALSE( sw::HPACKEncoder::encode( {
                                                   { "Content-Type", "x" }
    },
                                               refused ) );
    SW_EXPECT_TRUE( refused.empty() );
}

/**
 * @brief [HPACKTest] 자격 머리(authorization · cookie)는 "절대 색인하지 않음"(0001xxxx, RFC 7541 6.2.3)으로 쓰고, 다른 머리는 "색인에 더하지 않음"(0000xxxx)이다. 둘 다 같은 값으로 풀린다
 */
SW_TEST_CASE( HPACKTest, CredentialHeadersAreNeverIndexed )
{
    for ( const sw::string_view name : { sw::string_view( "authorization" ), sw::string_view( "cookie" ), sw::string_view( "x-trace" ) } )
    {
        sw::SecretBuffer block;
        SW_REQUIRE_TRUE( sw::HPACKEncoder::encode( {
                                                       sw::HTTPHeader{ sw::string( name ), "test-value" }
        },
                                                   block ) );
        SW_REQUIRE_TRUE( block.empty() == false );
        const uint8 expectedFlags = name == "x-trace" ? 0x00 : 0x10;
        SW_EXPECT_EQUAL( expectedFlags, static_cast<uint8>( block.data()[0] & 0xF0u ) );
        sw::HPACKDecoder           decoder;
        sw::vector<sw::HTTPHeader> decoded;
        SW_REQUIRE_TRUE( decoder.decode( block.data(), block.size(), decoded ).has_value() );
        SW_REQUIRE_EQUAL( size_t( 1 ), decoded.size() );
        expectHeader( decoded, 0, name, "test-value" );
        SW_EXPECT_EQUAL( size_t( 0 ), HPACKDecoderTestAccess::getDynamicTableCount( decoder ) );
    }
}

/**
 * @brief [HPACKTest] 작은 블록이 큰 목록으로 풀리면 거절한다 — 표의 큰 항목 하나를 색인 한 바이트로 되풀이하면 블록 상한(64 KiB) 안에서 수백 메가가 풀린다(RFC 9113 6.5.2)
 */
SW_TEST_CASE( HPACKTest, RefusesAHeaderListThatExpandsPastTheLimit )
{
    constexpr uint32 kEntryValueBytes = 4000;
    constexpr uint32 kRepeatCount     = 60000;
    sw::SecretBuffer block;
    block.appendByte( 0x40 ); // 색인에 더하는 글자 그대로, 이름도 글자
    block.appendByte( 0x01 );
    block.appendByte( 'x' );
    sw::HPACKEncoder::writeInteger( kEntryValueBytes, 7, 0x00, block );
    const sw::vector<uint8> listValue( kEntryValueBytes, static_cast<uint8>( 'v' ) );
    block.append( listValue.data(), listValue.size() );
    sw::vector<sw::HTTPHeader> listHeader;
    sw::HPACKDecoder           oneEntry;
    SW_REQUIRE_TRUE( oneEntry.decode( block.data(), block.size(), listHeader ).has_value() ); // 항목 하나는 받는다
    SW_EXPECT_EQUAL( size_t( 1 ), HPACKDecoderTestAccess::getDynamicTableCount( oneEntry ) );

    const sw::vector<uint8> listRepeat( kRepeatCount, static_cast<uint8>( 0xBE ) ); // 색인 62 — 방금 더한 항목
    block.append( listRepeat.data(), listRepeat.size() );
    sw::HPACKDecoder bomb;
    SW_EXPECT_FALSE( bomb.decode( block.data(), block.size(), listHeader ).has_value() );
    SW_EXPECT_TRUE( listHeader.empty() );
}

/**
 * @brief [HPACKTest] 표 밖 색인, 알린 상한보다 큰 표 크기 갱신, 끝이 잘린 문자열, 틀린 허프만 패딩을 거절하고 목록을 비운다
 */
SW_TEST_CASE( HPACKTest, RefusesMalformedBlocks )
{
    sw::vector<sw::HTTPHeader> listHeader;
    sw::HPACKDecoder           outOfTable;
    SW_EXPECT_FALSE( decode( outOfTable, "be", listHeader ) ); // 색인 62 — 동적 표가 비었다
    SW_EXPECT_TRUE( listHeader.empty() );
    sw::HPACKDecoder zeroIndex;
    SW_EXPECT_FALSE( decode( zeroIndex, "80", listHeader ) ); // 색인 0 은 없다

    sw::HPACKDecoder small( 256 );
    SW_EXPECT_FALSE( decode( small, "3fe1 1f", listHeader ) ); // 표 크기 갱신 4096 > 알린 256

    sw::HPACKDecoder lateSizeUpdate;
    SW_EXPECT_FALSE( decode( lateSizeUpdate, "82 20", listHeader ) ); // 항목(:method GET) 뒤의 표 크기 갱신 — 블록 머리에만 온다(RFC 7541 4.2)
    sw::HPACKDecoder leadingSizeUpdate;
    SW_EXPECT_TRUE( decode( leadingSizeUpdate, "20 82", listHeader ) ); // 머리의 갱신은 받는다

    sw::HPACKDecoder truncated;
    SW_EXPECT_FALSE( decode( truncated, "4088 25a8 49e9", listHeader ) ); // 이름 길이 8 인데 4 바이트뿐

    sw::HPACKDecoder badPadding;
    SW_EXPECT_FALSE( decode( badPadding, "4081 00 8125", listHeader ) ); // 패딩이 1 이 아닌 허프만 이름
}

SW_TEST_FILE_END()
