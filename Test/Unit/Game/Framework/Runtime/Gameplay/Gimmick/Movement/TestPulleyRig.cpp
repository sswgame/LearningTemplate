// PulleyRigTest — 도르래(Pulley 관절: 짐은 자식 둘) · 윈치 · 체인 궤도. 3D Jolt, 디바이스 없음(nogpu).
#include "pch.h"

#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Visual/Component/InstancedMeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Component/JointComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/WinchComponent.h"
#include "Game/Framework/Runtime/World/Spline/SplineComponent.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Visual/Component/InstancedMeshComponentTestAccess.h"
#include "Unit/Engine/World/Physics/Component/JointBaseComponentTestAccess.h"
#include "Unit/Engine/World/Physics/Component/PhysicsTestBodies.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestPulleyRig )

using namespace sw;

namespace
{
    /** @struct WinchComponentTestAccess @brief `WinchComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct WinchComponentTestAccess
    {
        static constexpr const utf8* kGetRopeLength = "getRopeLength";

        static float32 getRopeLength( const WinchComponent& self ) { return test::ReflectedMethod<float32()>::call( self, kGetRopeLength ); }

        static constexpr const utf8* kHookedObjectIDField = "_hookedObjectID";

        static bool isHooked( const WinchComponent& self ) { return test::ReflectedFieldRead::read<uint64>( self, kHookedObjectIDField ) != 0; }
    };

    struct PulleyRigTestInternal
    {
        static constexpr float32 kHalf     = 0.25f;
        static constexpr float32 kPulleyY  = 5.0f;
        static constexpr float32 kSideDist = 1.0f; // 관절의 기본 바퀴 점(±1) 바로 아래

        /** @brief (0, 5, 0) 의 도르래 관절 오브젝트입니다. */
        static JointComponent* addPulley( GameObjectManager& manager )
        {
            GameObject* pObject = manager.createGameObject( hashed_string( "Pulley" ) );
            if ( pObject == nullptr )
                return nullptr;
            JointComponent* pJoint = pObject->addComponent<JointComponent>();
            if ( pJoint == nullptr )
                return nullptr;
            pJoint->setLocalPosition( float3{ 0.0f, kPulleyY, 0.0f } );
            pJoint->setJointType( PhysicsJointType::Pulley );
            return pJoint;
        }

        /** @brief 도르래의 자식 동적 상자(질량 @p mass)를 월드 @p position 에 답니다. */
        static RigidBodyComponent* addLoad( GameObjectManager& manager, JointComponent& joint, const utf8* pName, const float3& position, float32 mass )
        {
            RigidBodyComponent* pBody =
                test::PhysicsTestBodies::addBox( manager, pName, position, float3{ kHalf, kHalf, kHalf }, PhysicsBodyType::Dynamic );
            if ( pBody == nullptr )
                return nullptr;
            pBody->setMass( mass );
            const bool bAttached = pBody->getOwner().attachToParent( &joint.getOwner(), AttachRule::KeepWorld );
            return bAttached ? pBody : nullptr;
        }

        /** @brief 물리 씬이 재는 로프 길이(양쪽의 합)입니다. 시작한 관절에만 부릅니다. */
        static float32 readRopeLength( const JointComponent& joint )
        {
            return joint.findScenePhysics()->findScene3D()->getJointPosition( JointBaseComponentTestAccess::getJointHandle( joint ) );
        }
    };
} // namespace

/** @brief [PulleyRigTest] 무거운 짐이 내려가며 가벼운 짐을 올리고, 로프 길이(양쪽의 합)는 그대로다 */
SW_TEST_CASE( PulleyRigTest, HeavyLoadLiftsLightLoad )
{
    using Internal = PulleyRigTestInternal;
    GameObjectManager manager;
    JointComponent*   pJoint = Internal::addPulley( manager );
    SW_REQUIRE_NOT_NULL( pJoint );
    RigidBodyComponent* pHeavy = Internal::addLoad( manager, *pJoint, "Heavy", float3{ -Internal::kSideDist, 3.0f, 0.0f }, 20.0f );
    RigidBodyComponent* pLight = Internal::addLoad( manager, *pJoint, "Light", float3{ Internal::kSideDist, 1.0f, 0.0f }, 5.0f );
    SW_REQUIRE_NOT_NULL( pHeavy );
    SW_REQUIRE_NOT_NULL( pLight );
    manager.beginPlay();
    test::PhysicsTestBodies::runFrames( manager,30 );

    SW_REQUIRE_TRUE( JointBaseComponentTestAccess::getJointHandle( *pJoint ).isValid() );
    SW_EXPECT_TRUE( pHeavy->getWorldPosition()._y < 2.8f );
    SW_EXPECT_TRUE( pLight->getWorldPosition()._y > 1.2f );
    SW_EXPECT_NEAR( 6.0f, Internal::readRopeLength( *pJoint ), 0.1f ); // 2 m + 4 m
}

