#include "pch.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/Movement/MovementConstraint.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/ClueSenseComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedsComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/BarricadeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/CombatBuildComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/LockpickComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/UtilityGridComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/VisionConeComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Asset/Cache/SharedAssetRefTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestSurvivalOutage )

using namespace sw;

namespace
{
    /** @struct NeedsComponentTestAccess @brief `NeedsComponent` 의 비공개 값을 테스트에 엽니다. */
    struct NeedsComponentTestAccess
    {
        static constexpr const utf8* kApplyBodyChannels = "applyBodyChannels";
        static constexpr const utf8* kNeedsField        = "_needs";
        static constexpr const utf8* kFindUsableCatalog = "findUsableCatalog";

        [[nodiscard]] static bool setNeedRatio( NeedsComponent& self, const hashed_string& needID, float32 ratio )
        {
            const NeedCatalog* pCatalog = test::ReflectedMethod<const NeedCatalog*()>::call( self, kFindUsableCatalog );
            const NeedDef*     pDef     = pCatalog != nullptr ? pCatalog->findNeed( needID ) : nullptr;
            if ( pDef == nullptr )
                return false;
            test::ReflectedFieldRead::edit<NeedSet>( self, kNeedsField ).setValue( *pCatalog, needID, pDef->_max * ratio );
            test::ReflectedMethod<void( const NeedCatalog&, TickContext* )>::call( self, kApplyBodyChannels, *pCatalog, nullptr );
            return true;
        }
    };

    /** @struct UtilityGridComponentTestAccess @brief `UtilityGridComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct UtilityGridComponentTestAccess
    {
        static constexpr const utf8* kComputeShutoffDay = "computeShutoffDay";

        static int32 computeShutoffDay( uint32 seed, uint32 index, const UtilityDef& def ) { return test::ReflectedMethod<int32( uint32, uint32, const UtilityDef& )>::callStatic<UtilityGridComponent>( kComputeShutoffDay, seed, index, def ); }
    };

    /** @struct CombatBuildComponentTestAccess @brief `CombatBuildComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CombatBuildComponentTestAccess
    {
        static constexpr const utf8* kBuildNearest = "buildNearest";

        static bool buildNearest( CombatBuildComponent& self, GameObjectManager& manager ) { return test::ReflectedMethod<bool( GameObjectManager& )>::call( self, kBuildNearest, manager ); }

        static constexpr const utf8* kBuildCountField = "_buildCount";

        static int32 getBuildCount( const CombatBuildComponent& self ) { return test::ReflectedFieldRead::read<int32>( self, kBuildCountField ); }
    };

    /** @struct ClueSenseComponentTestAccess @brief `ClueSenseComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ClueSenseComponentTestAccess
    {
        static constexpr const utf8* kSetSenseActive = "setSenseActive";

        static void setSenseActive( ClueSenseComponent& self, GameObjectManager& manager, bool bActive ) { test::ReflectedMethod<void( GameObjectManager&, bool )>::call( self, kSetSenseActive, manager, bActive ); }

        static constexpr const utf8* kMarkedField = "_listMarked";

        static int32 getMarkedCount( const ClueSenseComponent& self ) { return static_cast<int32>( test::ReflectedFieldRead::readReference<vector<TComponentHandle<InteractableComponent>>>( self, kMarkedField ).size() ); }
    };

    /** @struct InteractableComponentTestAccess @brief `InteractableComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct InteractableComponentTestAccess
    {
        static constexpr const utf8* kGetHighlightRequest = "getHighlightRequest";

        static InstanceHighlightStyle getHighlightRequest( const InteractableComponent& self ) { return test::ReflectedMethod<InstanceHighlightStyle()>::call( self, kGetHighlightRequest ); }
    };
} // namespace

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
    const int32 first = UtilityGridComponentTestAccess::computeShutoffDay( 11, 0, def );
    SW_EXPECT_TRUE( 1 <= first && first <= 30 );
    SW_EXPECT_EQUAL( first, UtilityGridComponentTestAccess::computeShutoffDay( 11, 0, def ) );
}

/** @brief [SurvivalOutageTest] 기분 단계의 `moveSpeed` 수치가 이동 제약 창구를 지나 이동 컴포넌트에 닿습니다. */
SW_TEST_CASE( SurvivalOutageTest, DepressedMoodSlowsMovement )
{
    NeedCatalog needs;
    SW_REQUIRE_TRUE( needs.loadFromDetachedText( R"(<NeedCatalog><Need id="mood" max="100"><Stage id="depressed" from="0" to="0.2"><Modifier name="moveSpeed" value="0.85"/></Stage></Need></NeedCatalog>)", "NeedTest" ) );
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Survivor" ) );
    NeedsComponent*   pNeeds  = pObject->addComponent<NeedsComponent>();
    pNeeds->setCatalog( SharedAssetRefTestAccess::borrow( &needs ) );
    SW_EXPECT_NEAR( 1.0f, MovementConstraint::read( *pObject )._speedScale, 1.0e-3f );

    SW_REQUIRE_TRUE( NeedsComponentTestAccess::setNeedRatio( *pNeeds, hashed_string( "mood" ), 0.1f ) );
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

    SW_EXPECT_TRUE( CombatBuildComponentTestAccess::buildNearest( *pBuild, manager ) );
    SW_EXPECT_TRUE( pBarricade->isStanding() );
    SW_EXPECT_FALSE( CombatBuildComponentTestAccess::buildNearest( *pBuild, manager ) );
    SW_EXPECT_EQUAL( 1, CombatBuildComponentTestAccess::getBuildCount( *pBuild ) );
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

    ClueSenseComponentTestAccess::setSenseActive( *pSense, manager, true );
    SW_EXPECT_EQUAL( 1, ClueSenseComponentTestAccess::getMarkedCount( *pSense ) );
    // 고른 대상의 요청이 켜졌다 꺼져도 감각의 강조는 남는다
    pInteractable->setHighlightRequested( InteractionHighlightSource::Focus, true );
    pInteractable->setHighlightRequested( InteractionHighlightSource::Focus, false );
    SW_EXPECT_TRUE( InteractableComponentTestAccess::getHighlightRequest( *pInteractable ) == InstanceHighlightStyle::Outline );
    ClueSenseComponentTestAccess::setSenseActive( *pSense, manager, false );
    SW_EXPECT_EQUAL( 0, ClueSenseComponentTestAccess::getMarkedCount( *pSense ) );
    SW_EXPECT_TRUE( InteractableComponentTestAccess::getHighlightRequest( *pInteractable ) == InstanceHighlightStyle::None );
}

SW_TEST_FILE_END()
