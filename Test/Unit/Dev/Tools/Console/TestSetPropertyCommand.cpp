// SetPropertyCommandTest — `object.set` 은 글을 프로퍼티 형식으로 바꿔 쓰고, 없는 이름 · 읽기 전용 · 틀린 글 · 범위 밖 값은 까닭과 함께 거절하며 값을 그대로 둔다(nogpu).
#include "pch.h"

#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Console/SetPropertyCommand.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/MissingComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestSetPropertyCommand )

using namespace sw;

/**
 * @brief [SetPropertyCommandTest] 맞는 글은 값을 바꾸고 다시 읽은 값을 답한다. 수가 아닌 글과 선언한 범위 밖 값은 거절하고 앞 값을 남긴다
 */
SW_TEST_CASE( SetPropertyCommandTest, WritesOnlyValuesThePropertyAccepts )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "SetTarget" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    CameraComponent* pCamera = pObject->addComponent<CameraComponent>();
    SW_REQUIRE_NOT_NULL( pCamera );

    const DevCommandResult written = SetPropertyCommand::run( *pObject, "CameraComponent", "_nearZ", "0.5" );
    SW_REQUIRE_TRUE( written.has_value() );
    SW_EXPECT_TRUE( written->toString().find( "CameraComponent._nearZ" ) != string::npos );
    SW_EXPECT_NEAR( pCamera->getNearPlane(), 0.5f, 0.0001f );

    SW_EXPECT_FALSE( SetPropertyCommand::run( *pObject, "CameraComponent", "_nearZ", "near" ).has_value() ); // 수가 아니다
    SW_EXPECT_FALSE( SetPropertyCommand::run( *pObject, "CameraComponent", "_nearZ", "0" ).has_value() );    // 선언한 Min 아래
    SW_EXPECT_NEAR( pCamera->getNearPlane(), 0.5f, 0.0001f );
}

/**
 * @brief [SetPropertyCommandTest] 없는 컴포넌트 · 없는 프로퍼티 · 읽기 전용 프로퍼티는 쓰지 않고 까닭을 답한다
 */
SW_TEST_CASE( SetPropertyCommandTest, RefusesUnknownAndReadOnlyTargets )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "SetRefused" ) );
    SW_REQUIRE_NOT_NULL( pObject );

    const DevCommandResult missing = SetPropertyCommand::run( *pObject, "CameraComponent", "_nearZ", "0.5" );
    SW_REQUIRE_FALSE( missing.has_value() );
    SW_EXPECT_TRUE( missing.error()._reason.find( "SetRefused" ) != string::npos );

    SW_REQUIRE_NOT_NULL( pObject->addComponent<CameraComponent>() );
    SW_EXPECT_FALSE( SetPropertyCommand::run( *pObject, "CameraComponent", "_noSuchProperty", "1" ).has_value() );

    SW_REQUIRE_NOT_NULL( pObject->addComponent<MissingComponent>() );
    const DevCommandResult readOnly = SetPropertyCommand::run( *pObject, "MissingComponent", "_originalTypeName", "Other" );
    SW_REQUIRE_FALSE( readOnly.has_value() );
    SW_EXPECT_TRUE( readOnly.error()._reason.find( "read only" ) != string::npos );
}

/**
 * @brief [SetPropertyCommandTest] 콘솔 · 원격 채널이 부르는 등록부에 `object.set` 이 있다(원격은 이 등록 하나로 된다)
 */
SW_TEST_CASE( SetPropertyCommandTest, IsRegisteredInTheConsole )
{
    SW_EXPECT_TRUE( engine::EngineScopeUtil::getSubsystem<DevCommandRegistrySubsystem>().findCommand( "object.set" ) != nullptr );
}

SW_TEST_FILE_END()
