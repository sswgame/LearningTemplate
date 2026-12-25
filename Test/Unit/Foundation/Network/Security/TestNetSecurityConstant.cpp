// NetPublicKey — 설정에 적은 P-256 좌표 글(16 진 64 자리) 풀기와 거절.
#include "pch.h"

#include "Foundation/Network/Security/NetSecurityConstant.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestNetSecurityConstant )

using namespace sw;

/** @brief [NetPublicKeyTest] 좌표는 16 진 64 자리만 32 바이트로 풀고, 한 자리 모자라거나 남거나 16 진이 아닌 글자가 있으면 거절한다 */
SW_TEST_CASE( NetPublicKeyTest, P256CoordinateNeedsExactlySixtyFourHexDigits )
{
    string hex( 64, '0' );
    hex[1]  = '1'; // 첫 바이트 0x01
    hex[62] = 'f';
    hex[63] = 'e'; // 끝 바이트 0xfe
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( NetPublicKey::tryDecodeP256Coordinate( hex, bytes ) );
    SW_REQUIRE_EQUAL( static_cast<size_t>( NetPublicKey::kP256CoordinateSize ), bytes.size() );
    SW_EXPECT_EQUAL( static_cast<uint8>( 0x01 ), bytes[0] );
    SW_EXPECT_EQUAL( static_cast<uint8>( 0xFE ), bytes[31] );

    SW_EXPECT_FALSE( NetPublicKey::tryDecodeP256Coordinate( string( 63, '0' ), bytes ) );
    SW_EXPECT_FALSE( NetPublicKey::tryDecodeP256Coordinate( string( 65, '0' ), bytes ) );
    SW_EXPECT_FALSE( NetPublicKey::tryDecodeP256Coordinate( string( 66, '0' ), bytes ) ); // 짝수라 16 진 풀기만으로는 막히지 않는 길이
    SW_EXPECT_FALSE( NetPublicKey::tryDecodeP256Coordinate( "", bytes ) );
    hex[10] = 'g';
    SW_EXPECT_FALSE( NetPublicKey::tryDecodeP256Coordinate( hex, bytes ) );
}

SW_TEST_FILE_END()
