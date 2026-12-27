// KinematicVehicleTeleportTest — 바디 없는 탈것은 모터가 자리를 쥔다: 바깥의 순간이동(문 · 리스폰)을 모터가 받아 다음 틱이 되돌리지 않는다(nogpu).
#include "pch.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처가 엔진 서비스(`AssetPaths`)를 직접 쓴다

#include "Core/File/FileUtil.h"

#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/KinematicVehicleComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestKinematicVehicleTeleport )

using namespace sw;

namespace
{
    // getter 가 없는 칸은 반사로 읽는다. 칸 이름은 여기 한 곳에만 적는다(이름이 바뀌면 `requireCodeProperty` 가 치명 오류로 멈춘다).
    constexpr const utf8* kVehicleReadyField = "_bReady";
} // namespace

/** @brief [KinematicVehicleTeleportTest] 결함: 순간이동한 탈것을 다음 틱이 모터의 옛 자리로 되돌렸다 — 새 자리에 서고, 운동을 지우는 순간이동이면 멈추며, 속도를 잇는 순간이동이면 이어 달린다 */
SW_TEST_CASE( KinematicVehicleTeleportTest, TeleportMovesTheMotor )
{
    constexpr float32               kFrame = 1.0f / 60.0f;
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "cart.vehicle.xml" ), R"(<KinematicVehicleSettings _maxSpeed="30" _maxDriveForce="3600"/>)" ).has_value() );
    StringBuilder<constant::buffer::kMax512> text;
    text.appendFormat( "<KinematicVehicleComponent _tuning=\"%#\" _driftButton=\"Drift\" _boostButton=\"Boost\" _jumpButton=\"Jump\" _bUsePhysicsGround=\"false\"/>",
                       test::ScopedScratchDomain::makeID( "cart.vehicle.xml" ).str() );
    GameObjectManager          manager;
    GameObject*                pCart    = manager.createGameObject( hashed_string( "Cart" ) );
    SceneComponent*            pRoot    = pCart->addComponent<SceneComponent>();
    KinematicVehicleComponent* pVehicle = pCart->addComponent<KinematicVehicleComponent>();
    SW_REQUIRE_TRUE( XMLSerializer::deserialize( pVehicle, *KinematicVehicleComponent::StaticType(), text.view() ).isRead() );
    manager.beginPlay();
    SW_REQUIRE_TRUE( test::ReflectedFieldRead::read<bool>( *pVehicle, kVehicleReadyField ) );
    pVehicle->getMotor().setVelocity( float3{ 0.0f, 0.0f, 20.0f } );
    manager.update( GameSeconds{ kFrame } );

    pRoot->teleportTo( float3{ 100.0f, 0.0f, 0.0f } );
    manager.update( GameSeconds{ kFrame } );
    SW_EXPECT_NEAR( 100.0f, pRoot->getWorldPosition()._x, 1.0f );
    SW_EXPECT_TRUE( pVehicle->getMotor().getForwardSpeed() > 10.0f );

    pRoot->teleportTo( float3{ -50.0f, 0.0f, 30.0f }, TeleportType::ResetPhysics );
    manager.update( GameSeconds{ kFrame } );
    SW_EXPECT_NEAR( -50.0f, pRoot->getWorldPosition()._x, 1.0f );
    SW_EXPECT_NEAR( 30.0f, pRoot->getWorldPosition()._z, 1.0f );
    SW_EXPECT_NEAR( 0.0f, pVehicle->getMotor().getForwardSpeed(), 1.0e-3f );
    manager.endPlay();
}