/** @brief [PulleyRigTest] 짐이 하나면 윈치다 — 로프를 줄이면 짐이 올라온다 */
SW_TEST_CASE( PulleyRigTest, ShorterRopeLiftsSingleLoad )
{
    using Internal = PulleyRigTestInternal;
    GameObjectManager manager;
    JointComponent*   pJoint = Internal::addPulley( manager );
    SW_REQUIRE_NOT_NULL( pJoint );
    test::ReflectedFieldRead::write( *pJoint, "_pulleyPointA", float3{} );
    RigidBodyComponent* pLoad = Internal::addLoad( manager, *pJoint, "Load", float3{ 0.0f, 1.0f, 0.0f }, 10.0f );
    SW_REQUIRE_NOT_NULL( pLoad );
    manager.beginPlay();
    test::PhysicsTestBodies::runFrames( manager, 30 );
    SW_REQUIRE_TRUE( JointBaseComponentTestAccess::getJointHandle( *pJoint ).isValid() );
    SW_EXPECT_NEAR( 1.0f, pLoad->getWorldPosition()._y, 0.05f );       // 지을 때 길이 4 m 에 매달려 있다
    SW_EXPECT_NEAR( 4.0f, Internal::readRopeLength( *pJoint ), 0.05f ); // 짐이 하나인 로프도 관절이 길이를 잰다

    pJoint->setRopeLength( 2.0f );
    test::PhysicsTestBodies::runFrames( manager,120 );
    SW_EXPECT_NEAR( 3.0f, pLoad->getWorldPosition()._y, 0.15f );
    SW_EXPECT_NEAR( 2.0f, Internal::readRopeLength( *pJoint ), 0.15f );
}

/** @brief [PulleyRigTest] 정적 바디는 도르래의 짐이 될 수 없다 — 관절을 짓지 않고 까닭을 남긴다(Jolt 5.7.0 은 정적 짐 쪽의 채우지 않은 칸을 읽어 다른 짐의 자리가 NaN 이 될 수 있다) */
SW_TEST_CASE( PulleyRigTest, StaticLoadIsRefused )
{
    using Internal = PulleyRigTestInternal;
    SW_EXPECT_LOG( "PhysicsScene.JointPulleyStaticLoad" );
    GameObjectManager manager;
    JointComponent*   pJoint = Internal::addPulley( manager );
    SW_REQUIRE_NOT_NULL( pJoint );
    RigidBodyComponent* pMoving = Internal::addLoad( manager, *pJoint, "Moving", float3{ -Internal::kSideDist, 3.0f, 0.0f }, 20.0f );
    RigidBodyComponent* pFixed  = test::PhysicsTestBodies::addBox( manager, "Fixed", float3{ Internal::kSideDist, 1.0f, 0.0f }, float3{ Internal::kHalf, Internal::kHalf, Internal::kHalf }, PhysicsBodyType::Static );
    SW_REQUIRE_NOT_NULL( pMoving );
    SW_REQUIRE_NOT_NULL( pFixed );
    SW_REQUIRE_TRUE( pFixed->getOwner().attachToParent( &pJoint->getOwner(), AttachRule::KeepWorld ) );
    manager.beginPlay();
    test::PhysicsTestBodies::runFrames( manager,5 );

    SW_EXPECT_FALSE( JointBaseComponentTestAccess::getJointHandle( *pJoint ).isValid() );
}

/** @brief [PulleyRigTest] 윈치 갈고리: 범위 안의 가장 가까운 동적 강체를 걸어 감아 올리고, 다시 부르면 놓는다 */
SW_TEST_CASE( PulleyRigTest, WinchHooksAndReleasesTheNearestLooseBody )
{
    using Internal = PulleyRigTestInternal;
    GameObjectManager manager;
    JointComponent*   pJoint = Internal::addPulley( manager );
    SW_REQUIRE_NOT_NULL( pJoint );
    test::ReflectedFieldRead::write( *pJoint, "_pulleyPointA", float3{} );
    WinchComponent* pWinch = pJoint->getOwner().addComponent<WinchComponent>();
    SW_REQUIRE_NOT_NULL( pWinch );
    test::ReflectedFieldRead::write( *pWinch, "_hookRange", 6.0f );
    RigidBodyComponent* pNear = test::PhysicsTestBodies::addBox( manager, "Near", float3{ 0.0f, 1.0f, 0.0f }, float3{ Internal::kHalf, Internal::kHalf, Internal::kHalf }, PhysicsBodyType::Dynamic );
    RigidBodyComponent* pFar  = test::PhysicsTestBodies::addBox( manager, "Far", float3{ 30.0f, 1.0f, 0.0f }, float3{ Internal::kHalf, Internal::kHalf, Internal::kHalf }, PhysicsBodyType::Dynamic );
    SW_REQUIRE_NOT_NULL( pNear );
    SW_REQUIRE_NOT_NULL( pFar );
    manager.beginPlay();

    SW_REQUIRE_TRUE( pWinch->toggleHook() );
    SW_EXPECT_TRUE( WinchComponentTestAccess::isHooked( *pWinch ) );
    SW_EXPECT_TRUE( pNear->getOwner().getParent() == &pWinch->getOwner() );
    SW_EXPECT_TRUE( pFar->getOwner().getParent() == nullptr );
    SW_EXPECT_NEAR( 4.0f, WinchComponentTestAccess::getRopeLength( *pWinch ), 0.01f ); // 바퀴(y 5)에서 짐(y 1)까지

    SW_REQUIRE_TRUE( pWinch->toggleHook() );
    SW_EXPECT_FALSE( WinchComponentTestAccess::isHooked( *pWinch ) );
    SW_EXPECT_TRUE( pNear->getOwner().getParent() == nullptr );
}

