// TeleportTriggerTest — 들어온 것을 도착 오브젝트의 자리 · 방향으로 옮기고, 짝 포털은 도착해서 생긴 진입으로 되돌려 보내지 않는다(nogpu, 헤드리스).
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/SceneLinkComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Flow/WorldTransitionDef.h"
#include "Game/Framework/Runtime/Character/Movement/CharacterMovementComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/TeleportTriggerComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/PropertyTestUtil.h"

SW_TEST_FILE_BEGIN( TestTeleportTrigger )

using namespace sw;

namespace
{
    struct TeleportTriggerTestInternal
    {
        static TeleportTriggerComponent* addPortal( GameObjectManager& manager, const utf8* pName, const float3& position, float32 yaw )
        {
            GameObject*     pObject = manager.createGameObject( hashed_string( pName ) );
            SceneComponent* pScene  = pObject->addComponent<SceneComponent>();
            pScene->setLocalPosition( position );
            pScene->setLocalRotation( float3{ 0.0f, yaw, 0.0f } );
            return pObject->addComponent<TeleportTriggerComponent>();
        }

        static SceneLinkComponent* addLinkPortal( GameObjectManager& manager, const utf8* pName, const float3& position, float32 yaw )
        {
            GameObject*         pObject = manager.createGameObject( hashed_string( pName ) );
            SceneLinkComponent* pLink   = pObject->addComponent<SceneLinkComponent>();
            pLink->setLocalPosition( position );
            pLink->setLocalRotation( float3{ 0.0f, yaw, 0.0f } );
            (void)pObject->addComponent<TeleportTriggerComponent>();
            return pLink;
        }

        static void enter( const SceneLinkComponent& portal, GameObject& rider )
        {
            OverlapInfo entered;
            entered._pOther = &rider;
            GameObjectEvents::broadcastOverlap( portal.getOwner(), true, entered );
        }

        static void moveAndStep( GameObjectManager& manager, SceneComponent& root, const float3& position )
        {
            root.setLocalPosition( position );
            manager.update( GameSeconds{ 1.0f / 60.0f } );
        }
    };
} // namespace

/** @brief [TeleportTriggerTest] 짝 포털 A → B: 자리와 몸 요가 B 의 것이 되고, B 는 도착 진입을 세지 않으며, 다시 들어가면 A 로 돌아온다 */
SW_TEST_CASE( TeleportTriggerTest, PairedPortalsMoveOnceAndDoNotBounce )
{
    using Internal = TeleportTriggerTestInternal;
    GameObjectManager         manager;
    TeleportTriggerComponent* pA = Internal::addPortal( manager, "PortalA", float3{ 0.0f, 0.0f, 0.0f }, 0.0f );
    TeleportTriggerComponent* pB = Internal::addPortal( manager, "PortalB", float3{ 10.0f, 2.0f, 0.0f }, MathUtil::kHalfPi );
    pA->setDestination( pB->getOwner().getHandle() );
    pB->setDestination( pA->getOwner().getHandle() );
    GameObject*     pRider = manager.createGameObject( hashed_string( "Rider" ) );
    SceneComponent* pRoot  = pRider->addComponent<SceneComponent>();
    pRoot->setLocalPosition( float3{ 0.2f, 0.0f, 0.0f } );
    CharacterMovementComponent* pMovement = pRider->addComponent<CharacterMovementComponent>();

    SW_EXPECT_TRUE( pA->activate( pRider ) );
    SW_EXPECT_NEAR( 10.0f, pRoot->getWorldPosition()._x, 1.0e-4f );
    SW_EXPECT_NEAR( 2.0f, pRoot->getWorldPosition()._y, 1.0e-4f );
    SW_EXPECT_NEAR( MathUtil::kHalfPi, pMovement->getFacingYaw(), 1.0e-3f );

    SW_EXPECT_FALSE( pB->activate( pRider ) ); // 도착해서 생긴 진입
    SW_EXPECT_NEAR( 10.0f, pRoot->getWorldPosition()._x, 1.0e-4f );
    SW_EXPECT_FALSE( pB->activate( pRider ) ); // 아직 안이다 — 몸의 다른 바디가 낸 진입 · 불러온 뒤의 진입도 되돌려 보내지 않는다
    OverlapInfo left;
    left._pOther = pRider;
    GameObjectEvents::broadcastOverlap( pB->getOwner(), false, left );
    SW_EXPECT_TRUE( pB->activate( pRider ) ); // 나갔다 다시 들어왔다
    SW_EXPECT_NEAR( 0.0f, pRoot->getWorldPosition()._x, 1.0e-4f );
}

