#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/ThreatProximityComponent.h"

#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @struct ThreatProximityComponentTestAccess @brief `ThreatProximityComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ThreatProximityComponentTestAccess
    {
        static float32 computeStrength( float32 distance, float32 range ) { return ThreatProximityComponent::computeStrength( distance, range ); }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestProximityStatic )

SW_TEST_CASE( ProximityStaticTest, StrengthRisesAsTheThreatComesNear )
{
    SW_EXPECT_EQUAL( 0.0f, sw::ThreatProximityComponentTestAccess::computeStrength( 20.0f, 10.0f ) );
    SW_EXPECT_EQUAL( 0.5f, sw::ThreatProximityComponentTestAccess::computeStrength( 5.0f, 10.0f ) );
    SW_EXPECT_EQUAL( 1.0f, sw::ThreatProximityComponentTestAccess::computeStrength( 0.0f, 10.0f ) );
    SW_EXPECT_EQUAL( 0.0f, sw::ThreatProximityComponentTestAccess::computeStrength( 0.0f, 0.0f ) );
}

SW_TEST_FILE_END()
