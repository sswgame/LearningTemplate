#include "pch.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/Movement/MovementConstraint.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/ClueSenseComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedsComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/Component/BarricadeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/Component/CombatBuildComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/Component/LockpickComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/Component/UtilityGridComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/Component/VisionConeComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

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
        if ( state.attempt( Radians::fromDegrees( -20.0f ), Radians::fromDegrees( 8.0f ), 4 ) )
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
            (void)state.attempt( Radians::fromDegrees( static_cast<float32>( sweet ) ), Radians::fromDegrees( 8.0f ), 4 );
        }
        SW_EXPECT_TRUE( state._bOpen == SW_TRUE );
    }
}

SW_TEST_CASE( SurvivalOutageTest, ViewConeHidesBehindButNotNearby )
{
    const float3 eye{ 0.0f, 0.0f, 0.0f };
    const float3 forward{ 0.0f, 0.0f, 1.0f };
    SW_EXPECT_TRUE( VisionConeComponent::isVisible( eye, forward, float3{ 0.0f, 0.0f, 5.0f }, 25.0f, Radians::fromDegrees( 70.0f ), 1.0f ) );
    SW_EXPECT_TRUE( VisionConeComponent::isVisible( eye, forward, float3{ 0.0f, 0.0f, -0.8f }, 25.0f, Radians::fromDegrees( 70.0f ), 1.0f ) );
    SW_EXPECT_FALSE( VisionConeComponent::isVisible( eye, forward, float3{ 0.0f, 0.0f, -1.7f }, 25.0f, Radians::fromDegrees( 70.0f ), 1.0f ) );
    SW_EXPECT_FALSE( VisionConeComponent::isVisible( eye, forward, float3{ 5.0f, 0.0f, 0.0f }, 25.0f, Radians::fromDegrees( 70.0f ), 1.0f ) );
    SW_EXPECT_FALSE( VisionConeComponent::isVisible( eye, forward, float3{ 0.0f, 0.0f, 30.0f }, 25.0f, Radians::fromDegrees( 70.0f ), 1.0f ) );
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

    SW_REQUIRE_TRUE( pNeeds->setNeedRatio( hashed_string( "mood" ), 0.1f ) );
    SW_EXPECT_NEAR( 0.85f, MovementConstraint::read( *pObject )._speedScale, 1.0e-3f );
}

/** @brief [SurvivalOutageTest] 전투 건설은 닿는 빈 자리를 바로 세우고, 할 일이 없으면 아무것도 하지 않습니다. */
SW_TEST_CASE( SurvivalOutageTest, CombatBuildRaisesTheNearestSiteOnce )
{
    GameObjectManager manager;
    GameObject*       pWorker = manager.createGameObject( hashed_string( "Worker" ) );
    (void)pWorker->addComponent<SceneComponent>();
    CombatBuildComponent* pBuild = pWorker->addComponent<CombatBuildComponent>();
    GameObject*           pWall  = manager.createGameObject( hashed_string( "Wall" ) );
    (void)pWall->addComponent<SceneComponent>();
    BarricadeComponent* pBarricade = pWall->addComponent<BarricadeComponent>();
    test::ReflectedFieldRead::write( *pBarricade, "_bStartsAsSite", uint8{ SW_TRUE } );

    SW_EXPECT_TRUE( pBuild->buildNearest( manager ) );
    SW_EXPECT_TRUE( pBarricade->isStanding() );
    SW_EXPECT_FALSE( pBuild->buildNearest( manager ) );
    SW_EXPECT_EQUAL( 1, pBuild->getBuildCount() );
}

/** @brief [SurvivalOutageTest] 단서 감각은 반경 안의 대상만 잡고 끄면 모두 놓습니다. */
SW_TEST_CASE( SurvivalOutageTest, ClueSenseMarksOnlyWhatIsNear )
{
    GameObjectManager manager;
    GameObject*       pSeeker = manager.createGameObject( hashed_string( "Seeker" ) );
    (void)pSeeker->addComponent<SceneComponent>();
    ClueSenseComponent* pSense = pSeeker->addComponent<ClueSenseComponent>();
    GameObject*         pClue  = manager.createGameObject( hashed_string( "Clue" ) );
    (void)pClue->addComponent<SceneComponent>();
    InteractableComponent* pInteractable = pClue->addComponent<InteractableComponent>();
    pInteractable->setDefinition( InteractionDef{} );

    pSense->setSenseActive( manager, true );
    SW_EXPECT_EQUAL( 1, pSense->getMarkedCount() );
    // 고른 대상의 요청이 켜졌다 꺼져도 감각의 강조는 남는다
    pInteractable->setHighlightRequested( InteractionHighlightSource::Focus, true );
    pInteractable->setHighlightRequested( InteractionHighlightSource::Focus, false );
    SW_EXPECT_TRUE( pInteractable->getHighlightRequest() == InstanceHighlightStyle::Outline );
    pSense->setSenseActive( manager, false );
    SW_EXPECT_EQUAL( 0, pSense->getMarkedCount() );
    SW_EXPECT_TRUE( pInteractable->getHighlightRequest() == InstanceHighlightStyle::None );
}

SW_TEST_FILE_END()
