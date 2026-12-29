// Water2DTest — 옆 시점 물(2D 강체의 부력 · 저항 · 흐름), 디바이스 없음(nogpu).
#include "pch.h"

#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Component/RigidBody2DComponent.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Physics/Component/PhysicsTestBodies.h"

SW_TEST_FILE_BEGIN( TestWater2D )

using namespace sw;

namespace
{
    struct Water2DTestInternal
    {
        static constexpr float32 kBoxHalf     = 0.5f;    ///< 넓이 1 m² — 물(1000 kg/m²)과 같은 무게는 1000 kg 이다
        static constexpr uint32  kFloatFrame = 60 * 12; ///< 출렁임이 가라앉을 때까지

        /** @brief 폭 20 m, 깊이 10 m, 수면이 y 0 인 물입니다. */
        static void addWater( GameObjectManager& manager, const float2& flowVelocity, float32 linearDrag )
        {
            GameObject* pWater     = manager.createGameObject( hashed_string( "Water" ) );
            Component*  pComponent = manager.addComponentByName( pWater, hashed_string( "Water2DComponent" ) );
            SW_REQUIRE_NOT_NULL( pComponent );
            pComponent->getTypeInfo()->requireCodeProperty( hashed_string( "_size" ) ).setValue<float2>( pComponent, float2{ 20.0f, 10.0f } );
            pComponent->getTypeInfo()->requireCodeProperty( hashed_string( "_flowVelocity" ) ).setValue<float2>( pComponent, flowVelocity );
            pComponent->getTypeInfo()->requireCodeProperty( hashed_string( "_linearDrag" ) ).setValue<float32>( pComponent, linearDrag );
            static_cast<SceneComponent*>( pComponent )->setLocalPosition( float3{ 0.0f, -5.0f, 0.0f } );
        }

        static RigidBody2DComponent* addBox( GameObjectManager& manager, float32 x, float32 mass )
        {
            GameObject*           pObject = manager.createGameObject( hashed_string( "Box" ) );
            RigidBody2DComponent* pBody   = test::PhysicsTestBodies::addBox2D( *pObject, float3{ x, 1.0f, 0.0f }, kBoxHalf, PhysicsBodyType::Dynamic, false );
            if ( pBody != nullptr )
            {
                pBody->setGravityFactor( 1.0f );
                pBody->setMass( mass );
            }
            return pBody;
        }
    };
} // namespace

/** @brief [Water2DTest] 가벼운 상자는 잠긴 넓이의 무게가 제 무게와 같은 높이에 뜨고, 무거운 상자는 가라앉는다 */
SW_TEST_CASE( Water2DTest, FloatsAtTheDensityRatio )
{
    GameObjectManager manager;
    Water2DTestInternal::addWater( manager, float2{}, 20.0f );
    RigidBody2DComponent* pLight = Water2DTestInternal::addBox( manager, -4.0f, 125.0f ); // 밀도 비 0.21 ~ 0.79 의 정사각형은 선 채로 떠 있지 못한다
    RigidBody2DComponent* pHeavy = Water2DTestInternal::addBox( manager, 4.0f, 1500.0f );
    SW_REQUIRE_NOT_NULL( pLight );
    SW_REQUIRE_NOT_NULL( pHeavy );
    manager.beginPlay();
    test::PhysicsTestBodies::runFrames( manager, Water2DTestInternal::kFloatFrame );

    // 넓이의 1/8 이 잠기면 밑면이 수면 0.125 아래다 — 가운데는 0.375 위
    SW_EXPECT_NEAR( 0.375f, pLight->getWorldPosition()._y, 0.03f );
    SW_EXPECT_TRUE( pHeavy->getWorldPosition()._y < -1.0f );
}

/** @brief [Water2DTest] 떠 있는 상자는 흐름 속도로 떠내려간다 */
SW_TEST_CASE( Water2DTest, FlowCarriesTheFloatingBox )
{
    constexpr float32 kFlowSpeed = 1.0f;
    GameObjectManager manager;
    Water2DTestInternal::addWater( manager, float2{ kFlowSpeed, 0.0f }, 4.0f );
    RigidBody2DComponent* pBody = Water2DTestInternal::addBox( manager, -8.0f, 500.0f );
    SW_REQUIRE_NOT_NULL( pBody );
    manager.beginPlay();
    test::PhysicsTestBodies::runFrames( manager, 60 * 6 );

    SW_EXPECT_NEAR( kFlowSpeed, pBody->getLinearVelocity()._x, 0.1f );
}

SW_TEST_FILE_END()
