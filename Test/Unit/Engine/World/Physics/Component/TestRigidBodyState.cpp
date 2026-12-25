// RigidBodyStateTest: 강체의 속도가 상태 코덱으로 실리는지 본다(멈춘 바디는 쓰는 것이 없다, nogpu, 바디 없이 값 칸으로).
#include "pch.h"

#include "Core/Hash/Hash.h"
#include "Core/Serialization/ByteOrderCodec.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Component/RigidBody2DComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestRigidBodyState )

using namespace sw;

/** @brief [RigidBodyStateTest] 멈춘 바디는 빈 바이트이고, 되돌린 속도는 바디가 서기 전에 다시 떠도 같은 바이트다 */
SW_TEST_CASE( RigidBodyStateTest, RestoredVelocityIsWrittenAgainBeforeTheBodyExists )
{
    GameObjectManager   manager;
    RigidBodyComponent* pBody = manager.createGameObject( hashed_string( "Crate" ) )->addComponent<RigidBodyComponent>();
    SW_REQUIRE_NOT_NULL( pBody );
    Archive resting;
    pBody->writeState( resting );
    SW_EXPECT_EQUAL( uint64{ 0 }, static_cast<uint64>( resting.getSize() ) );

    Archive moving;
    moving.writeFormatHeader( StateFormatDesc{ "RBST" } );
    moving << float3{ 1.0f, 2.0f, 3.0f } << float3{ 0.0f, 4.0f, 0.0f };
    vector<uint8> bytes;
    moving.writeData( bytes );
    const vector<uint8> expected = bytes;
    ComponentStateCodec::restoreComponent( *pBody, std::move( bytes ) );
    SW_EXPECT_NEAR( 2.0f, pBody->getLinearVelocity()._y, 1.0e-6f );
    SW_EXPECT_NEAR( 4.0f, pBody->getAngularVelocity()._y, 1.0e-6f );
    Archive again;
    pBody->writeState( again );
    vector<uint8> writtenAgain;
    again.writeData( writtenAgain );
    SW_EXPECT_TRUE( writtenAgain == expected );
}

/**
 * @brief [RigidBodyStateTest] 2D 키네마틱 바디의 속도는 상태 해시에 들지 않고, 동적 바디의 속도는 든다(3D 와 같은 규칙)
 * @details 키네마틱 속도는 백엔드가 자세 열에서 낸 잡음이라 접으면 키 복원 뒤 재생이 갈린다. 속도 칸은 상태 코덱으로 채운다(바디 없이).
 */
SW_TEST_CASE( RigidBodyStateTest, KinematicVelocity2DStaysOutOfTheStateHash )
{
    GameObjectManager     manager;
    RigidBody2DComponent* pMoving  = manager.createGameObject( hashed_string( "Turntable" ) )->addComponent<RigidBody2DComponent>();
    RigidBody2DComponent* pResting = manager.createGameObject( hashed_string( "Turntable" ) )->addComponent<RigidBody2DComponent>();
    SW_REQUIRE_NOT_NULL( pMoving );
    SW_REQUIRE_NOT_NULL( pResting );
    Archive moving;
    moving.writeFormatHeader( StateFormatDesc{ "RB2S" } );
    moving << float2{ 1.0f, 2.0f } << 3.0f;
    vector<uint8> bytes;
    moving.writeData( bytes );
    ComponentStateCodec::restoreComponent( *pMoving, std::move( bytes ) );
    SW_REQUIRE_TRUE( pMoving->getAngularVelocity() == 3.0f );

    const auto fold = []( const RigidBody2DComponent& body )
    {
        Hasher builder;
        body.hashCombineState( builder );
        return builder.finish();
    };
    for ( RigidBody2DComponent* pBody : { pMoving, pResting } )
    {
        pBody->setBodyType( PhysicsBodyType::Kinematic );
    }
    SW_EXPECT_EQUAL( fold( *pMoving ), fold( *pResting ) );
    for ( RigidBody2DComponent* pBody : { pMoving, pResting } )
    {
        pBody->setBodyType( PhysicsBodyType::Dynamic );
    }
    SW_EXPECT_TRUE( fold( *pMoving ) != fold( *pResting ) );
}

SW_TEST_FILE_END()
