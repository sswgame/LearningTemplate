// CrumblePlatformTest — 무너지는 발판은 윗면 위 감지 트리거에 든 것을 세어 무너지고 돌아온다(3D Jolt · 2D Box2D), 디바이스 없음(nogpu).
// 몸 · 감지 트리거 구성은 프리팹(`gimmicks/traversal/crumble_platform*.prefab.xml`)과 같다.
#include "pch.h"

#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Component/RigidBody2DComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/GimmickTriggerComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Physics/Component/PhysicsTestBodies.h"

SW_TEST_FILE_BEGIN( TestCrumblePlatform )

using namespace sw;

namespace
{
    struct CrumblePlatformTestInternal
    {
        static constexpr float32 kPlatformTop   = 0.3f;
        static constexpr float32 kSensorCenterY = 0.55f; // 윗면(0.3)부터 0.8 까지 — 올라선 것의 발이 든다
        static constexpr float32 kSensorHalfY   = 0.25f;
        static constexpr float32 kBoxHalf       = 0.25f;
        static constexpr float32 kRestingY      = kPlatformTop + kBoxHalf + 0.01f;
        static constexpr uint32  kCrumbleFrames = 60;  // 올라선 뒤 0.5 초(30 걸음)에 무너진다
        static constexpr uint32  kRespawnFrames = 200; // 무너진 뒤 3 초(180 걸음)에 돌아온다

        /** @brief 발판 오브젝트에 기믹 트리거와 무너지는 발판 컴포넌트를 답니다. @p bTrigger 가 거짓이면 기믹 트리거를 뺍니다. */
        static Component* addCrumble( GameObjectManager& manager, GameObject& platform, bool bTrigger )
        {
            if ( bTrigger )
                (void)platform.addComponent<GimmickTriggerComponent>();
            return manager.addComponentByName( &platform, hashed_string( "CrumblePlatformComponent" ) );
        }
    };

    /** @brief 차원마다 다른 발판 몸 · 감지 트리거 · 올라설 상자 만들기입니다. */
    struct CrumbleRig3D
    {
        using Body = RigidBodyComponent;
        static Body* addSolid( GameObject& platform )
        {
            return test::PhysicsTestBodies::addBox( platform, float3{}, float3{ 1.0f, CrumblePlatformTestInternal::kPlatformTop, 1.0f }, PhysicsBodyType::Static );
        }
        static Body* addSensor( GameObject& platform )
        {
            Body* pSensor = test::PhysicsTestBodies::addBox( platform, float3{ 0.0f, CrumblePlatformTestInternal::kSensorCenterY, 0.0f },
                                                             float3{ 1.0f, CrumblePlatformTestInternal::kSensorHalfY, 1.0f }, PhysicsBodyType::Static );
            if ( pSensor != nullptr )
                pSensor->setTrigger( true );
            return pSensor;
        }
        static Body* addCrate( GameObjectManager& manager )
        {
            constexpr float32 kHalf = CrumblePlatformTestInternal::kBoxHalf;
            return test::PhysicsTestBodies::addBox( manager, "Crate", float3{ 0.0f, CrumblePlatformTestInternal::kRestingY, 0.0f }, float3{ kHalf, kHalf, kHalf }, PhysicsBodyType::Dynamic );
        }
    };

    struct CrumbleRig2D
    {
        using Body = RigidBody2DComponent;
        static Body* addSolid( GameObject& platform )
        {
            return test::PhysicsTestBodies::addBox2D( platform, float3{}, float2{ 1.0f, CrumblePlatformTestInternal::kPlatformTop }, PhysicsBodyType::Static, false );
        }
        static Body* addSensor( GameObject& platform )
        {
            return test::PhysicsTestBodies::addBox2D( platform, float3{ 0.0f, CrumblePlatformTestInternal::kSensorCenterY, 0.0f }, float2{ 1.0f, CrumblePlatformTestInternal::kSensorHalfY },
                                                      PhysicsBodyType::Static, true );
        }
        static Body* addCrate( GameObjectManager& manager )
        {
            GameObject* pCrate = manager.createGameObject( hashed_string( "Crate" ) );
            Body*       pBody  = test::PhysicsTestBodies::addBox2D( *pCrate, float3{ 0.0f, CrumblePlatformTestInternal::kRestingY, 0.0f }, CrumblePlatformTestInternal::kBoxHalf,
                                                                    PhysicsBodyType::Dynamic, false );
            if ( pBody != nullptr )
                pBody->setGravityFactor( 1.0f ); // 무게가 없으면 발판이 꺼져도 떨어지지 않는다
            return pBody;
        }
    };

