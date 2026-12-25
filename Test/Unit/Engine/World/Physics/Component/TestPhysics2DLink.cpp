/** @file TestPhysics2DLink.cpp @brief 링크를 넘는 2D 강체 · 캐릭터 컨트롤러는 속도가 링크 변환만큼 돈다. */
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/Component/SceneLinkTransform.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Component/CharacterController2DComponent.h"
#include "Engine/World/Physics/Component/RigidBody2DComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Physics/Component/PhysicsTestBodies.h"

SW_TEST_FILE_BEGIN( TestPhysics2DLink )

using namespace sw;

namespace
{
    constexpr GameSeconds kFrame{ 1.0f / 60.0f };

    /** @brief 원점에서 들어가 x 20 으로 나오며 Z 축으로 90 도 도는 링크입니다. */
    SceneLinkTransform makeRollLink()
    {
        return SceneLinkTransform::make( float3{}, quaternion::Identity, float3{ 20.0f, 0.0f, 0.0f },
                                         quaternion::makeFromAxisAngle( float3{ 0.0f, 0.0f, 1.0f }, MathUtil::kHalfPi ), false );
    }
} // namespace

/** @brief [Physics2DLinkTest] 90 도 도는 링크를 넘은 상자는 선속도가 같이 돈다 */
SW_TEST_CASE( Physics2DLinkTest, TraversalTurnsTheVelocity )
{
    GameObjectManager     manager;
    GameObject*           pCrate = manager.createGameObject( hashed_string( "Crate" ) );
    RigidBody2DComponent* pBody  = test::PhysicsTestBodies::addBox2D( *pCrate, float3{}, 0.25f, PhysicsBodyType::Dynamic, false );
    SW_REQUIRE_NOT_NULL( pBody );
    manager.beginPlay();
    manager.update( kFrame );
    pBody->setLinearVelocity( float2{ 4.0f, 0.0f } );
    manager.update( kFrame );
    manager.update( kFrame );
    const float2 before = pBody->getLinearVelocity();
    SW_REQUIRE_TRUE( before._x > 3.0f );

    const SceneLinkTransform link = makeRollLink();
    manager.traverseLink( *pCrate, link );
    manager.update( kFrame );

    const float3 expected = link.transformDirection( float3{ before._x, before._y, 0.0f } );
    SW_EXPECT_NEAR( expected._x, pBody->getLinearVelocity()._x, 0.2f );
    SW_EXPECT_NEAR( expected._y, pBody->getLinearVelocity()._y, 0.2f );
}

/** @brief [Physics2DLinkTest] 마주 보는 문(반 바퀴)을 넘으면 가로 속도와 각속도의 부호가 뒤집힌다 */
SW_TEST_CASE( Physics2DLinkTest, TurnAroundMirrorsSpin )
{
    GameObjectManager     manager;
    GameObject*           pCrate = manager.createGameObject( hashed_string( "Crate" ) );
    RigidBody2DComponent* pBody  = test::PhysicsTestBodies::addBox2D( *pCrate, float3{}, 0.25f, PhysicsBodyType::Dynamic, false );
    SW_REQUIRE_NOT_NULL( pBody );
    manager.beginPlay();
    manager.update( kFrame );
    pBody->setLinearVelocity( float2{ 4.0f, 0.0f } );
    pBody->setAngularVelocity( 2.0f );
    manager.update( kFrame );
    manager.update( kFrame );
    const float32 linearBefore  = pBody->getLinearVelocity()._x;
    const float32 angularBefore = pBody->getAngularVelocity();
    SW_REQUIRE_TRUE( angularBefore > 1.0f );

    manager.traverseLink( *pCrate, SceneLinkTransform::make( float3{}, quaternion::Identity, float3{ 20.0f, 0.0f, 0.0f }, quaternion::Identity, true ) );
    manager.update( kFrame );

    SW_EXPECT_NEAR( -linearBefore, pBody->getLinearVelocity()._x, 0.2f );
    SW_EXPECT_NEAR( -angularBefore, pBody->getAngularVelocity(), 0.2f );
}

/** @brief [Physics2DLinkTest] 떨어지던 2D 캐릭터는 90 도 도는 링크에서 옆으로 난다 */
SW_TEST_CASE( Physics2DLinkTest, CharacterFallTurnsSideways )
{
    GameObjectManager               manager;
    GameObject*                     pWalker    = manager.createGameObject( hashed_string( "Walker" ) );
    CharacterController2DComponent* pCharacter = pWalker->addComponent<CharacterController2DComponent>();
    SW_REQUIRE_NOT_NULL( pCharacter );
    manager.beginPlay();
    for ( int32 frame = 0; frame < 30; ++frame )
    {
        manager.update( kFrame );
    }
    const float2 before = pCharacter->getVelocity();
    SW_REQUIRE_TRUE( before._y < -3.0f );

    const SceneLinkTransform link = makeRollLink();
    manager.traverseLink( *pWalker, link );
    manager.update( kFrame );
    manager.update( kFrame );

    const float3 expected = link.transformDirection( float3{ before._x, before._y, 0.0f } );
    SW_EXPECT_NEAR( expected._x, pCharacter->getVelocity()._x, 0.5f );
}

SW_TEST_FILE_END()
