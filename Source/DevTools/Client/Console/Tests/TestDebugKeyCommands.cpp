// DebugKeyCommandsTest — 디버그 키 명령(`debugkeys.*`)은 등록돼 있고, 인자 수가 틀리거나 모르는 슬롯 · 액션이면 까닭을 답하고 바인딩을 건드리지 않는다(nogpu).
#include "pch.h"

#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Console/DevCommandRegistrySubsystem.h"
#include "Engine/Foundation/EngineSubsystems.h"

using namespace sw;

/** @brief [DebugKeyCommandsTest] 인자 수가 틀린 줄은 거절한다 */
SW_TEST_CASE( DebugKeyCommandsTest, WrongArgumentCountIsRejected )
{
    const DevCommandRegistrySubsystem& registry = engine::getSubsystem<DevCommandRegistrySubsystem>();
    const DevCommandRegistration*      pRebind  = registry.findCommand( "debugkeys.rebind" );
    const DevCommandRegistration*      pReset   = registry.findCommand( "debugkeys.rebind.reset" );
    SW_REQUIRE_NOT_NULL( pRebind );
    SW_REQUIRE_NOT_NULL( pReset );
    string reply;
    SW_EXPECT_FALSE( DevCommandRegistrySubsystem::run( *pRebind, {}, reply ) );
    SW_EXPECT_FALSE( DevCommandRegistrySubsystem::run( *pRebind, { "DevConsoleToggle" }, reply ) );
    SW_EXPECT_FALSE( DevCommandRegistrySubsystem::run( *pRebind, { "DevConsoleToggle", "Key.F2", "0", "extra" }, reply ) );
    SW_EXPECT_FALSE( DevCommandRegistrySubsystem::run( *pReset, { "DevConsoleToggle", "extra" }, reply ) );
}

/** @brief [DebugKeyCommandsTest] 모르는 슬롯 · 액션은 까닭을 답한다 — 되돌릴 바인딩이 없다 */
SW_TEST_CASE( DebugKeyCommandsTest, UnknownNamesAreReported )
{
    const DevCommandRegistrySubsystem& registry = engine::getSubsystem<DevCommandRegistrySubsystem>();
    const DevCommandRegistration*      pRebind  = registry.findCommand( "debugkeys.rebind" );
    const DevCommandRegistration*      pReset   = registry.findCommand( "debugkeys.rebind.reset" );
    SW_REQUIRE_NOT_NULL( pRebind );
    SW_REQUIRE_NOT_NULL( pReset );
    string reply;
    SW_EXPECT_FALSE( DevCommandRegistrySubsystem::run( *pRebind, { "DevConsoleToggle", "NoSuch.Slot" }, reply ) );
    SW_EXPECT_FALSE( reply.empty() );
    reply.clear();
    SW_EXPECT_FALSE( DevCommandRegistrySubsystem::run( *pRebind, { "NoSuchDebugAction", "Key.F2" }, reply ) );
    SW_EXPECT_FALSE( reply.empty() );
    reply.clear();
    SW_EXPECT_FALSE( DevCommandRegistrySubsystem::run( *pReset, { "NoSuchDebugAction" }, reply ) );
    SW_EXPECT_FALSE( reply.empty() );
}
