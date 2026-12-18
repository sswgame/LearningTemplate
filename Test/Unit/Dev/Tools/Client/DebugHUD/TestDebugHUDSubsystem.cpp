// DebugHUDCornerTest — `hud corner` 인자는 설정 선택지 이름(대소문자 무시)이나 숫자 0..3 이다(nogpu).
#include "pch.h"

#include "Dev/Tools/Client/DebugHUD/DebugHUDSubsystem.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestDebugHUDSubsystem )

using namespace sw;

/** @brief [DebugHUDCornerTest] 소문자로 적은 선택지 이름도 모서리로 읽는다 */
SW_TEST_CASE( DebugHUDCornerTest, CornerNameIgnoresCase )
{
    UICorner corner = UICorner::TopLeft;
    SW_REQUIRE_TRUE( DebugHUDSubsystem::tryParseCorner( "topright", corner ) );
    SW_EXPECT_TRUE( corner == UICorner::TopRight );
    SW_REQUIRE_TRUE( DebugHUDSubsystem::tryParseCorner( "BOTTOMLEFT", corner ) );
    SW_EXPECT_TRUE( corner == UICorner::BottomLeft );
    SW_REQUIRE_TRUE( DebugHUDSubsystem::tryParseCorner( "3", corner ) );
    SW_EXPECT_TRUE( corner == UICorner::BottomRight );
}

/** @brief [DebugHUDCornerTest] 모르는 이름과 범위 밖 숫자는 거절하고 값을 그대로 둔다 */
SW_TEST_CASE( DebugHUDCornerTest, UnknownCornerIsRejected )
{
    UICorner corner = UICorner::TopRight;
    SW_EXPECT_FALSE( DebugHUDSubsystem::tryParseCorner( "middle", corner ) );
    SW_EXPECT_FALSE( DebugHUDSubsystem::tryParseCorner( "4", corner ) );
    SW_EXPECT_TRUE( corner == UICorner::TopRight );
}

SW_TEST_FILE_END()
