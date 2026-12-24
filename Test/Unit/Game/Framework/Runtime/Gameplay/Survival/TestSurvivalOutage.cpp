#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/Movement/MovementConstraint.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedsComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/Component/LockpickComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/Component/UtilityGridComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/Component/VisionConeComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestSurvivalOutage )

using namespace sw;

SW_TEST_CASE( SurvivalOutageTest, LockOpensAfterSearchingAndBreaksAPickOnTheFourthFailure )
{
    LockpickState state;
    int32         attempts = 0;
    int32         broken   = 0;
    while ( state._bOpen == SW_FALSE && attempts < 32 )
    {
        ++attempts;
        if ( state.attempt( -20.0f, 8.0f, 4 ) )
            ++broken;
    }
    SW_EXPECT_EQUAL( 5, attempts );
    SW_EXPECT_EQUAL( 1, broken );
}

SW_TEST_CASE( SurvivalOutageTest, LockSearchReachesEverySweetAngle )
{
    for ( int32 sweet = -90; sweet <= 90; sweet += 5 )
    {
        LockpickState state;
        for ( int32 attempt = 0; attempt < 64 && state._bOpen == SW_FALSE; ++attempt )
        {
            (void)state.attempt( static_cast<float32>( sweet ), 8.0f, 4 );
        }
        SW_EXPECT_TRUE( state._bOpen == SW_TRUE );
    }
}

SW_TEST_CASE( SurvivalOutageTest, ViewConeHidesBehindButNotNearby )
{
    const float3 eye{ 0.0f, 0.0f, 0.0f };
    const float3 forward{ 0.0f, 0.0f, 1.0f };
    SW_EXPECT_TRUE( VisionConeComponent::isVisible( eye, forward, float3{ 0.0f, 0.0f, 5.0f }, 25.0f, 70.0f, 1.0f ) );
    SW_EXPECT_TRUE( VisionConeComponent::isVisible( eye, forward, float3{ 0.0f, 0.0f, -0.8f }, 25.0f, 70.0f, 1.0f ) );
    SW_EXPECT_FALSE( VisionConeComponent::isVisible( eye, forward, float3{ 0.0f, 0.0f, -1.7f }, 25.0f, 70.0f, 1.0f ) );
    SW_EXPECT_FALSE( VisionConeComponent::isVisible( eye, forward, float3{ 5.0f, 0.0f, 0.0f }, 25.0f, 70.0f, 1.0f ) );
    SW_EXPECT_FALSE( VisionConeComponent::isVisible( eye, forward, float3{ 0.0f, 0.0f, 30.0f }, 25.0f, 70.0f, 1.0f ) );
}

SW_TEST_CASE( SurvivalOutageTest, UtilityShutoffDayIsSeededInsideItsRange )
{
    UtilityDef def;
    def._minDay       = 1;
    def._maxDay       = 30;
    const int32 first = UtilityGridComponent::computeShutoffDay( 11, 0, def );
    SW_EXPECT_TRUE( 1 <= first && first <= 30 );
    SW_EXPECT_EQUAL( first, UtilityGridComponent::computeShutoffDay( 11, 0, def ) );
}

/** @brief [SurvivalOutageTest] 기분 단계의 `moveSpeed` 수치가 이동 제약 창구를 지나 이동 컴포넌트에 닿습니다. */
SW_TEST_CASE( SurvivalOutageTest, DepressedMoodSlowsMovement )
{
    NeedCatalog needs;
    SW_REQUIRE_TRUE( needs.loadFromDetachedText( R"(<NeedCatalog><Need id="mood" max="100"><Stage id="depressed" from="0" to="0.2"><Modifier name="moveSpeed" value="0.85"/></Stage></Need></NeedCatalog>)", "NeedTest" ) );
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Survivor" ) );
    NeedsComponent*   pNeeds  = pObject->addComponent<NeedsComponent>();
    pNeeds->setCatalog( SharedAssetRef<NeedCatalog>::borrow( &needs ) );
    SW_EXPECT_NEAR( 1.0f, MovementConstraint::read( *pObject )._speedScale, 1.0e-3f );

    pNeeds->setNeedValue( hashed_string( "mood" ), 10.0f );
    SW_EXPECT_NEAR( 0.85f, MovementConstraint::read( *pObject )._speedScale, 1.0e-3f );
}

SW_TEST_FILE_END()
