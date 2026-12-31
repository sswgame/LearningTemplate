#include "pch.h"

#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/World/Environment/Sky/SkyComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestDeferredRegistration )

// 등록 미루기 — 씬을 짓는 배치(`Scene::instantiate`)는 등록(`onRegister`)을 배치 끝으로, 비동기 로드는 씬을 받는 게임 스레드로 미룬다.
// 하늘 컴포넌트는 `onRegister` 에서 타입별 레지스트리에 들어가므로 `tryGetSky` 로 등록 여부를 본다.

using namespace sw;

/**
 * @brief [DeferredRegistrationTest] 나눠 부르면 한도만큼만 붙은 순서로 등록되고, 끝나면 미루기가 풀려 다음 컴포넌트는 바로 등록된다. 남은 것은 `endDeferredRegistration` 이 끝낼 수도 있다
 */
SW_TEST_CASE( DeferredRegistrationTest, PollRegistersUpToTheBudgetInOrder )
{
    GameObjectManager manager;
    manager.beginDeferredRegistration();
    SkyComponent* arrSky[3]{};
    for ( SkyComponent*& pSky : arrSky )
    {
        GameObject* pObject = manager.createGameObject( hashed_string( "Sky" ) );
        SW_REQUIRE_NOT_NULL( pObject );
        pSky = pObject->addComponent<SkyComponent>();
        SW_REQUIRE_NOT_NULL( pSky );
    }
    SW_EXPECT_FALSE( manager.processDeferredRegistration( FrameCountLimit::fromCount( 2 ), FrameTimeBudget{} ) );
    SW_EXPECT_TRUE( arrSky[0]->isRegistered() );
    SW_EXPECT_TRUE( arrSky[1]->isRegistered() );
    SW_EXPECT_FALSE( arrSky[2]->isRegistered() );

    // 한도를 다 쓰지 않으면 끝난다 — 미루기가 풀려 새 컴포넌트는 바로 등록된다.
    SW_EXPECT_TRUE( manager.processDeferredRegistration( FrameCountLimit::fromCount( 100 ), FrameTimeBudget{} ) );
    SW_EXPECT_TRUE( arrSky[2]->isRegistered() );
    GameObject* pLate = manager.createGameObject( hashed_string( "Late" ) );
    SW_REQUIRE_NOT_NULL( pLate );
    SkyComponent* pLateSky = pLate->addComponent<SkyComponent>();
    SW_REQUIRE_NOT_NULL( pLateSky );
    SW_EXPECT_TRUE( pLateSky->isRegistered() );

    // 나누다 만 묶음은 바깥 짝이 모두 끝낸다(비동기 결과를 그대로 받는 길).
    manager.beginDeferredRegistration();
    GameObject* pFirst = manager.createGameObject( hashed_string( "First" ) );
    GameObject* pNext  = manager.createGameObject( hashed_string( "Next" ) );
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_REQUIRE_NOT_NULL( pNext );
    SkyComponent* pFirstSky = pFirst->addComponent<SkyComponent>();
    SkyComponent* pNextSky  = pNext->addComponent<SkyComponent>();
    SW_REQUIRE_NOT_NULL( pFirstSky );
    SW_REQUIRE_NOT_NULL( pNextSky );
    SW_EXPECT_FALSE( manager.processDeferredRegistration( FrameCountLimit::fromCount( 1 ), FrameTimeBudget{} ) );
    SW_EXPECT_FALSE( pNextSky->isRegistered() );
    manager.endDeferredRegistration();
    SW_EXPECT_TRUE( pNextSky->isRegistered() );
}

/**
 * @brief [DeferredRegistrationTest] 시간 예산이 닳았으면 개수 한도가 남아도 부를 때마다 하나씩만 등록한다 — 닳은 예산으로 불러도 멈춰 있지 않는다
 */
SW_TEST_CASE( DeferredRegistrationTest, ExhaustedBudgetStillRegistersOnePerCall )
{
    GameObjectManager manager;
    manager.beginDeferredRegistration();
    SkyComponent* arrSky[2]{};
    for ( SkyComponent*& pSky : arrSky )
    {
        GameObject* pObject = manager.createGameObject( hashed_string( "Sky" ) );
        SW_REQUIRE_NOT_NULL( pObject );
        pSky = pObject->addComponent<SkyComponent>();
        SW_REQUIRE_NOT_NULL( pSky );
    }
    FrameTimeBudget spent = FrameTimeBudget::fromDuration( Duration::fromNanoseconds( 1 ) );
    spent.start();
    spent.stop(); // 시계 해상도와 상관없이 1 ns 를 쓴 것으로 센다 — 이미 닳았다
    SW_REQUIRE_TRUE( spent.isExhausted() );
    SW_EXPECT_FALSE( manager.processDeferredRegistration( FrameCountLimit::fromCount( 100 ), spent ) );
    SW_EXPECT_TRUE( arrSky[0]->isRegistered() );
    SW_EXPECT_FALSE( arrSky[1]->isRegistered() );
    SW_EXPECT_TRUE( manager.processDeferredRegistration( FrameCountLimit::fromCount( 100 ), spent ) );
    SW_EXPECT_TRUE( arrSky[1]->isRegistered() );
}

/**
 * @brief [DeferredRegistrationTest] 미루는 동안 붙은 컴포넌트는 등록되지 않고, 바깥 짝이 끝날 때 등록된다(중첩은 바깥 짝까지 쥔다)
 */
SW_TEST_CASE( DeferredRegistrationTest, RegistersWhenOutermostDeferralEnds )
{
    GameObjectManager manager;
    SkyGradient       gradient;
    manager.beginDeferredRegistration();
    manager.beginDeferredRegistration();
    GameObject*   pObject = manager.createGameObject( hashed_string( "Sky" ) );
    SkyComponent* pSky    = pObject != nullptr ? pObject->addComponent<SkyComponent>() : nullptr;
    SW_REQUIRE_NOT_NULL( pSky );
    SW_EXPECT_FALSE( pSky->isRegistered() );
    SW_EXPECT_FALSE( SkyComponent::tryGetSky( manager, gradient ) );

    manager.endDeferredRegistration();
    SW_EXPECT_FALSE( pSky->isRegistered() );
    manager.endDeferredRegistration();
    SW_EXPECT_TRUE( pSky->isRegistered() );
    SW_EXPECT_TRUE( SkyComponent::tryGetSky( manager, gradient ) );
}

/**
 * @brief [DeferredRegistrationTest] 미룬 등록을 받기 전에 해체된 컴포넌트는 등록도 해제도 불리지 않는다(버린 비동기 로드 씬)
 */
SW_TEST_CASE( DeferredRegistrationTest, DestroyedBeforeRegistrationSkipsBothCallbacks )
{
    GameObjectManager manager;
    SkyGradient       gradient;
    manager.beginDeferredRegistration();
    GameObject* pObject = manager.createGameObject( hashed_string( "Sky" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    SW_REQUIRE_NOT_NULL( pObject->addComponent<SkyComponent>() );
    manager.destroyGameObject( pObject );
    manager.endDeferredRegistration();
    SW_EXPECT_FALSE( SkyComponent::tryGetSky( manager, gradient ) );
}

SW_TEST_FILE_END()
