// LogDevCommandsTest — `log.level` 은 런타임 상세도를 바꾸고, 모르는 이름 · 이 빌드에 없는 수준은 거절하며, 도구 상태 되돌리기가 바꾸기 전 값으로 돌린다(nogpu).
#include "pch.h"

#include "Core/Base/ScopedRollback.h"
#include "Core/Log/Logger.h"
#include "Core/Subsystem/Subsystem.h"

#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestLogDevCommands )

using namespace sw;

/**
 * @brief [LogDevCommandsTest] 수준을 바꾸면 그 아래 줄이 버려지고, 틀린 이름은 값을 바꾸지 않으며, `resetToolState` 가 처음 값으로 돌린다
 */
SW_TEST_CASE( LogDevCommandsTest, LevelCommandIsUndoneByTheToolStateReset )
{
    const LogLevel  startLevel = Logger::getRuntimeVerbosity();
    const ScopeExit restoreLevel{ [startLevel]()
    { Logger::setRuntimeVerbosity( startLevel ); } };

    const DevCommandRegistration* const pCommand = engine::EngineScopeUtil::getSubsystem<DevCommandRegistrySubsystem>().findCommand( "log.level" );
    SW_REQUIRE_NOT_NULL( pCommand );
    SW_REQUIRE_TRUE( DevCommandRegistrySubsystem::runTokens( *pCommand, { "log.level", "warning" } ).has_value() );
    SW_EXPECT_TRUE( Logger::getRuntimeVerbosity() == LogLevel::Warning );
    SW_EXPECT_FALSE( Logger::shouldLog( LogLevel::Info ) );
    SW_REQUIRE_TRUE( DevCommandRegistrySubsystem::runTokens( *pCommand, { "log.level", "Error" } ).has_value() );
    SW_EXPECT_FALSE( DevCommandRegistrySubsystem::runTokens( *pCommand, { "log.level", "loud" } ).has_value() );
    SW_EXPECT_TRUE( Logger::getRuntimeVerbosity() == LogLevel::Error );

    // Trace 는 그 줄이 컴파일된 빌드에서만 받는다 — 받아 놓고 아무 줄도 늘지 않는 답을 하지 않는다.
    const bool bTraceAccepted = DevCommandRegistrySubsystem::runTokens( *pCommand, { "log.level", "trace" } ).has_value();
    SW_EXPECT_EQUAL( static_cast<bool>( SW_LOG_LEVEL_COMPILED( SW_LOG_VERBOSITY_TRACE ) ), bTraceAccepted );

    vector<Subsystem*> listSubsystem;
    engine::EngineScopeUtil::collectInitializedSubsystems( listSubsystem );
    for ( Subsystem* const pSubsystem : listSubsystem )
    {
        pSubsystem->resetToolState();
    }
    SW_EXPECT_TRUE( Logger::getRuntimeVerbosity() == startLevel );
}

SW_TEST_FILE_END()
