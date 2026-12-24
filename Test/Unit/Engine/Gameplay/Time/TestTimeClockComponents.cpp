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

SW_TEST_FILE_END()
