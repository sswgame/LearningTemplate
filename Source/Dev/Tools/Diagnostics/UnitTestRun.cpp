#include "pch.h"

#include "Dev/Tools/Diagnostics/UnitTestRun.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/Diagnostics/CrashHandler.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Tools/Diagnostics/TestCaseStateSnapshot.h"

#include "Engine/Base/EngineSubsystems.h"

#include "Framework/TestRunner.h"

namespace sw
{
    bool UnitTestRun::run( const CommandLine& commandLine, string_view defaultSourceFolder, string_view excludedTag )
    {
        test::TestRunParams params;
        int32               seed        = 0;
        int32               repeatCount = 1;
        commandLine.overrideIfGiven( CommandLineArgument::TEST_FILTER, params._filter );
        commandLine.overrideIfGiven( CommandLineArgument::TEST_SOURCE, params._sourceFolder );
        if ( params._sourceFolder.empty() )
            params._sourceFolder = string( defaultSourceFolder );
        if ( excludedTag.empty() == false )
        {
            StringBuilder<constant::buffer::kMax512> filter;
            filter.appendFormat( "%#,-[%#]", params._filter, excludedTag );
            params._filter = string( filter.view() );
        }
        commandLine.overrideIfGiven( CommandLineArgument::TEST_SEED, seed );
        commandLine.overrideIfGiven( CommandLineArgument::TEST_REPEAT, repeatCount );
        commandLine.overrideIfGiven( CommandLineArgument::TEST_REPORT, params._reportPath );
        bool bUpdateSnapshots        = false;
        bool bRecordMissingSnapshots = false;
        commandLine.overrideIfGiven( CommandLineArgument::UPDATE_SNAPSHOTS, bUpdateSnapshots );
        commandLine.overrideIfGiven( CommandLineArgument::RECORD_MISSING_SNAPSHOTS, bRecordMissingSnapshots );
        if ( bUpdateSnapshots && bRecordMissingSnapshots )
        {
            SW_LOG_ERROR_ID( "Headless.SnapshotFlagsConflict", "--update-snapshots rewrites every snapshot and --record-missing-snapshots only the missing ones - pick one" );
            return false;
        }
        params._snapshotWriteMode = bUpdateSnapshots        ? test::BaselineWriteMode::All
                                  : bRecordMissingSnapshots ? test::BaselineWriteMode::Missing
                                                            : test::BaselineWriteMode::Off;
        commandLine.overrideIfGiven( CommandLineArgument::TEST_RUN_DISABLED, params._bRunDisabled );
        commandLine.overrideIfGiven( CommandLineArgument::TEST_CHILD_ROLE, params._childRole );
        commandLine.overrideIfGiven( CommandLineArgument::TEST_CHILD_ARG, params._childArgument );
        commandLine.overrideIfGiven( CommandLineArgument::TEST_ISOLATED_CASE, params._isolatedCase );
        string shard{ "0/1" }; // 주지 않으면 몫 하나(전부)
        commandLine.overrideIfGiven( CommandLineArgument::TEST_SHARD, shard );
        if ( test::TestRunner::parseShard( shard, params._shardIndex, params._shardCount ) == false )
        {
            SW_LOG_ERROR_ID( "Headless.TestShardNotI", "--test-shard=%# is not i/n (0 <= i < n)", shard.c_str() );
            return false;
        }
        params._seed          = static_cast<uint32>( seed );
        params._repeatCount   = static_cast<uint32>( repeatCount ); // 1 미만은 명령줄 범위 표가 거절했다
        params._pCrashHandler = &engine::getSubsystem<CrashHandler>();
        TestCaseStateSnapshot stateProbe;
        params._onCaseBegin = SW_DELEGATE_METHOD( Delegate<void()>, &TestCaseStateSnapshot::beginCase, &stateProbe );
        params._onCaseEnd   = SW_DELEGATE_METHOD( Delegate<void( vector<string>& )>, &TestCaseStateSnapshot::endCase, &stateProbe );
        return test::TestRunner::run( params );
    }
} // namespace sw
