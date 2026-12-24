// JointComponentTest — Cone 관절의 기준 축이 비틀림 축과 수직이 아니어도 컴포넌트가 수직 성분만 남겨(그람-슈미트) 백엔드에 넘기는지 본다. 디바이스 없음(nogpu).
// 백엔드(`JoltPhysicsScene::createJoint`)는 수직 단위 축이 아니면 거절하므로, 관절이 지어지면 직교화가 된 것이다.
#include "pch.h"

#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/Component/JointComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeInfo.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestJointComponent )

using namespace sw;

namespace
{
    struct JointComponentTestUtil
    {
        // 축 칸 이름은 여기 한 곳에만 적는다. 이름이 바뀌면 `requireCodeProperty` 가 치명 오류로 멈춘다(컴파일 오류가 아니다).
        static constexpr const utf8* kAxisName       = "_axis";
        static constexpr const utf8* kNormalAxisName = "_normalAxis";

        /** @brief private PROPERTY 두 칸을 리플렉션으로 쓴 뒤 에디터가 값을 고친 것처럼 다시 짓기를 건다. 두 칸을 다 쓴 뒤 한 번만 알려 한쪽만 바뀐 중간 상태로 짓지 않는다. */
        static void setAxes( JointComponent& joint, const float3& axis, const float3& normalAxis )
        {
            const TypeInfo& type = *JointComponent::StaticType();
            *type.requireCodeProperty( hashed_string( kAxisName ) ).getValuePointer<float3>( static_cast<void*>( &joint ) )       = axis;
            *type.requireCodeProperty( hashed_string( kNormalAxisName ) ).getValuePointer<float3>( static_cast<void*>( &joint ) ) = normalAxis;
            joint.onPropertyChanged( type.requireCodeProperty( hashed_string( kNormalAxisName ) ).getPropertyName() );
        }
    };
} // namespace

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
    JointComponentTestUtil::setAxes( *pJoint, float3{ 1.0f, 0.0f, 0.0f }, float3{ 1.0f, 1.0f, 0.0f } );
    manager.beginPlay();
    manager.update( GameSeconds{ kFrame } );
    SW_EXPECT_TRUE( pJoint->getJointHandle().isValid() );

    // 비틀림 축과 평행하면 남는 수직 성분이 없다 — 0 축을 넘겨 백엔드가 거절한다.
    SW_EXPECT_LOG( "PhysicsScene.JointConeAxesInvalid" );
    JointComponentTestUtil::setAxes( *pJoint, float3{ 1.0f, 0.0f, 0.0f }, float3{ 2.0f, 0.0f, 0.0f } );
    manager.update( GameSeconds{ kFrame } );
    SW_EXPECT_FALSE( pJoint->getJointHandle().isValid() );

    JointComponentTestUtil::setAxes( *pJoint, float3{ 1.0f, 0.0f, 0.0f }, float3{ 0.3f, 0.0f, 1.0f } );
    manager.update( GameSeconds{ kFrame } );
    SW_EXPECT_TRUE( pJoint->getJointHandle().isValid() );
}

SW_TEST_FILE_END()
