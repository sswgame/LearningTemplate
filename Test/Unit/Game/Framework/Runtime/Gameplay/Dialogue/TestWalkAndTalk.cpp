#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Dialogue/WalkAndTalkComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestWalkAndTalk )

SW_TEST_CASE( WalkAndTalkTest, WalksToTheEndAndWaitsForAFarListener )
{
    SW_EXPECT_EQ( sw::WalkAndTalkComponent::computeNextDistance( 1.0f, 2.0f, 0.5f, 1.0f, 4.0f, 10.0f ), 2.0f );
    SW_EXPECT_EQ( sw::WalkAndTalkComponent::computeNextDistance( 1.0f, 2.0f, 0.5f, 6.0f, 4.0f, 10.0f ), 1.0f );
    SW_EXPECT_EQ( sw::WalkAndTalkComponent::computeNextDistance( 1.0f, 2.0f, 0.5f, 6.0f, 0.0f, 10.0f ), 2.0f );
    SW_EXPECT_EQ( sw::WalkAndTalkComponent::computeNextDistance( 9.5f, 2.0f, 0.5f, 1.0f, 4.0f, 10.0f ), 10.0f );
}

SW_TEST_FILE_END()
