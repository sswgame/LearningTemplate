// ExecFunctionCommandTest — `exec` 는 FUNCTION( DevCommand ) 를 단 메서드만 부르고, 인자 글을 그 형식으로 바꾸며, 틀린 인자 · 허용하지 않은 메서드는 까닭과 함께 거절한다(nogpu).
#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Console/ExecFunctionCommand.h"

#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"

#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/ReflectionMacros.h"

#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @brief `exec` 가 컴포넌트 밖에서 찾을 개발 명령 하나를 얹는 짝 클래스입니다. */
    REFLECT()
    struct ExecFunctionTestExtension final : DevEntryExtension<ExecFunctionTestExtension, CharacterControllerComponent>
    {
        REFLECT_BODY();
        FUNCTION( DevCommand )
        bool jumpUpward( float32 speed )
        {
            if ( speed <= 0.0f )
                return false;
            getTarget().jump( speed );
            return true;
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestExecFunctionCommand )

using namespace sw;

/**
 * @brief [ExecFunctionCommandTest] 개발 명령 메서드는 인자 글로 불리고, 인자가 모자라거나 형식이 틀리거나 개발 명령이 아닌 메서드면 부르지 않고 까닭을 답한다
 */
SW_TEST_CASE( ExecFunctionCommandTest, OnlyExecFunctionsAreCalled )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "ExecTarget" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    const DevCommandResult missing = ExecFunctionCommand::run( *pObject, "jump", { "4" } ); // 그 메서드를 가진 컴포넌트가 없다
    SW_REQUIRE_FALSE( missing.has_value() );
    SW_EXPECT_TRUE( missing.error()._reason.find( "ExecTarget" ) != string::npos );

    SW_REQUIRE_NOT_NULL( pObject->addComponent<CharacterControllerComponent>() );
    SW_EXPECT_TRUE( ExecFunctionCommand::run( *pObject, "jump", { "4" } ).has_value() );
    SW_EXPECT_FALSE( ExecFunctionCommand::run( *pObject, "jump", {} ).has_value() );                     // 기본 인자가 없다
    SW_EXPECT_FALSE( ExecFunctionCommand::run( *pObject, "jump", { "high" } ).has_value() );             // 수가 아니다
    SW_EXPECT_FALSE( ExecFunctionCommand::run( *pObject, "jump", { "4", "5" } ).has_value() );           // 인자가 많다
    SW_EXPECT_FALSE( ExecFunctionCommand::run( *pObject, "setMoveVelocity", { "0 0 0" } ).has_value() ); // FUNCTION 이 아니다
}

/**
 * @brief [ExecFunctionCommandTest] 컴포넌트에 없는 이름은 그 형식의 짝 클래스에서 찾아 부르고, 답은 컴포넌트 이름으로 적는다
 */
SW_TEST_CASE( ExecFunctionCommandTest, ExtensionFunctionsAreCalledOnTheComponent )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "ExecExtended" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    SW_EXPECT_FALSE( ExecFunctionCommand::run( *pObject, "jumpUpward", { "4" } ).has_value() ); // 대상 컴포넌트가 없다
    SW_REQUIRE_NOT_NULL( pObject->addComponent<CharacterControllerComponent>() );
    const DevCommandResult jumped = ExecFunctionCommand::run( *pObject, "jumpUpward", { "4" } );
    SW_REQUIRE_TRUE( jumped.has_value() );
    SW_EXPECT_TRUE( jumped->toString().find( "CharacterControllerComponent.jumpUpward" ) != string::npos );
    SW_EXPECT_FALSE( ExecFunctionCommand::run( *pObject, "jumpUpward", { "-1" } ).has_value() ); // false 를 돌려준다
    SW_EXPECT_FALSE( ExecFunctionCommand::run( *pObject, "jumpUpward", {} ).has_value() );
}

/**
 * @brief [ExecFunctionCommandTest] bool 을 돌려주는 개발 명령이 false 를 돌려주면 명령도 실패다 — 클립이 없는 애니메이터의 재생
 */
SW_TEST_CASE( ExecFunctionCommandTest, FalseReturnFailsTheCommand )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "ExecAnimator" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    SW_REQUIRE_NOT_NULL( pObject->addComponent<SkeletalAnimatorComponent>() );
    SW_EXPECT_LOG( "SkeletalAnimator.AnimationClipNotFound" );
    const DevCommandResult played = ExecFunctionCommand::run( *pObject, "play", { "NoSuchClip" } ); // loop 는 기본 인자다
    SW_REQUIRE_FALSE( played.has_value() );
    SW_EXPECT_TRUE( played.error()._reason.find( "SkeletalAnimatorComponent.play" ) != string::npos );
}

/**
 * @brief [ExecFunctionCommandTest] 반사 반환 값의 명령 결과 — `expected<void>` 오류와 bool false 는 실패, 다른 값은 "이름 값" 답이다(`exec` 와 반사 명령이 같은 변환을 쓴다)
 */
SW_TEST_CASE( ExecFunctionCommandTest, ReflectedReturnBecomesCommandResult )
{
    const DevCommandResult failed = DevCommandReply::fromReflectedReturn( "T.f", ReflectedValue::make( expected<void>( sw::unexpected<Error>( Error( Error::Type::NotFound, "no target" ) ) ) ) );
    SW_REQUIRE_FALSE( failed.has_value() );
    SW_EXPECT_TRUE( failed.error()._reason.find( "no target" ) != string::npos );
    SW_EXPECT_TRUE( DevCommandReply::fromReflectedReturn( "T.f", ReflectedValue::make( expected<void>{} ) ).has_value() );
    SW_EXPECT_FALSE( DevCommandReply::fromReflectedReturn( "T.f", ReflectedValue::make( false ) ).has_value() );
    const DevCommandResult counted = DevCommandReply::fromReflectedReturn( "T.f", ReflectedValue::make( int32{ 7 } ) );
    SW_REQUIRE_TRUE( counted.has_value() );
    SW_EXPECT_TRUE( counted->toString() == "T.f 7" );
}

SW_TEST_FILE_END()

#include "TestExecFunctionCommand.cpp.gen.inl"
