// DebugKeyCommandsTest — 디버그 키 명령(`debugkeys.*`)은 등록돼 있고, 인자 수가 틀리거나 모르는 슬롯 · 액션이면 까닭을 답하고 바인딩을 건드리지 않는다(nogpu).
#include "pch.h"

#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Engine/System/Console/DevCommandRegistrySubsystemTestAccess.h"

SW_TEST_FILE_BEGIN( TestDebugKeyCommands )

using namespace sw;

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
