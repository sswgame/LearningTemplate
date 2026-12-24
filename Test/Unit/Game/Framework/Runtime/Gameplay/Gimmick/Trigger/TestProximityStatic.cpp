#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/ProximityStaticComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestProximityStatic )

SW_TEST_CASE( ProximityStaticTest, StrengthRisesAsTheThreatComesNear )
{
    SW_EXPECT_EQUAL( 0.0f, sw::ProximityStaticComponent::computeStrength( 20.0f, 10.0f ) );
    SW_EXPECT_EQUAL( 0.5f, sw::ProximityStaticComponent::computeStrength( 5.0f, 10.0f ) );
    SW_EXPECT_EQUAL( 1.0f, sw::ProximityStaticComponent::computeStrength( 0.0f, 10.0f ) );
    SW_EXPECT_EQUAL( 0.0f, sw::ProximityStaticComponent::computeStrength( 0.0f, 0.0f ) );
}

SW_TEST_FILE_END()
