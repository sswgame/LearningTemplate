#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Dialogue/WalkAndTalkComponent.h"

#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @struct WalkAndTalkComponentTestAccess @brief `WalkAndTalkComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct WalkAndTalkComponentTestAccess
    {
        static float32 computeNextDistance( float32 distance, float32 speed, float32 stepSeconds, float32 listenerDistance, float32 waitDistance, float32 length ) { return WalkAndTalkComponent::computeNextDistance( distance, speed, stepSeconds, listenerDistance, waitDistance, length ); }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestWalkAndTalk )

SW_TEST_CASE( WalkAndTalkTest, WalksToTheEndAndWaitsForAFarListener )
{
    SW_EXPECT_EQUAL( 2.0f, sw::WalkAndTalkComponentTestAccess::computeNextDistance( 1.0f, 2.0f, 0.5f, 1.0f, 4.0f, 10.0f ) );
    SW_EXPECT_EQUAL( 1.0f, sw::WalkAndTalkComponentTestAccess::computeNextDistance( 1.0f, 2.0f, 0.5f, 6.0f, 4.0f, 10.0f ) );
    SW_EXPECT_EQUAL( 2.0f, sw::WalkAndTalkComponentTestAccess::computeNextDistance( 1.0f, 2.0f, 0.5f, 6.0f, 0.0f, 10.0f ) );
    SW_EXPECT_EQUAL( 10.0f, sw::WalkAndTalkComponentTestAccess::computeNextDistance( 9.5f, 2.0f, 0.5f, 1.0f, 4.0f, 10.0f ) );
}

SW_TEST_FILE_END()