/** @brief [PulleyRigTest] 체인 궤도는 스플라인 길이를 간격으로 나눈 수의 링크를 놓고 흐른 거리를 간격으로 감는다 */
SW_TEST_CASE( PulleyRigTest, ChainTrackFlowsLinks )
{
    GameObjectManager manager;
    GameObject*       pObject= manager.createGameObject( hashed_string( "Track" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    SplineComponent* pSpline = pObject->addComponent<SplineComponent>();
    SW_REQUIRE_NOT_NULL( pSpline );
    const vector<float3> listPoint{
        float3{ 0.0f, 0.0f, 0.0f },
        float3{ 4.0f, 0.0f, 0.0f },
        float3{ 4.0f, 1.0f, 0.0f },
        float3{ 0.0f, 1.0f, 0.0f }
    };
    pSpline->setControlPoints( listPoint, SplineType::Linear, true );
    InstancedMeshComponent* pLinks = pObject->addComponent<InstancedMeshComponent>();
    SW_REQUIRE_NOT_NULL( pLinks );
    pLinks->setInstances( "Cube", "guid:0e23c2ee4018be638b51655cf03239d2", hashed_string{}, {} ); // 링크 메시 · 머티리얼은 씬 데이터 자리
    Component* pChain = manager.addComponentByName( pObject, hashed_string( "ChainTrackComponent" ) );
    SW_REQUIRE_NOT_NULL( pChain );
    const float32* pTravel = pChain->getTypeInfo()->requireCodeProperty( hashed_string( "_travel" ) ).getValuePointer<float32>( static_cast<void*>( pChain ) );
    manager.beginPlay();
    test::PhysicsTestBodies::runFrames( manager,15 ); // 1 m/s 로 0.25 초

    SW_REQUIRE_TRUE( InstancedMeshComponentTestAccess::getInstances( *pLinks ).size() == 20 ); // 둘레 10 m ÷ 0.5 m
    SW_EXPECT_NEAR( 0.25f, *pTravel, 0.02f );
    SW_EXPECT_NEAR( 0.25f, InstancedMeshComponentTestAccess::getInstances( *pLinks ).front()._position._x, 0.02f );
}

/** @brief [PulleyRigTest] XY 평면 밖(눕힌 XZ) 궤도의 링크는 +X 가 접선, +Z 가 옆 축을 따른다 — 예전에는 Z 회전만 줘서 눕힌 궤도의 링크가 돌지 않았다 */
SW_TEST_CASE( PulleyRigTest, ChainTrackLinksFollowAnyPlane )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Track" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    SplineComponent* pSpline = pObject->addComponent<SplineComponent>();
    SW_REQUIRE_NOT_NULL( pSpline );
    const vector<float3> listPoint{
        float3{ 0.0f, 0.0f, 0.0f },
        float3{ 0.0f, 0.0f, 4.0f }
    };
    pSpline->setControlPoints( listPoint, SplineType::Linear, false );
    InstancedMeshComponent* pLinks = pObject->addComponent<InstancedMeshComponent>();
    SW_REQUIRE_NOT_NULL( pLinks );
    pLinks->setInstances( "Cube", "guid:0e23c2ee4018be638b51655cf03239d2", hashed_string{}, {} );
    Component* pChain = manager.addComponentByName( pObject, hashed_string( "ChainTrackComponent" ) );
    SW_REQUIRE_NOT_NULL( pChain );
    *pChain->getTypeInfo()->requireCodeProperty( hashed_string( "_sideAxis" ) ).getValuePointer<float3>( static_cast<void*>( pChain ) ) = float3{ 0.0f, 1.0f, 0.0f };
    manager.beginPlay();
    test::PhysicsTestBodies::runFrames( manager, 2 );

    SW_REQUIRE_TRUE( InstancedMeshComponentTestAccess::getInstances( *pLinks ).empty() == false );
    const quaternion rotation = quaternion::makeFromYawPitchRoll( InstancedMeshComponentTestAccess::getInstances( *pLinks ).front()._rotation );
    const float3     along    = float3::transform( float3{ 1.0f, 0.0f, 0.0f }, rotation );
    const float3     side     = float3::transform( float3{ 0.0f, 0.0f, 1.0f }, rotation );
    SW_EXPECT_NEAR( 1.0f, along._z, 1.0e-3f );
    SW_EXPECT_NEAR( 1.0f, side._y, 1.0e-3f );
}

SW_TEST_FILE_END()
