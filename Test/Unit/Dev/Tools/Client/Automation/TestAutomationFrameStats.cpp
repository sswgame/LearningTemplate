#include "pch.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationFrameStats.h"

#include "Engine/Diagnostics/Profiling/FrameProfileReport.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAutomationFrameStats )

using namespace sw;

SW_TEST_CASE( AutomationFrameStatsTest, SummaryUsesNearestRankPercentiles )
{
    vector<float64> listMillisecond;
    for ( int32 index = 1; index <= 100; ++index )
    {
        listMillisecond.push_back( static_cast<float64>( index ) ); // 1 … 100 ms, 섞이지 않은 순서로도 정렬해 본다
    }
    std::swap( listMillisecond[0], listMillisecond[99] );
    const FrameStatsSummary summary = AutomationFrameStats::summarize( listMillisecond );
    SW_EXPECT_EQUAL( 100u, summary._frameCount );
    SW_EXPECT_NEAR( 50.5, summary._averageMilliseconds, 1e-9 );
    SW_EXPECT_NEAR( 1.0, summary._minMilliseconds, 1e-9 );
    SW_EXPECT_NEAR( 100.0, summary._maxMilliseconds, 1e-9 );
    SW_EXPECT_NEAR( 50.0, summary._p50Milliseconds, 1e-9 );
    SW_EXPECT_NEAR( 95.0, summary._p95Milliseconds, 1e-9 );
    SW_EXPECT_NEAR( 99.0, summary._p99Milliseconds, 1e-9 );
    SW_EXPECT_NEAR( 1000.0 / 50.5, summary._averageFramesPerSecond, 1e-9 );
}

SW_TEST_CASE( AutomationFrameStatsTest, EmptyRecordingIsAllZero )
{
    const FrameStatsSummary summary = AutomationFrameStats::summarize( {} );
    SW_EXPECT_EQUAL( 0u, summary._frameCount );
    SW_EXPECT_NEAR( 0.0, summary._p99Milliseconds, 0.0 );
    SW_REQUIRE_EQUAL( size_t( FrameProfileReport::kWorstFrameCount ), summary._listWorstMilliseconds.size() );
    SW_EXPECT_NEAR( 0.0, summary._listWorstMilliseconds[0], 0.0 );
}

SW_TEST_CASE( AutomationFrameStatsTest, WorstFramesAreLongestFirstAndZeroPadded )
{
    // 끊김을 몇 번까지 허용하는 판정은 가장 긴 프레임 하나가 아니라 여럿을 센다 — 큰 순으로, 늘 같은 수를 싣는다.
    const FrameStatsSummary many = AutomationFrameStats::summarize( { 4.0, 60.0, 8.0, 35.0, 5.0, 6.0, 7.0 } );
    SW_REQUIRE_EQUAL( size_t( FrameProfileReport::kWorstFrameCount ), many._listWorstMilliseconds.size() );
    SW_EXPECT_NEAR( 60.0, many._listWorstMilliseconds[0], 1e-9 );
    SW_EXPECT_NEAR( 35.0, many._listWorstMilliseconds[1], 1e-9 );
    SW_EXPECT_NEAR( 8.0, many._listWorstMilliseconds[2], 1e-9 );
    SW_EXPECT_NEAR( 6.0, many._listWorstMilliseconds[4], 1e-9 );

    const FrameStatsSummary few = AutomationFrameStats::summarize( { 9.0, 12.0 } );
    SW_REQUIRE_EQUAL( size_t( FrameProfileReport::kWorstFrameCount ), few._listWorstMilliseconds.size() );
    SW_EXPECT_NEAR( 12.0, few._listWorstMilliseconds[0], 1e-9 );
    SW_EXPECT_NEAR( 9.0, few._listWorstMilliseconds[1], 1e-9 );
    SW_EXPECT_NEAR( 0.0, few._listWorstMilliseconds[2], 0.0 );
}

SW_TEST_FILE_END()