/** @brief [TeleportTriggerTest] 짝 포털이 꺼져 있는 동안 도착한 것은 기억하지 않는다 — 다시 켠 뒤 걸어 들어온 것을 삼키지 않는다 */
SW_TEST_CASE( TeleportTriggerTest, DisabledPairDoesNotSwallowTheNextEntry )
{
    using Internal = TeleportTriggerTestInternal;
    GameObjectManager         manager;
    TeleportTriggerComponent* pA = Internal::addPortal( manager, "PortalA", float3{ 0.0f, 0.0f, 0.0f }, 0.0f );
    TeleportTriggerComponent* pB = Internal::addPortal( manager, "PortalB", float3{ 10.0f, 2.0f, 0.0f }, 0.0f );
    pA->setDestination( pB->getOwner().getHandle() );
    pB->setDestination( pA->getOwner().getHandle() );
    GameObject* pRider = manager.createGameObject( hashed_string( "Rider" ) );
    (void)pRider->addComponent<SceneComponent>();
    pB->setActive( false );
    SW_EXPECT_TRUE( pA->activate( pRider ) );
    pB->setActive( true );
    SW_EXPECT_TRUE( pB->activate( pRider ) );
}

/** @brief [TeleportTriggerTest] 짝 포털의 볼륨 밖(거리 판정)에 도착하면 기다림이 남지 않는다 — 나중에 걸어 들어가면 옮긴다 */
SW_TEST_CASE( TeleportTriggerTest, ArrivalOutsideThePairIsForgotten )
{
    using Internal = TeleportTriggerTestInternal;
    GameObjectManager         manager;
    TeleportTriggerComponent* pA = Internal::addPortal( manager, "PortalA", float3{ 0.0f, 0.0f, 0.0f }, 0.0f );
    TeleportTriggerComponent* pB = Internal::addPortal( manager, "PortalB", float3{ 10.0f, 2.0f, 0.0f }, 0.0f );
    pA->setDestination( pB->getOwner().getHandle() );
    pB->setDestination( pA->getOwner().getHandle() );
    GameObject*     pRider = manager.createGameObject( hashed_string( "Rider" ) );
    SceneComponent* pRoot  = pRider->addComponent<SceneComponent>();
    SW_REQUIRE_TRUE( PropertyTestUtil::write( *pB, "_activator", pRider->getHandle() ) );
    SW_REQUIRE_TRUE( PropertyTestUtil::writeAndNotify( *pB, "_radius", 1.0f ) );
    manager.beginPlay();
    SW_REQUIRE_TRUE( pA->activate( pRider ) );
    pRoot->setLocalPosition( float3{ 20.0f, 2.0f, 0.0f } ); // 잰 순간 볼륨 밖이다
    for ( int32 frame = 0; frame < 3; ++frame )
    {
        manager.update( GameSeconds{ 1.0f / 60.0f } );
    }
    pRoot->setLocalPosition( float3{ 10.5f, 2.0f, 0.0f } );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_NEAR( 0.0f, pRoot->getWorldPosition()._x, 1.0e-4f ); // B 가 A 로 옮겼다
}

/** @brief [TeleportTriggerTest] 도착 오브젝트가 없으면 옮기지 않고 발동으로 치지 않는다(경고) */
SW_TEST_CASE( TeleportTriggerTest, MissingDestinationDoesNotFire )
{
    SW_EXPECT_LOG( "TeleportTrigger.CannotMove" );
    GameObjectManager         manager;
    TeleportTriggerComponent* pPortal = TeleportTriggerTestInternal::addPortal( manager, "Portal", float3{}, 0.0f );
    GameObject*               pRider  = manager.createGameObject( hashed_string( "Rider" ) );
    (void)pRider->addComponent<SceneComponent>();
    SW_EXPECT_FALSE( pPortal->activate( pRider ) );
    SW_EXPECT_FALSE( pPortal->hasFired() );
}

