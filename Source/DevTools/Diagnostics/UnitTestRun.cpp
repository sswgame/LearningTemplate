#include "pch.h"

#include "DevTools/Diagnostics/UnitTestRun.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/Diagnostics/CrashHandler.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/TestFramework/TestRunner.h"

#include "DevTools/Diagnostics/TestCaseStateSnapshot.h"

#include "Engine/Foundation/EngineSubsystems.h"

namespace sw
{
    bool UnitTestRun::run( const CommandLine& commandLine, string_view defaultSourceFolder, string_view excludedTag )
    {
        test::TestRunParams params;
        int32               seed        = 0;
        int32               repeatCount = 1;
        (void)commandLine.getArgument( CommandLineArgument::TEST_FILTER, params._filter );
        (void)commandLine.getArgument( CommandLineArgument::TEST_SOURCE, params._sourceFolder );
        if ( params._sourceFolder.empty() )
            params._sourceFolder = string( defaultSourceFolder );
        if ( excludedTag.empty() == false )
        {
            StringBuilder<constant::buffer::kMax512> filter;
            filter.appendFormat( "%#,-[%#]", params._filter, excludedTag );
            params._filter = string( filter.view() );
        }
        (void)commandLine.getArgument( CommandLineArgument::TEST_SEED, seed );
        (void)commandLine.getArgument( CommandLineArgument::TEST_REPEAT, repeatCount );
        (void)commandLine.getArgument( CommandLineArgument::TEST_REPORT, params._reportPath );
        bool bUpdateSnapshots        = false;
        bool bRecordMissingSnapshots = false;
        (void)commandLine.getArgument( CommandLineArgument::UPDATE_SNAPSHOTS, bUpdateSnapshots );
        (void)commandLine.getArgument( CommandLineArgument::RECORD_MISSING_SNAPSHOTS, bRecordMissingSnapshots );
        if ( bUpdateSnapshots && bRecordMissingSnapshots )
        {
            SW_LOG_ERROR_ID( "Headless.SnapshotFlagsConflict", "--update-snapshots rewrites every snapshot and --record-missing-snapshots only the missing ones - pick one" );
            return false;
        }
        params._snapshotWriteMode = bUpdateSnapshots        ? test::BaselineWriteMode::All
                                  : bRecordMissingSnapshots ? test::BaselineWriteMode::Missing
                                                            : test::BaselineWriteMode::Off;
        (void)commandLine.getArgument( CommandLineArgument::TEST_RUN_DISABLED, params._bRunDisabled );
        (void)commandLine.getArgument( CommandLineArgument::TEST_CHILD_ROLE, params._childRole );
        (void)commandLine.getArgument( CommandLineArgument::TEST_CHILD_ARG, params._childArgument );
        (void)commandLine.getArgument( CommandLineArgument::TEST_ISOLATED_CASE, params._isolatedCase );
        string shard{ "0/1" }; // 주지 않으면 몫 하나(전부)
        (void)commandLine.getArgument( CommandLineArgument::TEST_SHARD, shard );
        if ( test::TestRunner::parseShard( shard, params._shardIndex, params._shardCount ) == false )
        {
            SW_LOG_ERROR_ID( "Headless.TestShardNotI", "--test-shard=%# is not i/n (0 <= i < n)", shard.c_str() );
            return false;
        }
        params._seed          = static_cast<uint32>( seed );
        params._repeatCount   = repeatCount > 0 ? static_cast<uint32>( repeatCount ) : 1u;
        params._pCrashHandler = &engine::getSubsystem<CrashHandler>();
        TestCaseStateSnapshot stateProbe;
        params._onCaseBegin = SW_DELEGATE_METHOD( Delegate<void()>, &TestCaseStateSnapshot::beginCase, &stateProbe );
        params._onCaseEnd   = SW_DELEGATE_METHOD( Delegate<void( vector<string>& )>, &TestCaseStateSnapshot::endCase, &stateProbe );
        return test::TestRunner::run( params );
    }
} // namespace sw
