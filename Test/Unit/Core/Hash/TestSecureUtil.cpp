#include "pch.h"

#include "Core/Hash/SecureUtil.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestSecureUtil )

/**
 * @brief [SecureUtilTest] SipHash-2-4 가 참고 구현의 테스트 벡터와 같다(키 00..0f, 입력 00..0e · 빈 입력 · 8 바이트 경계)
 */
SW_TEST_CASE( SecureUtilTest, SipHashMatchesReferenceVectors )
{
    const sw::SipHashKey key{ 0x0706050403020100ull, 0x0F0E0D0C0B0A0908ull };
    uint8                inputs[16]{};
    for ( uint8 index = 0; index < 16; ++index )
    {
        inputs[index] = index;
    }
    SW_EXPECT_EQUAL( uint64{ 0x726FDB47DD0E0E31ull }, sw::SecureUtil::sipHash24( key, inputs, 0 ) );
    SW_EXPECT_EQUAL( uint64{ 0x93F5F5799A932462ull }, sw::SecureUtil::sipHash24( key, inputs, 8 ) );
    SW_EXPECT_EQUAL( uint64{ 0xA129CA6149BE45E5ull }, sw::SecureUtil::sipHash24( key, inputs, 15 ) );
}

/**
 * @brief [SecureUtilTest] 상수 시간 비교: 같은 바이트는 참, 한 바이트라도 다르거나 길이가 다르면 거짓
 */
SW_TEST_CASE( SecureUtilTest, ConstantTimeEqualityMatchesPlainEquality )
{
    const uint8 leftArray[4]  = { 1, 2, 3, 4 };
    const uint8 rightArray[4] = { 1, 2, 3, 5 };
    SW_EXPECT_TRUE( sw::SecureUtil::equalsConstantTime( leftArray, leftArray, 4 ) );
    SW_EXPECT_FALSE( sw::SecureUtil::equalsConstantTime( leftArray, rightArray, 4 ) );
    SW_EXPECT_TRUE( sw::SecureUtil::equalsConstantTime( leftArray, rightArray, 3 ) );
    SW_EXPECT_TRUE( sw::SecureUtil::equalsConstantTime( sw::string_view( "token" ), sw::string_view( "token" ) ) );
    SW_EXPECT_FALSE( sw::SecureUtil::equalsConstantTime( sw::string_view( "token" ), sw::string_view( "tokem" ) ) );
    SW_EXPECT_FALSE( sw::SecureUtil::equalsConstantTime( sw::string_view( "token" ), sw::string_view( "token2" ) ) );
}

SW_TEST_FILE_END()