    template <typename TRig>
    void expectCrumbleAndReturn()
    {
        GameObjectManager manager;
        GameObject*       pPlatform = manager.createGameObject( hashed_string( "Platform" ) );
        SW_REQUIRE_NOT_NULL( pPlatform );
        typename TRig::Body* pSolid = TRig::addSolid( *pPlatform );
        SW_REQUIRE_NOT_NULL( pSolid );
        SW_REQUIRE_NOT_NULL( TRig::addSensor( *pPlatform ) );
        SW_REQUIRE_NOT_NULL( CrumblePlatformTestInternal::addCrumble( manager, *pPlatform, true ) );
        typename TRig::Body* pCrate = TRig::addCrate( manager );
        SW_REQUIRE_NOT_NULL( pCrate );
        manager.beginPlay();
        SW_EXPECT_TRUE( pSolid->isActiveSelf() );

        test::PhysicsTestBodies::runFrames( manager, CrumblePlatformTestInternal::kCrumbleFrames );
        SW_EXPECT_FALSE( pSolid->isActiveSelf() ); // 윗면 위 트리거가 상자를 세어 몸이 꺼졌다
        test::PhysicsTestBodies::runFrames( manager, CrumblePlatformTestInternal::kCrumbleFrames );
        SW_EXPECT_TRUE( pCrate->getWorldPosition()._y < 0.0f ); // 받치던 몸이 없어 떨어진다

        test::PhysicsTestBodies::runFrames( manager, CrumblePlatformTestInternal::kRespawnFrames );
        SW_EXPECT_TRUE( pSolid->isActiveSelf() ); // 돌아온 발판은 떠난 상자를 겹친 것으로 들고 있지 않아 다시 무너지지 않는다
    }
} // namespace

/** @brief [CrumblePlatformTest] 3D 발판은 올라선 상자를 세어 무너지고, 상자가 떨어진 뒤 돌아와 서 있는다 */
SW_TEST_CASE( CrumblePlatformTest, CrumblesUnderBoxAndReturns3D )
{
    expectCrumbleAndReturn<CrumbleRig3D>();
}

/** @brief [CrumblePlatformTest] 2D 발판은 올라선 상자를 세어 무너지고, 상자가 떨어진 뒤 돌아와 서 있는다 */
SW_TEST_CASE( CrumblePlatformTest, CrumblesUnderBoxAndReturns2D )
{
    expectCrumbleAndReturn<CrumbleRig2D>();
}

/** @brief [CrumblePlatformTest] 막는 몸뿐인 발판은 올라선 것과 겹치지 않아 밟힘을 세지 못한다 — 시작에서 오류를 남긴다(감지 트리거가 없던 프리팹의 결함) */
SW_TEST_CASE( CrumblePlatformTest, SolidBodyAloneIsReportedAtBeginPlay )
{
    SW_EXPECT_LOG( "OccupantIndex.OverlapSensorMissing" );
    GameObjectManager manager;
    GameObject*       pPlatform = manager.createGameObject( hashed_string( "Platform" ) );
    SW_REQUIRE_NOT_NULL( pPlatform );
    SW_REQUIRE_NOT_NULL( CrumbleRig2D::addSolid( *pPlatform ) );
    SW_REQUIRE_NOT_NULL( CrumblePlatformTestInternal::addCrumble( manager, *pPlatform, true ) );
    manager.beginPlay();
}

/** @brief [CrumblePlatformTest] 기믹 트리거가 없는 발판은 겹친 것을 낼 원천이 없다 — 시작에서 오류를 남긴다 */
SW_TEST_CASE( CrumblePlatformTest, MissingTriggerIsReportedAtBeginPlay )
{
    SW_EXPECT_LOG( "OccupantIndex.OverlapSourceMissing" );
    GameObjectManager manager;
    GameObject*       pPlatform = manager.createGameObject( hashed_string( "Platform" ) );
    SW_REQUIRE_NOT_NULL( pPlatform );
    SW_REQUIRE_NOT_NULL( CrumbleRig3D::addSensor( *pPlatform ) );
    SW_REQUIRE_NOT_NULL( CrumblePlatformTestInternal::addCrumble( manager, *pPlatform, false ) );
    manager.beginPlay();
}

SW_TEST_FILE_END()
