/**
 * @file TestTimeClockComponents.cpp
 * @brief 객체 시계(`TimeClockComponent`)의 자식 상속 · 시간 정지와 되감기(`RewindComponent`)의 자리 복원.
 */
#include "pch.h"

#include "Engine/Gameplay/Time/RewindComponent.h"
#include "Engine/Gameplay/Time/TimeClockComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"
#include "Engine/World/Object/GameObject/Tick/TickRegistry.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Object/GameObject/TickModeMoverTestComponent.h"

SW_TEST_FILE_BEGIN( TestTimeClockComponents )

using namespace sw;

/** @brief [TimeClockComponentTest] 자식은 부모 배속을 물려받고, 시간 정지는 건 오브젝트만 비켜 갑니다. */
SW_TEST_CASE( TimeClockComponentTest, ChildInheritsScaleAndTimeStopExemptsTheCaster )
{
    GameObjectManager manager;
    GameObject*       pParent     = manager.createGameObject( hashed_string( "Parent" ) );
    GameObject*       pChild      = manager.createGameObject( hashed_string( "Child" ) );
    GameObject*       pHero       = manager.createGameObject( hashed_string( "Hero" ) );
    SceneComponent*   pParentRoot = pParent->addComponent<SceneComponent>();
    SceneComponent*   pChildRoot  = pChild->addComponent<SceneComponent>();
    SW_REQUIRE_TRUE( pChildRoot->attachToComponent( pParentRoot ) );
    TimeClockComponent* pSlow      = pParent->addComponent<TimeClockComponent>();
    TimeClockComponent* pHeroClock = pHero->addComponent<TimeClockComponent>();
    SW_EXPECT_TRUE( pSlow->setTimeScale( 0.25f ) );
    const GameSeconds frame{ 0.1f };
    manager.beginPlay();
    manager.update( frame );
    SW_EXPECT_NEAR( 0.25f, pChild->computeTimeScale(), 1.0e-6f );

    pHeroClock->setStopOthers( true );
    manager.update( frame );
    SW_EXPECT_EQUAL( 0.0f, pChild->computeTimeScale() );
    SW_EXPECT_NEAR( 1.0f, pHeroClock->getEffectiveScale(), 1.0e-6f );

    pHeroClock->setStopOthers( false );
    manager.update( frame );
    SW_EXPECT_NEAR( 0.25f, pChild->computeTimeScale(), 1.0e-6f );
}

/**
 * @brief [TimeClockComponentTest] 틱 항목에 담은 시계는 부모 시계 변경 · 떼기 · 다시 붙이기 · 상속으로 되돌리기 · 부모 루트 제거를 따라갑니다.
 *        일괄 길, 오브젝트 칸 길(일괄 끔), 선행 조건 스테이지가 같은 델타를 받습니다.
 */
SW_TEST_CASE( TimeClockComponentTest, TickReceivesTheCurrentClockAfterHierarchyChanges )
{
    for ( const bool bBatchPath : { true, false } )
    {
        GameObjectManager manager{ SceneEngineSubsystems::makeFromBoundEngine() };
        manager.getTickRegistry().setBatchPathEnabled( bBatchPath );
        GameObject*     pParent     = manager.createGameObject( hashed_string( "Parent" ) );
        GameObject*     pChild      = manager.createGameObject( hashed_string( "Child" ) );
        GameObject*     pStaged     = manager.createGameObject( hashed_string( "Staged" ) );
        SceneComponent* pParentRoot = pParent->addComponent<SceneComponent>();
        SceneComponent* pChildRoot  = pChild->addComponent<SceneComponent>();
        SceneComponent* pStagedRoot = pStaged->addComponent<SceneComponent>();
        SW_REQUIRE_TRUE( pChildRoot->attachToComponent( pParentRoot ) );
        SW_REQUIRE_TRUE( pStagedRoot->attachToComponent( pChildRoot ) ); // 손자 — 선행 조건을 가진 틱
        TickOrderBenchTestComponent* pChildTick  = pChild->addComponent<TickOrderBenchTestComponent>();
        TickOrderBenchTestComponent* pStagedTick = pStaged->addComponent<TickOrderBenchTestComponent>();
        manager.beginPlay();
        SW_REQUIRE_TRUE( pStagedTick->addTickPrerequisite( Component::kMainTickID, pChildTick->getTickHandle(), TickPrerequisiteKind::OrderOnly ) );

        const uint16 half = manager.getTimeClocks().addClock( SceneTimeClocks::kWorldClock );
        SW_REQUIRE_TRUE( manager.getTimeClocks().setScale( half, 0.5f ) );
        const auto expectDeltas = [&]( float32 childDelta, float32 stagedDelta )
        {
            const float32 childBefore  = pChildTick->_elapsed;
            const float32 stagedBefore = pStagedTick->_elapsed;
            manager.update( GameSeconds{ 0.1f } );
            SW_EXPECT_NEAR( childDelta, pChildTick->_elapsed - childBefore, 1.0e-6f );
            SW_EXPECT_NEAR( stagedDelta, pStagedTick->_elapsed - stagedBefore, 1.0e-6f );
        };

        expectDeltas( 0.1f, 0.1f );
        pParent->setTimeClock( half );
        expectDeltas( 0.05f, 0.05f );
        pChildRoot->detachFromComponent();
        expectDeltas( 0.1f, 0.1f );
        SW_REQUIRE_TRUE( pChildRoot->attachToComponent( pParentRoot ) );
        expectDeltas( 0.05f, 0.05f );
        pParent->setTimeClock( SceneTimeClocks::kInheritClock );
        expectDeltas( 0.1f, 0.1f );
        pStaged->setTimeClock( half );
        expectDeltas( 0.1f, 0.05f );
        pStaged->setTimeClock( SceneTimeClocks::kInheritClock );
        pParent->setTimeClock( half );
        SW_REQUIRE_TRUE( pParent->removeComponent( pParentRoot ) ); // 자식이 떨어진다
        expectDeltas( 0.1f, 0.1f );
    }
}

/** @brief [RewindComponentTest] 배속이 음수면 기록한 자리를 거슬러 되살립니다. */
SW_TEST_CASE( RewindComponentTest, NegativeScaleRestoresRecordedPositions )
{
    GameObjectManager   manager;
    GameObject*         pObject = manager.createGameObject( hashed_string( "Crate" ) );
    SceneComponent*     pRoot   = pObject->addComponent<SceneComponent>();
    TimeClockComponent* pClock  = pObject->addComponent<TimeClockComponent>();
    pObject->addComponent<RewindComponent>();
    manager.beginPlay();
    for ( int32 index = 0; index < 10; ++index )
    {
        pRoot->setLocalPosition( float3{ static_cast<float32>( index ), 0.0f, 0.0f } );
        manager.update( GameSeconds{ 0.1f } );
    }
    SW_EXPECT_TRUE( pClock->setTimeScale( -1.0f ) );
    manager.update( GameSeconds{ 0.3f } ); // 0.1 초 간격 기록 셋쯤
    SW_EXPECT_NEAR( 6.0f, pRoot->getLocalPosition()._x, 1.001f );
}

SW_TEST_FILE_END()
