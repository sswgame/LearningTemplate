#include "pch.h"

#include "Game/Framework/Runtime/Character/Combat/FinisherRule.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestFinisherRule )

using namespace sw;

SW_TEST_CASE( FinisherRuleTest, OnlyStaggeredOrWeakEnemiesInReach )
{
    const FinisherRule rule{};
    SW_EXPECT_TRUE( rule.canFinish( 0.2f, false, 1.0f ) );
    SW_EXPECT_TRUE( rule.canFinish( 0.9f, true, 1.0f ) );
    SW_EXPECT_FALSE( rule.canFinish( 0.9f, false, 1.0f ) );
    SW_EXPECT_FALSE( rule.canFinish( 0.2f, false, 3.0f ) );
    SW_EXPECT_FALSE( rule.canFinish( 0.0f, true, 1.0f ) );
}

SW_TEST_FILE_END()
