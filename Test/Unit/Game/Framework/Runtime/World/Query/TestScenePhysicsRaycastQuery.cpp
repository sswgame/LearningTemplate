// ScenePhysicsRaycastQueryTest — 게임 규칙의 시선 판정이 배포 충돌 설정의 Visibility 채널을 따르는지. 디바이스 없음(nogpu).
#include "pch.h"

#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Collision/PhysicsCastHit.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Game/Framework/Runtime/World/Query/ScenePhysicsRaycastQuery.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestScenePhysicsRaycastQuery )

using namespace sw;

/** @brief [ScenePhysicsRaycastQueryTest] 손에 든 무기 · 잔해(Debris)는 시선을 가리지 않고 벽(Static)은 가린다. 총알 광선은 잔해에도 맞는다. 결함이면 적의 도끼가 뒤의 상호작용 대상을 숨긴다 */
SW_TEST_CASE( ScenePhysicsRaycastQueryTest, DebrisDoesNotBlockLineOfSight )
{
    GameObjectManager manager;
    const auto        addBox = [&manager]( const utf8* pName, const float3& position, const utf8* pProfile )
    {
        GameObject*         pObject = manager.createGameObject( hashed_string( pName ) );
        RigidBodyComponent* pBody   = pObject->addComponent<RigidBodyComponent>();
        PhysicsShapeDesc3D  box;
        box._type        = PhysicsShapeType3D::Box;
        box._halfExtents = float3{ 0.5f, 0.5f, 0.5f };
        pBody->setShape( box );
        pBody->setBodyType( PhysicsBodyType::Static );
        pBody->setLayer( hashed_string( pProfile ) );
        pBody->setLocalPosition( position );
        return pObject->getObjectID();
    };
    const uint64 weaponID = addBox( "Weapon",float3{ 3.0f, 0.0f, 0.0f }, "Debris" );
    const uint64 targetID = addBox( "Target", float3{ 6.0f, 0.0f, 0.0f }, "Static" );
    (void)addBox( "Wall", float3{ 3.0f, 0.0f, 10.0f }, "Static" );
    const uint64 hiddenID = addBox( "Hidden", float3{ 6.0f, 0.0f, 10.0f }, "Static" );
    manager.beginPlay();
    manager.update( GameSeconds{ 1.0f / 60.0f } );

    const ScenePhysicsRaycastQuery query{ manager };
    const float3                   openEye{ 0.0f, 0.0f, 0.0f };
    const float3                   walledEye{ 0.0f, 0.0f, 10.0f };
    SW_EXPECT_TRUE( query.hasLineOfSight( openEye, float3{ 6.0f, 0.0f, 0.0f }, 0, targetID ) );
    SW_EXPECT_FALSE( query.hasLineOfSight( walledEye, float3{ 6.0f, 0.0f, 10.0f }, 0, hiddenID ) );
    SW_EXPECT_TRUE( query.hasLineOfSight( float3{ 0.0f, 3.0f, 10.0f }, float3{ 3.0f, 0.5f, 10.0f }, 0, 0 ) ); // 벽 윗면에 선 대상은 그 윗면이 가리지 않는다

    WorldRayHit hit;
    SW_REQUIRE_TRUE( query.raycast( openEye, float3{ 6.0f, 0.0f, 0.0f }, PhysicsLayerMask::makeAll(), 0, hit ) );
    SW_EXPECT_EQUAL( weaponID,hit._objectID );
}

SW_TEST_FILE_END()