/** @brief [KinematicVehicleTeleportTest] 달리던 속도는 상태로 남는다 — 시작 전에 받은 것은 시작할 때, 달리는 중에 받은 것은 바로 이어 달린다(트랜스폼 복원의 순간이동이 모터를 멈추지 않는다) */
SW_TEST_CASE( KinematicVehicleTeleportTest, MotorStateSurvivesRestore )
{
    constexpr float32               kFrame = 1.0f / 60.0f;
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "cart.vehicle.xml" ), R"(<KinematicVehicleSettings _maxSpeed="30" _maxDriveForce="3600"/>)" ).has_value() );
    StringBuilder<constant::buffer::kMax512> text;
    text.appendFormat( "<KinematicVehicleComponent _tuning=\"%#\" _driftButton=\"Drift\" _boostButton=\"Boost\" _jumpButton=\"Jump\" _bUsePhysicsGround=\"false\"/>",
                       test::ScopedScratchDomain::makeID( "cart.vehicle.xml" ).str() );
    const auto addCart = [&text]( GameObjectManager& manager )
    {
        GameObject* pCart = manager.createGameObject( hashed_string( "Cart" ) );
        (void)pCart->addComponent<SceneComponent>();
        KinematicVehicleComponent* pVehicle = pCart->addComponent<KinematicVehicleComponent>();
        SW_EXPECT_TRUE( XMLSerializer::deserialize( pVehicle, *KinematicVehicleComponent::StaticType(), text.view() ).isRead() );
        return pVehicle;
    };
    GameObjectManager          manager;
    KinematicVehicleComponent* pVehicle = addCart( manager );
    manager.beginPlay();
    SW_REQUIRE_TRUE( test::ReflectedFieldRead::read<bool>( *pVehicle, kVehicleReadyField ) );
    pVehicle->getMotor().setVelocity( float3{ 0.0f, 0.0f, 20.0f } );
    manager.update( GameSeconds{ kFrame } );
    const float32 speed = pVehicle->getMotor().getForwardSpeed();
    SW_REQUIRE_TRUE( speed > 10.0f );
    Archive archive;
    pVehicle->writeState( archive );
    vector<uint8> bytes;
    archive.writeData( bytes );

    GameObjectManager          restoredManager;
    KinematicVehicleComponent* pRestored = addCart( restoredManager );
    ComponentStateCodec::restoreComponent( *pRestored, vector<uint8>( bytes ) );
    Archive held;
    pRestored->writeState( held ); // 시작 전에 다시 떠도 받은 바이트 그대로다
    vector<uint8> heldBytes;
    held.writeData( heldBytes );
    SW_EXPECT_TRUE( heldBytes == bytes );
    restoredManager.beginPlay();
    SW_EXPECT_NEAR( speed, pRestored->getMotor().getForwardSpeed(), 1.0e-3f );

    pVehicle->getMotor().setVelocity( float3{} );
    pVehicle->getOwner().getPrimarySceneComponent()->teleportTo( float3{ 0.0f, 0.0f, 5.0f }, TeleportType::ResetPhysics );
    ComponentStateCodec::restoreComponent( *pVehicle, std::move( bytes ) );
    manager.update( GameSeconds{ kFrame } );
    SW_EXPECT_TRUE( pVehicle->getMotor().getForwardSpeed() > 10.0f );
    manager.endPlay();
    restoredManager.endPlay();
}

/** @brief [KinematicVehicleTeleportTest] 버튼 이름은 튜닝이 켠 모듈의 것만 요구한다 — 공중 제어를 끈 탈것은 점프 버튼 없이 시작하고, 켠 채로 이름이 비면 오류를 남기고 시작하지 않는다 */
SW_TEST_CASE( KinematicVehicleTeleportTest, ButtonIsNeededOnlyForAnEnabledModule )
{
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE(
        FileUtil::writeFile( domain.makeDiskPath( "trike.vehicle.xml" ), R"(<KinematicVehicleSettings _maxSpeed="12" _maxDriveForce="1400"><_airControl _bEnabled="false" /></KinematicVehicleSettings>)" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "cart.vehicle.xml" ), R"(<KinematicVehicleSettings _maxSpeed="30" _maxDriveForce="3600"/>)" ).has_value() );
    const auto addVehicle = []( GameObjectManager& manager, const utf8* pName, const utf8* pTuningFile )
    {
        StringBuilder<constant::buffer::kMax512> text;
        text.appendFormat( "<KinematicVehicleComponent _tuning=\"%#\" _driftButton=\"Drift\" _boostButton=\"Boost\" _bUsePhysicsGround=\"false\"/>", test::ScopedScratchDomain::makeID( pTuningFile ).str() );
        GameObject* pObject = manager.createGameObject( hashed_string( pName ) );
        (void)pObject->addComponent<SceneComponent>();
        KinematicVehicleComponent* pVehicle = pObject->addComponent<KinematicVehicleComponent>();
        SW_EXPECT_TRUE( XMLSerializer::deserialize( pVehicle, *KinematicVehicleComponent::StaticType(), text.view() ).isRead() );
        return pVehicle;
    };
    GameObjectManager          manager;
    KinematicVehicleComponent* pGrounded = addVehicle( manager, "Trike", "trike.vehicle.xml" );
    KinematicVehicleComponent* pCart  = addVehicle( manager, "Cart", "cart.vehicle.xml" );
    SW_EXPECT_LOG( "KinematicVehicle.ModuleButtonMissing" );
    manager.beginPlay();
    SW_EXPECT_TRUE( test::ReflectedFieldRead::read<bool>( *pGrounded, kVehicleReadyField ) );
    SW_EXPECT_FALSE( test::ReflectedFieldRead::read<bool>( *pCart, kVehicleReadyField ) );
    manager.endPlay();
}

SW_TEST_FILE_END()
