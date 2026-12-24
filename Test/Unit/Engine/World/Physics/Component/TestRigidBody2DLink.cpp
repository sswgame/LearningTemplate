/** @file TestRigidBody2DLink.cpp @brief 링크를 넘는 2D 강체는 속도가 링크 변환만큼 돈다. */
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/Component/SceneLinkTransform.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Component/RigidBody2DComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Physics/Component/PhysicsTestBodies.h"

SW_TEST_FILE_BEGIN( TestRigidBody2DLink )

using namespace sw;

/** @brief [RigidBody2DLinkTest] 가로로 날던 상자는 90 도 돌린 출구에서 세로로 난다 */
SW_TEST_CASE( RigidBody2DLinkTest, TraversalTurnsTheVelocity )
{
    constexpr GameSeconds kFrame{ 1.0f / 60.0f };

    GameObjectManager     manager;
    GameObject*           pCrate = manager.createGameObject( hashed_string( "Crate" ) );
    RigidBody2DComponent* pBody  = test::PhysicsTestBodies::addBox2D( *pCrate, float3{}, 0.25f, PhysicsBodyType::Dynamic, false );
    SW_REQUIRE_NOT_NULL( pBody );
    manager.beginPlay();
    manager.update( kFrame );
    pBody->setLinearVelocity( float2{ 4.0f, 0.0f } );
    manager.update( kFrame );
    manager.update( kFrame );
    SW_REQUIRE_TRUE( pBody->getLinearVelocity()._x > 3.0f );

    const SceneLinkTransform link = SceneLinkTransform::make( float3{}, quaternion{}, float3{ 20.0f, 0.0f, 0.0f },
                                                              quaternion::makeFromAxisAngle( float3{ 0.0f, 0.0f, 1.0f }, MathUtil::kHalfPi ), false );
    manager.traverseLink( *pCrate, link );
    manager.update( kFrame );
    manager.update( kFrame );

    const float3 expected = link.mapDirection( float3{ 4.0f, 0.0f, 0.0f } );
    SW_EXPECT_NEAR( 0.0f, pBody->getLinearVelocity()._x, 0.1f );
    SW_EXPECT_NEAR( expected._y, pBody->getLinearVelocity()._y, 0.1f );
}

SW_TEST_FILE_END()
