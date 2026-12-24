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
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Framework/TestCaseRegistration.h"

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

/** @brief [RewindComponentTest] `Wait` 규칙은 되감기지 않는 물체가 지난 자리를 차지하면 기록을 쓰지 않고 기다리고, 비키면 이어 되감습니다. */
SW_TEST_CASE( RewindComponentTest, WaitsWhileAnImmuneBodyOccupiesThePast )
{
    GameObjectManager  manager;
    PhysicsShapeDesc3D box;
    box._type        = PhysicsShapeType3D::Box;
    box._halfExtents = float3{ 0.4f, 0.4f, 0.4f };

    GameObject*         pCrate  = manager.createGameObject( hashed_string( "Crate" ) );
    RigidBodyComponent* pBody   = pCrate->addComponent<RigidBodyComponent>();
    TimeClockComponent* pClock  = pCrate->addComponent<TimeClockComponent>();
    RewindComponent*    pRewind = pCrate->addComponent<RewindComponent>();
    pBody->setShape( box );
    pBody->setBodyType( PhysicsBodyType::Kinematic );
    pRewind->setBlockRule( RewindBlockRule::Wait );

    GameObject*         pWall     = manager.createGameObject( hashed_string( "Wall" ) );
    RigidBodyComponent* pWallBody = pWall->addComponent<RigidBodyComponent>();
    pWallBody->setShape( box );
    pWallBody->setBodyType( PhysicsBodyType::Kinematic );
    pWallBody->setLocalPosition( float3{ 0.0f, 10.0f, 0.0f } );

    manager.beginPlay();
    for ( int32 index = 0; index < 10; ++index )
    {
        pBody->setLocalPosition( float3{ static_cast<float32>( index ), 0.0f, 0.0f } );
        manager.update( GameSeconds{ 0.1f } );
    }
    pWallBody->setLocalPosition( float3{ 5.0f, 0.0f, 0.0f } );
    manager.update( GameSeconds{ 0.1f } );
    SW_EXPECT_TRUE( pClock->setTimeScale( -1.0f ) );
    for ( int32 index = 0; index < 10; ++index )
    {
        manager.update( GameSeconds{ 0.1f } );
    }
    SW_EXPECT_TRUE( pBody->getLocalPosition()._x > 5.5f ); // 벽(x = 5) 앞에서 멈춘다

    pWallBody->setLocalPosition( float3{ 0.0f, 10.0f, 0.0f } );
    for ( int32 index = 0; index < 5; ++index )
    {
        manager.update( GameSeconds{ 0.1f } );
    }
    SW_EXPECT_TRUE( pBody->getLocalPosition()._x < 5.0f );
}

/** @brief [RewindComponentTest] 예산을 다 쓰면 더 되감지 않습니다. */
SW_TEST_CASE( RewindComponentTest, BudgetLimitsHowFarItRewinds )
{
    GameObjectManager   manager;
    GameObject*         pObject = manager.createGameObject( hashed_string( "Crate" ) );
    SceneComponent*     pRoot   = pObject->addComponent<SceneComponent>();
    TimeClockComponent* pClock  = pObject->addComponent<TimeClockComponent>();
    pObject->addComponent<RewindComponent>()->setRewindBudget( Duration::fromMilliseconds( 300 ) );
    manager.beginPlay();
    for ( int32 index = 0; index < 10; ++index )
    {
        pRoot->setLocalPosition( float3{ static_cast<float32>( index ), 0.0f, 0.0f } );
        manager.update( GameSeconds{ 0.1f } );
    }
    SW_EXPECT_TRUE( pClock->setTimeScale( -1.0f ) );
    for ( int32 index = 0; index < 8; ++index )
    {
        manager.update( GameSeconds{ 0.1f } );
    }
    SW_EXPECT_NEAR( 6.0f, pRoot->getLocalPosition()._x, 1.001f );
}

SW_TEST_FILE_END()
