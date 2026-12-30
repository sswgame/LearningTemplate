#include "pch.h"

#include "Dev/Tools/Diagnostics/UnitTestRun.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/Diagnostics/CrashHandler.h"
#include "Core/Diagnostics/MemoryProfiler.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Tools/DevToolsArguments.h"
#include "Dev/Tools/Diagnostics/TestCaseStateSnapshot.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"

#include "Framework/TestRunner.h"

namespace sw
{
    bool UnitTestRun::run( const CommandLine& commandLine, string_view defaultSourceFolder, string_view excludedTag )
    {
        test::TestRunParams params;
        int32               seed        = 0;
        int32               repeatCount = 1;
        commandLine.overrideIfGiven( DevToolsArguments::kTestFilter, params._filter );
        commandLine.overrideIfGiven( DevToolsArguments::kTestSource, params._sourceFolder );
        if ( params._sourceFolder.empty() )
            params._sourceFolder = string( defaultSourceFolder );
        if ( excludedTag.empty() == false )
        {
            StringBuilder<constant::buffer::kMax512> filter;
            filter.appendFormat( "%#,-[%#]", params._filter, excludedTag );
            params._filter = filter.toString();
        }
        commandLine.overrideIfGiven( DevToolsArguments::kTestSeed, seed );
        commandLine.overrideIfGiven( DevToolsArguments::kTestRepeat, repeatCount );
        commandLine.overrideIfGiven( DevToolsArguments::kTestReport, params._reportPath );
        bool bUpdateSnapshots        = false;
        bool bRecordMissingSnapshots = false;
        commandLine.overrideIfGiven( DevToolsArguments::kUpdateSnapshots, bUpdateSnapshots );
        commandLine.overrideIfGiven( DevToolsArguments::kRecordMissingSnapshots, bRecordMissingSnapshots );
        if ( bUpdateSnapshots && bRecordMissingSnapshots )
        {
            SW_LOG_ERROR_ID( "Headless.SnapshotFlagsConflict", "--update-snapshots rewrites every snapshot and --record-missing-snapshots only the missing ones - pick one" );
            return false;
        }
        params._snapshotWriteMode = bUpdateSnapshots        ? test::BaselineWriteMode::All
                                  : bRecordMissingSnapshots ? test::BaselineWriteMode::Missing
                                                            : test::BaselineWriteMode::Off;
        commandLine.overrideIfGiven( DevToolsArguments::kTestRunDisabled, params._bRunDisabled );
        commandLine.overrideIfGiven( DevToolsArguments::kTestChildRole, params._childRole );
        commandLine.overrideIfGiven( DevToolsArguments::kTestChildArg, params._childArgument );
        commandLine.overrideIfGiven( DevToolsArguments::kTestIsolatedCase, params._isolatedCase );
        string shard{ "0/1" }; // 주지 않으면 몫 하나(전부)
        commandLine.overrideIfGiven( DevToolsArguments::kTestShard, shard );
        if ( test::TestRunner::parseShard( shard, params._shardIndex, params._shardCount ) == false )
        {
            SW_LOG_ERROR_ID( "Headless.TestShardNotI", "--test-shard=%# is not i/n (0 <= i < n)", shard.c_str() );
            return false;
        }
        params._seed        = static_cast<uint32>( seed );
        params._repeatCount = static_cast<uint32>( repeatCount ); // 1 미만은 명령줄 범위 표가 거절했다
        // 코어 범위에서 도는 Core 자식 역할(`CommandletStage::CoreScope`)은 서브시스템 칸이 비어 있다 — 크래시 문맥의 케이스 이름과 케이스 사이 상태 대조를 걸지 않는다.
        params._pCrashHandler   = engine::EngineScopeUtil::findSubsystem<CrashHandler>();
        params._pMemoryProfiler = engine::EngineScopeUtil::findSubsystem<MemoryProfiler>();
        TestCaseStateSnapshot stateProbe;
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() )
        {
            params._onCaseBegin = SW_DELEGATE_METHOD( Delegate<void()>, &TestCaseStateSnapshot::beginCase, &stateProbe );
            params._onCaseEnd   = SW_DELEGATE_METHOD( Delegate<void( vector<string>& )>, &TestCaseStateSnapshot::endCase, &stateProbe );
        }
        return test::TestRunner::run( params );
    }
} // namespace sw
