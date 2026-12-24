#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/CollapseComponent.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;

SW_TEST_FILE_BEGIN( CollapseTest )

SW_TEST_CASE( CollapseTest, FrontCatchesUpOnlyWithAFarRunner )
{
    SW_EXPECT_TRUE( CollapseComponent::computeFrontSpeed( 3.0f, nullopt, 6.0f, 2.0f ) == 3.0f );
    SW_EXPECT_TRUE( CollapseComponent::computeFrontSpeed( 3.0f, optional<float32>{ 5.0f }, 6.0f, 2.0f ) == 3.0f );
    SW_EXPECT_TRUE( CollapseComponent::computeFrontSpeed( 3.0f, optional<float32>{ 7.0f }, 6.0f, 2.0f ) == 6.0f );
    SW_EXPECT_TRUE( CollapseComponent::computeFrontSpeed( 3.0f, optional<float32>{ 100.0f }, 0.0f, 2.0f ) == 3.0f );
}

SW_TEST_FILE_END()
