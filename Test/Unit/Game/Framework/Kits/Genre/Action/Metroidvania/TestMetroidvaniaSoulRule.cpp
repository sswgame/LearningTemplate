#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaSoulRule.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"

SW_TEST_FILE_BEGIN( TestMetroidvaniaSoulRule )

using namespace sw;

SW_TEST_CASE( MetroidvaniaSoulRuleTest, HitsFillUpToTheCap )
{
    SW_EXPECT_EQUAL( 17, MetroidvaniaSoulRule::gain( 0, 17, 99 ) );
    SW_EXPECT_EQUAL( 99, MetroidvaniaSoulRule::gain( 90, 17, 99 ) );
    SW_EXPECT_EQUAL( 40, MetroidvaniaSoulRule::gain( 40, -5, 99 ) );
}

SW_TEST_CASE( MetroidvaniaSoulRuleTest, FocusNeedsSoulAndAnUnbrokenHold )
{
    const Duration step   = Duration::fromMilliseconds( 500 );
    const Duration needed = Duration::fromMilliseconds( 900 );
    int32          soul   = 70;
    Duration       focused{};
    SW_EXPECT_FALSE( MetroidvaniaSoulRule::advanceFocus( soul, focused, true, step, 33, needed ) );
    SW_EXPECT_FALSE( MetroidvaniaSoulRule::advanceFocus( soul, focused, false, step, 33, needed ) ); // 놓으면 처음부터
    SW_EXPECT_FALSE( MetroidvaniaSoulRule::advanceFocus( soul, focused, true, step, 33, needed ) );
    SW_EXPECT_TRUE( MetroidvaniaSoulRule::advanceFocus( soul, focused, true, step, 33, needed ) );
    SW_EXPECT_EQUAL( 37, soul );
    SW_EXPECT_FALSE( MetroidvaniaSoulRule::advanceFocus( soul, focused, true, step, 33, needed ) );
    SW_EXPECT_TRUE( MetroidvaniaSoulRule::advanceFocus( soul, focused, true, step, 33, needed ) );
    SW_EXPECT_EQUAL( 4, soul );
    SW_EXPECT_FALSE( MetroidvaniaSoulRule::advanceFocus( soul, focused, true, needed, 33, needed ) ); // 모자라면 차지 않는다
    SW_EXPECT_EQUAL( 4, soul );
}

SW_TEST_FILE_END()
