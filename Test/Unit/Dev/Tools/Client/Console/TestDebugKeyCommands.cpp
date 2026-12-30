// DebugKeyCommandsTest — 디버그 키 명령(`debugkeys.*`)은 등록돼 있고, 인자 수가 틀리거나 모르는 슬롯 · 액션이면 까닭을 답하고 바인딩을 건드리지 않는다(nogpu).
#include "pch.h"

#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Console/DebugKeyActionsSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Tools/Console/Interface/DevCommandRegistrySubsystemTestAccess.h"

SW_TEST_FILE_BEGIN( TestDebugKeyCommands )

using namespace sw;

// 셸 디버그 키(셰이더 · 게임 · 에디터 다시 읽기)는 게임이 멈춘 동안에도 눌린다. 게임 시간을 받으면 정지 중 입력 맵의 누르기 시간이 흐르지 않는다.
static_assert( std::is_invocable_v<decltype( &DebugKeyActionsSubsystem::update ), DebugKeyActionsSubsystem&, InputSubsystem&, RealSeconds> );
static_assert( std::is_invocable_v<decltype( &DebugKeyActionsSubsystem::update ), DebugKeyActionsSubsystem&, InputSubsystem&, GameSeconds> == false );
static_assert( std::is_invocable_v<decltype( &DebugKeyActionsSubsystem::update ), DebugKeyActionsSubsystem&, InputSubsystem&, float32> == false );

/** @brief [DebugKeyCommandsTest] 인자 수가 틀린 줄은 거절한다 */
SW_TEST_CASE( DebugKeyCommandsTest, WrongArgumentCountIsRejected )
{
    const DevCommandRegistrySubsystem& registry = engine::EngineScopeUtil::getSubsystem<DevCommandRegistrySubsystem>();
    const DevCommandRegistration*      pRebind  = registry.findCommand( "debugkeys.rebind" );
    const DevCommandRegistration*      pReset   = registry.findCommand( "debugkeys.rebind.reset" );
    SW_REQUIRE_NOT_NULL( pRebind );
    SW_REQUIRE_NOT_NULL( pReset );
    SW_EXPECT_FALSE( DevCommandRegistrySubsystemTestAccess::run( *pRebind, {} ).has_value() );
    SW_EXPECT_FALSE( DevCommandRegistrySubsystemTestAccess::run( *pRebind, { "DevConsoleToggle" } ).has_value() );
    SW_EXPECT_FALSE( DevCommandRegistrySubsystemTestAccess::run( *pRebind, { "DevConsoleToggle", "Key.F2", "0", "extra" } ).has_value() );
    SW_EXPECT_FALSE( DevCommandRegistrySubsystemTestAccess::run( *pReset, { "DevConsoleToggle", "extra" } ).has_value() );
}

/** @brief [DebugKeyCommandsTest] 모르는 슬롯 · 액션은 까닭을 답한다 — 되돌릴 바인딩이 없다 */
SW_TEST_CASE( DebugKeyCommandsTest, UnknownNamesAreReported )
{
    const DevCommandRegistrySubsystem& registry = engine::EngineScopeUtil::getSubsystem<DevCommandRegistrySubsystem>();
    const DevCommandRegistration*      pRebind  = registry.findCommand( "debugkeys.rebind" );
    const DevCommandRegistration*      pReset   = registry.findCommand( "debugkeys.rebind.reset" );
    SW_REQUIRE_NOT_NULL( pRebind );
    SW_REQUIRE_NOT_NULL( pReset );
    const DevCommandResult unknownSlot = DevCommandRegistrySubsystemTestAccess::run( *pRebind, { "DevConsoleToggle", "NoSuch.Slot" } );
    SW_REQUIRE_FALSE( unknownSlot.has_value() );
    SW_EXPECT_FALSE( unknownSlot.error()._reason.empty() );
    const DevCommandResult unknownAction = DevCommandRegistrySubsystemTestAccess::run( *pRebind, { "NoSuchDebugAction", "Key.F2" } );
    SW_REQUIRE_FALSE( unknownAction.has_value() );
    SW_EXPECT_FALSE( unknownAction.error()._reason.empty() );
    const DevCommandResult unknownReset = DevCommandRegistrySubsystemTestAccess::run( *pReset, { "NoSuchDebugAction" } );
    SW_REQUIRE_FALSE( unknownReset.has_value() );
    SW_EXPECT_FALSE( unknownReset.error()._reason.empty() );
}

SW_TEST_FILE_END()
