// GimmickTriggerOverlapTest — 기믹 트리거가 트리거 계약(오브젝트 쌍 진입 · 이탈)대로 인원을 센다. 실제 2D 물리(Box2D 트리거), 디바이스 없음(nogpu).
// 접속(폰 생성)과 접속 끊김(폰 파괴)을 서버 월드에서 하는 꼴이다 — 전용 서버(`Server --test`)도 GameFramework 를 실어 같은 케이스가 돈다.
#include "pch.h"

#include "Core/String/Name/hashed_string.h"

#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/Physics/Component/RigidBody2DComponent.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/GimmickTriggerComponent.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestGimmickTriggerOverlap )

using namespace sw;

namespace
{
    struct TestGimmickTriggerOverlapInternal
    {
        static constexpr float32 kFrame = 1.0f / 60.0f;

        static RigidBody2DComponent* addBox( GameObject& object, const float3& localPosition, float32 halfExtent, PhysicsBodyType type, bool bTrigger )
        {
            RigidBody2DComponent* pBody = object.addComponent<RigidBody2DComponent>();
            PhysicsShapeDesc2D    box;
            box._type        = PhysicsShapeType2D::Box;
            box._halfExtents = float2{ halfExtent, halfExtent };
            pBody->setShape( box );
            pBody->setBodyType( type );
            pBody->setGravityFactor( 0.0f );
            pBody->setTrigger( bTrigger );
            pBody->setLocalPosition( localPosition );
            return pBody;
        }

        static void run( GameObjectManager& manager, uint32 frameCount )
        {
            for ( uint32 frame = 0; frame < frameCount; ++frame )
            {
                manager.update( GameSeconds{ kFrame } );
            }
        }
    };
} // namespace

/**
 * @brief [GimmickTriggerOverlapTest] 폰이 트리거 안에서 생기면(접속) 인원 1, 폰의 감지 범위(트리거)가 꺼져도 몸이 안이면 1, 폰을 지우면(접속 끊김) 0
 * @details 예전에는 이벤트가 바디 쌍마다 와 몸이 여럿인 대상은 첫 이탈에서 빠졌고, 세지 않는 상대 트리거의 이탈도 몸을 뺐다.
 */
SW_TEST_CASE( GimmickTriggerOverlapTest, PawnLoginRangeAndLogout )
{
    using Internal = TestGimmickTriggerOverlapInternal;
    GameObjectManager manager;
    GameObject*       pPlate = manager.createGameObject( hashed_string( "Plate" ) );
    (void)Internal::addBox( *pPlate, float3{}, 2.0f, PhysicsBodyType::Static, true );
    GimmickTriggerComponent* pTrigger = pPlate->addComponent<GimmickTriggerComponent>();
    SW_REQUIRE_NOT_NULL( pTrigger );
    manager.beginPlay();
    Internal::run( manager, 2 );

    GameObject*           pPawn  = manager.createGameObject( hashed_string( "Pawn" ) ); // 접속 — 서버가 트리거 안에 폰을 만든다
    RigidBody2DComponent* pBody  = Internal::addBox( *pPawn, float3{ 0.5f, 0.0f, 0.0f }, 0.25f, PhysicsBodyType::Dynamic, false );
    RigidBody2DComponent* pRange = Internal::addBox( *pPawn, float3{}, 0.75f, PhysicsBodyType::Dynamic, true ); // 감지 범위 — primary(몸)에 붙는다
    SW_REQUIRE_NOT_NULL( pBody );
    SW_REQUIRE_NOT_NULL( pRange );
    Internal::run( manager, 3 );
    SW_EXPECT_EQUAL( 1, pTrigger->getOccupantCount() );

    pRange->setActive( false ); // 범위만 꺼진다 — 몸은 안에 있다
    Internal::run( manager, 3 );
    SW_EXPECT_EQUAL( 1, pTrigger->getOccupantCount() );

    manager.destroyGameObject( pPawn ); // 접속 끊김
    Internal::run( manager, 3 );
    SW_EXPECT_EQUAL( 0, pTrigger->getOccupantCount() );
}

/**
 * @brief [GimmickTriggerOverlapTest] 트리거도 세는 트리거는 몸과 트리거를 따로 센다 — 트리거만 나가면 몸이 남고, 둘 다 나가야 0 이다
 */
SW_TEST_CASE( GimmickTriggerOverlapTest, BodyAndTriggerLeaveSeparately )
{
    using Internal = TestGimmickTriggerOverlapInternal;
    GameObjectManager manager;
    GameObject*       pPlate = manager.createGameObject( hashed_string( "Plate" ) );
    (void)Internal::addBox( *pPlate, float3{}, 2.0f, PhysicsBodyType::Static, true );
    GimmickTriggerComponent* pTrigger = pPlate->addComponent<GimmickTriggerComponent>();
    SW_REQUIRE_NOT_NULL( pTrigger );
    const PropertyInfo* pCountTriggers = pTrigger->getTypeInfo()->findPropertyInHierarchy( hashed_string( "_bCountTriggers" ) );
    SW_REQUIRE_NOT_NULL( pCountTriggers );
    pCountTriggers->setValue<bool>( pTrigger, true ); // 비트필드 깃발이라 주소가 없다
    manager.beginPlay();
    Internal::run( manager, 2 );

    GameObject*           pPawn  = manager.createGameObject( hashed_string( "Pawn" ) );
    RigidBody2DComponent* pBody  = Internal::addBox( *pPawn, float3{ 0.5f, 0.0f, 0.0f }, 0.25f, PhysicsBodyType::Dynamic, false );
    RigidBody2DComponent* pRange = Internal::addBox( *pPawn, float3{}, 0.75f, PhysicsBodyType::Dynamic, true );
    SW_REQUIRE_TRUE( pBody != nullptr && pRange != nullptr );
    Internal::run( manager, 3 );
    SW_EXPECT_EQUAL( 1, pTrigger->getOccupantCount() );
    pRange->setActive( false ); // 범위만 나간다
    Internal::run( manager, 3 );
    SW_EXPECT_EQUAL( 1, pTrigger->getOccupantCount() );
    pBody->setActive( false ); // 몸도 나간다
    Internal::run( manager, 3 );
    SW_EXPECT_EQUAL( 0, pTrigger->getOccupantCount() );
}

SW_TEST_FILE_END()
