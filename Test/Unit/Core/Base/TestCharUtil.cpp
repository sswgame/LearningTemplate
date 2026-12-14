#include "pch.h"

#include "Core/Base/CharUtil.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestCharUtil )

using namespace sw;

SW_TEST_CASE( CharUtilTest, ParsesBothHexCasesAndRejectsOthers )
{
    uint32 value = 0;
    SW_EXPECT_TRUE( CharUtil::tryParseHexDigit( 'a', value ) );
    SW_EXPECT_EQUAL( 10u, value );
    SW_EXPECT_TRUE( CharUtil::tryParseHexDigit( 'F', value ) );
    SW_EXPECT_EQUAL( 15u, value );
    SW_EXPECT_FALSE( CharUtil::tryParseHexDigit( 'g', value ) );
}

SW_TEST_CASE( CharUtilTest, ParsesFixedWidthHexText )
{
    uint64 value = 0;
    SW_EXPECT_TRUE( CharUtil::tryParseHexFixed( "00ff", value ) );
    SW_EXPECT_EQUAL( uint64{ 0xFF }, value );
    SW_EXPECT_FALSE( CharUtil::tryParseHexFixed( "", value ) );
}

SW_TEST_FILE_END()
