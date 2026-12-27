// HexUtil: 바이트 · 정수의 16진 쓰기(대소문자 · 자릿수 채움)와 읽기(대소문자 무관, 홀수 길이 · 16진 밖 글자 거절), 왕복.
#include "pch.h"

#include "Core/Encoding/HexUtil.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestHexUtil )

using namespace sw;

SW_TEST_CASE( HexUtilTest, EncodesBytesInOrderWithChosenCase )
{
    const uint8 byteArray[] = { 0x00, 0x0F, 0xA5, 0xFF };
    SW_EXPECT_EQUAL( string( "000fa5ff" ), HexUtil::encodeBytes( byteArray, sizeof( byteArray ) ) );
    SW_EXPECT_EQUAL( string( "000FA5FF" ), HexUtil::encodeBytes( byteArray, sizeof( byteArray ), HexCase::Upper ) );
    SW_EXPECT_EQUAL( string( "" ), HexUtil::encodeBytes( byteArray, 0 ) );

    string text( "id=" );
    HexUtil::appendBytes( text, byteArray + 2, 1 );
    SW_EXPECT_EQUAL( string( "id=a5" ), text );
}

SW_TEST_CASE( HexUtilTest, AppendsFixedWidthIntegers )
{
    string text;
    HexUtil::appendUint64( text, 0x2Aull );
    SW_EXPECT_EQUAL( string( "000000000000002a" ), text );
    text.clear();
    HexUtil::appendUint64( text, 0xBEEFull, 4, HexCase::Upper );
    SW_EXPECT_EQUAL( string( "BEEF" ), text );
    text.clear();
    HexUtil::appendUint64( text, 0x12345ull, 4 ); // 자릿수보다 큰 값은 아래 자리만 남는다
    SW_EXPECT_EQUAL( string( "2345" ), text );
}

SW_TEST_CASE( HexUtilTest, AppendsMinimalWidthIntegers )
{
    string text;
    HexUtil::appendUint64Minimal( text, 0ull );
    SW_EXPECT_EQUAL( string( "0" ), text );
    text.clear();
    HexUtil::appendUint64Minimal( text, 0x2Aull, 1, HexCase::Upper );
    SW_EXPECT_EQUAL( string( "2A" ), text );
    text.clear();
    HexUtil::appendUint64Minimal( text, 0x2Aull, 4, HexCase::Upper );
    SW_EXPECT_EQUAL( string( "002A" ), text );
    text.clear();
    HexUtil::appendUint64Minimal( text, 0x123456789ull );
    SW_EXPECT_EQUAL( string( "123456789" ), text );
}

SW_TEST_CASE( HexUtilTest, DecodesAnyCaseAndRejectsMalformedText )
{
    vector<uint8> byteList;
    SW_REQUIRE_TRUE( HexUtil::decodeBytes( "00fA5f", byteList ) );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 3 ), byteList.size() );
    SW_EXPECT_EQUAL( static_cast<uint8>( 0x00 ), byteList[0] );
    SW_EXPECT_EQUAL( static_cast<uint8>( 0xFA ), byteList[1] );
    SW_EXPECT_EQUAL( static_cast<uint8>( 0x5F ), byteList[2] );

    SW_EXPECT_FALSE( HexUtil::decodeBytes( "abc", byteList ) );
    SW_EXPECT_TRUE( byteList.empty() );
    SW_EXPECT_FALSE( HexUtil::decodeBytes( "0g", byteList ) );
    SW_EXPECT_TRUE( byteList.empty() );

    const uint8 byteArray[] = { 0x10, 0xC3, 0x7E };
    SW_REQUIRE_TRUE( HexUtil::decodeBytes( HexUtil::encodeBytes( byteArray, sizeof( byteArray ) ), byteList ) );
    SW_EXPECT_EQUAL( static_cast<size_t>( 3 ), byteList.size() );
    SW_EXPECT_EQUAL( static_cast<uint8>( 0xC3 ), byteList[1] );
}

SW_TEST_FILE_END()
