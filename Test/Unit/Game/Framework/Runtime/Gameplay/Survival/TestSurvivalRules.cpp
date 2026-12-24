#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Needs/NeedCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedSet.h"
#include "Game/Framework/Runtime/Gameplay/Survival/Component/ThreatComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"

SW_TEST_FILE_BEGIN( TestSurvivalRules )

using namespace sw;

constexpr float32 kSurvivalTolerance = 1.0e-3f;

constexpr const utf8* kWoundXML = R"(<NeedCatalog>
  <Need id="wound" max="100" rate="-2" progressOnceHurt="true"/>
  <Action id="bitten"><Change need="wound" amount="-30"/></Action>
  <Action id="bandage"><Change need="wound" amount="100"/></Action>
</NeedCatalog>)";

SW_TEST_CASE( SurvivalRulesTest, WoundProgressesOnlyOnceHurt )
{
    NeedCatalog catalog{};
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kWoundXML, "WoundTest" ) );
    NeedSet needs{};
    needs.reset( catalog );
    const NeedEnvironment environment{};
    const hashed_string   wound( "wound" );

    needs.advance( catalog, 5.0f, environment );
    SW_EXPECT_NEAR( 100.0f, needs.getValue( wound ), kSurvivalTolerance );
    SW_REQUIRE_TRUE( needs.applyAction( catalog, hashed_string( "bitten" ) ) );
    needs.advance( catalog, 5.0f, environment );
    SW_EXPECT_NEAR( 60.0f, needs.getValue( wound ), kSurvivalTolerance );
    SW_REQUIRE_TRUE( needs.applyAction( catalog, hashed_string( "bandage" ) ) );
    needs.advance( catalog, 5.0f, environment );
    SW_EXPECT_NEAR( 100.0f, needs.getValue( wound ), kSurvivalTolerance );
}

SW_TEST_CASE( SurvivalRulesTest, WatcherFacesOnlyWhatIsInsideTheCone )
{
    const float3  watcher{ 0.0f, 0.0f, 0.0f };
    const float3  forward{ 0.0f, 0.0f, 1.0f };
    const Radians half = Radians::fromDegrees( 45.0f );
    SW_EXPECT_TRUE( ThreatComponent::isFacing( watcher, forward, float3{ 2.0f, 5.0f, 8.0f }, half ) );
    SW_EXPECT_FALSE( ThreatComponent::isFacing( watcher, forward, float3{ 8.0f, 0.0f, 2.0f }, half ) );
    SW_EXPECT_FALSE( ThreatComponent::isFacing( watcher, forward, float3{ 0.0f, 0.0f, -4.0f }, half ) );
    SW_EXPECT_FALSE( ThreatComponent::isFacing( watcher, forward, watcher, half ) );
}

SW_TEST_FILE_END()