/** @brief [TeleportTriggerTest] 링크 포털: 들어온 것만으로는 옮기지 않고, 사각형 안으로 면을 넘으면 옮긴다. 짝은 도착한 것을 되돌려 보내지 않고 다시 넘으면 돌려보낸다 */
SW_TEST_CASE( TeleportTriggerTest, LinkPortalMovesOnCrossingThePlane )
{
    using Internal = TeleportTriggerTestInternal;
    GameObjectManager   manager;
    SceneLinkComponent* pA = Internal::addLinkPortal( manager, "GateA", float3{ 0.0f, 0.0f, 5.0f }, MathUtil::kPi );
    SceneLinkComponent* pB = Internal::addLinkPortal( manager, "GateB", float3{ 20.0f, 0.0f, 0.0f }, MathUtil::kHalfPi );
    pA->setDestination( pB->getOwner().getHandle() );
    pB->setDestination( pA->getOwner().getHandle() );
    GameObject*     pRider = manager.createGameObject( hashed_string( "Rider" ) );
    SceneComponent* pRoot  = pRider->addComponent<SceneComponent>();
    pRoot->setLocalPosition( float3{ 3.0f, 0.0f, 4.0f } );
    manager.beginPlay();

    Internal::enter( *pA, *pRider );
    Internal::moveAndStep( manager, *pRoot, float3{ 3.0f, 0.0f, 5.5f } ); // 사각형 옆으로 지났다
    SW_EXPECT_NEAR( 5.5f, pRoot->getWorldPosition()._z, 1.0e-4f );
    Internal::moveAndStep( manager, *pRoot, float3{ 3.0f, 0.0f, 4.0f } );
    Internal::moveAndStep( manager, *pRoot, float3{ 0.0f, 0.0f, 4.0f } );
    SW_EXPECT_NEAR( 4.0f, pRoot->getWorldPosition()._z, 1.0e-4f );
    // 볼륨 안에서 순간이동해 면 너머에 선 것은 넘은 것이 아니다(평행세계 전환 · 개발 명령)
    pRoot->teleportTo( float3{ 0.3f, 0.0f, 5.5f } );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_NEAR( 5.5f, pRoot->getWorldPosition()._z, 1.0e-4f );
    pRoot->teleportTo( float3{ 0.0f, 0.0f, 4.0f } );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    Internal::moveAndStep( manager, *pRoot, float3{ 0.3f, 0.0f, 5.5f } );
    SW_EXPECT_NEAR( 20.5f, pRoot->getWorldPosition()._x, 1.0e-3f );
    SW_EXPECT_NEAR( -0.3f, pRoot->getWorldPosition()._z, 1.0e-3f );

    Internal::enter( *pB, *pRider ); // 도착해서 생긴 진입
    Internal::moveAndStep( manager, *pRoot, float3{ 20.8f, 0.0f, -0.3f } );
    SW_EXPECT_NEAR( 20.8f, pRoot->getWorldPosition()._x, 1.0e-3f );
    Internal::moveAndStep( manager, *pRoot, float3{ 19.5f, 0.0f, -0.3f } );
    SW_EXPECT_NEAR( 0.3f, pRoot->getWorldPosition()._x, 1.0e-3f );
    SW_EXPECT_NEAR( 4.5f, pRoot->getWorldPosition()._z, 1.0e-3f );
}

/** @brief [TeleportTriggerTest] 전환 포탈: 월드를 옮겨 와 안에 선 것은 나갈 때까지 되돌려 보내지 않는다. 게임 인스턴스가 없는 씬에서 쓰면 오류이고 옮기지 않는다 */
SW_TEST_CASE( TeleportTriggerTest, TransitionPortalWaitsUntilTheArrivalLeaves )
{
    GameObjectManager         manager;
    TeleportTriggerComponent* pPortal = TeleportTriggerTestInternal::addPortal( manager, "Portal", float3{}, 0.0f );
    pPortal->setTransition( CatalogKey<WorldTransitionDef>{ hashed_string( "to_mine" ) } );
    GameObject* pRider = manager.createGameObject( hashed_string( "Rider" ) );
    (void)pRider->addComponent<SceneComponent>();

    pPortal->expectTransitionArrival( pRider->getHandle() );
    SW_EXPECT_FALSE( pPortal->activate( pRider ) ); // 도착해서 생긴 진입이라 전환을 묻지도 않는다
    OverlapInfo left;
    left._pOther = pRider;
    GameObjectEvents::broadcastOverlap( pPortal->getOwner(), false, left );
    SW_EXPECT_LOG( "TeleportTrigger.NoWorldSubsystem" );
    SW_EXPECT_FALSE( pPortal->activate( pRider ) );
}

/** @brief [TeleportTriggerTest] 전환과 도착 오브젝트를 함께 적은 포탈은 시작할 때 오류다 — 도착할 곳이 둘이 되지 않는다 */
SW_TEST_CASE( TeleportTriggerTest, TransitionExcludesDestination )
{
    GameObjectManager         manager;
    TeleportTriggerComponent* pPortal = TeleportTriggerTestInternal::addPortal( manager, "Portal", float3{}, 0.0f );
    pPortal->setTransition( CatalogKey<WorldTransitionDef>{ hashed_string( "to_mine" ) } );
    pPortal->setDestination( pPortal->getOwner().getHandle() );
    SW_EXPECT_LOG( "TeleportTrigger.TransitionAndDestination" );
    manager.beginPlay();
}

SW_TEST_FILE_END()
