// JointComponentTest — Cone 관절의 기준 축이 비틀림 축과 수직이 아니어도 컴포넌트가 수직 성분만 남겨(그람-슈미트) 백엔드에 넘기는지 본다. 디바이스 없음(nogpu).
// 백엔드(`JoltPhysicsScene::createJoint`)는 수직 단위 축이 아니면 거절하므로, 관절이 지어지면 직교화가 된 것이다.
#include "pch.h"

#include "Core/String/Name/hashed_string.h"

#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/Physics/Component/JointComponent.h"
#include "Engine/Physics/Component/RigidBodyComponent.h"

#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @brief 테스트만 축을 넣는다(`JointComponent` 의 friend). 에디터가 값을 고친 것처럼 다시 짓기를 건다. */
    struct JointComponentTestAccess
    {
        static void setAxes( JointComponent& joint, const float3& axis, const float3& normalAxis )
        {
            joint._axis       = axis;
            joint._normalAxis = normalAxis;
            joint.onPropertyChanged( hashed_string( "_normalAxis" ) );
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestJointComponent )

using namespace sw;

/**
 * @brief [JointComponentTest] 비틀림 축에 45 도 기운 기준 축도 수직 성분만 남겨 지어진다. 평행한 축은 거절되고, 값을 고치면 다시 지어진다
 */
SW_TEST_CASE( JointComponentTest, ConeNormalAxisIsOrthogonalized )
{
    constexpr float32 kFrame = 1.0f / 60.0f;
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Limb" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    RigidBodyComponent* pBody = pObject->addComponent<RigidBodyComponent>();
    SW_REQUIRE_NOT_NULL( pBody );
    PhysicsShapeDesc3D box;
    box._type        = PhysicsShapeType3D::Box;
    box._halfExtents = float3{ 0.2f, 0.2f, 0.2f };
    pBody->setShape( box );
    pBody->setBodyType( PhysicsBodyType::Dynamic );
    JointComponent* pJoint = pObject->addComponent<JointComponent>();
    SW_REQUIRE_NOT_NULL( pJoint );
    pJoint->setJointType( PhysicsJointType::Cone );
    pJoint->setConnectToWorld( true );
    pJoint->setLimits( true, -0.5f, 0.5f );
    pJoint->setSwingLimits( 0.5f, 0.5f );
    JointComponentTestAccess::setAxes( *pJoint, float3{ 1.0f, 0.0f, 0.0f }, float3{ 1.0f, 1.0f, 0.0f } );
    manager.beginPlay();
    manager.update( GameSeconds{ kFrame } );
    SW_EXPECT_TRUE( pJoint->getJointHandle().isValid() );

    // 비틀림 축과 평행하면 남는 수직 성분이 없다 — 0 축을 넘겨 백엔드가 거절한다.
    SW_EXPECT_LOG( "PhysicsScene.JointConeAxesInvalid" );
    JointComponentTestAccess::setAxes( *pJoint, float3{ 1.0f, 0.0f, 0.0f }, float3{ 2.0f, 0.0f, 0.0f } );
    manager.update( GameSeconds{ kFrame } );
    SW_EXPECT_FALSE( pJoint->getJointHandle().isValid() );

    JointComponentTestAccess::setAxes( *pJoint, float3{ 1.0f, 0.0f, 0.0f }, float3{ 0.3f, 0.0f, 1.0f } );
    manager.update( GameSeconds{ kFrame } );
    SW_EXPECT_TRUE( pJoint->getJointHandle().isValid() );
}

SW_TEST_FILE_END()
