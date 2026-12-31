#include "pch.h"

#include "Dev/Tools/Automation/AutomationFrameStats.h"

#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/Serializer/JSONSerializer.h"
#include "Engine/Diagnostics/Profiling/FrameProfileReport.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerEnableRequest.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestAutomationFrameStats )

using namespace sw;

namespace
{
    /** @struct AutomationFrameStatsTestAccess @brief `AutomationFrameStats` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AutomationFrameStatsTestAccess
    {
        static constexpr const utf8* kRecordFrame = "recordFrame";
        static constexpr const utf8* kSummarize = "summarize";

        static void              recordFrame( AutomationFrameStats& self, float64 milliseconds, const FrameProfilerSubsystem& profiler ) { test::ReflectedMethod<void( float64, const FrameProfilerSubsystem& )>::call( self, kRecordFrame, milliseconds, profiler ); }
        static AutomationFrameStats::Summary summarize( vector<float64> listMillisecond ) { return test::ReflectedMethod<AutomationFrameStats::Summary( vector<float64> )>::callStatic<AutomationFrameStats>( kSummarize, std::move( listMillisecond ) ); }
    };

    struct AutomationFrameStatsTestUtil
    {
        /** @brief 켜진 프로파일러입니다. 칸이 많아 힙에 둡니다. */
        static unique_ptr<FrameProfilerSubsystem> makeProfiler()
        {
            unique_ptr<FrameProfilerSubsystem> pProfiler = make_unique<FrameProfilerSubsystem>();
            FrameProfilerEnableRequest         request;
            request.set( *pProfiler, true ); // 놓지 않는다 — 요청은 프로파일러와 함께 사라진다
            return pProfiler;
        }

        /** @brief 스코프 @p slot 이 @p micro 마이크로초씩 @p calls 번 불린 프레임 하나를 접습니다. */
        static void foldFrame( FrameProfilerSubsystem& profiler, uint32 slot, uint64 micro, uint32 calls )
        {
            profiler.beginFrame();
            for ( uint32 call = 0; call < calls; ++call )
            {
                profiler.addSample( slot, micro * 1000u );
            }
            profiler.endFrame();
        }
    };
    using Util = AutomationFrameStatsTestUtil;
} // namespace

SW_TEST_CASE( AutomationFrameStatsTest, SummaryUsesNearestRankPercentiles )
{
    vector<float64> listMillisecond;
    for ( int32 index = 1; index <= 100; ++index )
    {
        listMillisecond.push_back( static_cast<float64>( index ) ); // 1 … 100 ms, 섞이지 않은 순서로도 정렬해 본다
    }
    std::swap( listMillisecond[0], listMillisecond[99] );
    const AutomationFrameStats::Summary summary = AutomationFrameStatsTestAccess::summarize( listMillisecond );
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
    const AutomationFrameStats::Summary summary = AutomationFrameStatsTestAccess::summarize( {} );
    SW_EXPECT_EQUAL( 0u, summary._frameCount );
    SW_EXPECT_NEAR( 0.0, summary._p99Milliseconds, 0.0 );
    SW_REQUIRE_EQUAL( size_t( FrameProfileReport::kWorstFrameCount ), summary._listWorstMilliseconds.size() );
    SW_EXPECT_NEAR( 0.0, summary._listWorstMilliseconds[0], 0.0 );
}

SW_TEST_CASE( AutomationFrameStatsTest, WorstFramesAreLongestFirstAndZeroPadded )
{
    // 끊김을 몇 번까지 허용하는 판정은 가장 긴 프레임 하나가 아니라 여럿을 센다 — 큰 순으로, 늘 같은 수를 싣는다.
    const AutomationFrameStats::Summary many = AutomationFrameStatsTestAccess::summarize( { 4.0, 60.0, 8.0, 35.0, 5.0, 6.0, 7.0 } );
    SW_REQUIRE_EQUAL( size_t( FrameProfileReport::kWorstFrameCount ), many._listWorstMilliseconds.size() );
    SW_EXPECT_NEAR( 60.0, many._listWorstMilliseconds[0], 1e-9 );
    SW_EXPECT_NEAR( 35.0, many._listWorstMilliseconds[1], 1e-9 );
    SW_EXPECT_NEAR( 8.0, many._listWorstMilliseconds[2], 1e-9 );
    SW_EXPECT_NEAR( 6.0, many._listWorstMilliseconds[4], 1e-9 );

    const AutomationFrameStats::Summary few = AutomationFrameStatsTestAccess::summarize( { 9.0, 12.0 } );
    SW_REQUIRE_EQUAL( size_t( FrameProfileReport::kWorstFrameCount ), few._listWorstMilliseconds.size() );
    SW_EXPECT_NEAR( 12.0, few._listWorstMilliseconds[0], 1e-9 );
    SW_EXPECT_NEAR( 9.0, few._listWorstMilliseconds[1], 1e-9 );
    SW_EXPECT_NEAR( 0.0, few._listWorstMilliseconds[2], 0.0 );
}

// 구간의 스코프 표는 가장 긴 프레임의 것이다 — 그 뒤 프레임의 값이 덮거나, 그 프레임에 불리지 않은 스코프가 실리면 끊김의 원인을 잘못 가리킨다.
SW_TEST_CASE( AutomationFrameStatsTest, WorstFrameKeepsItsScopeTable )
{
    const unique_ptr<FrameProfilerSubsystem> pProfiler = Util::makeProfiler();
    const uint32                             slowSlot  = pProfiler->registerScope( "Test.Load" );
    const uint32                             tickSlot  = pProfiler->registerScope( "Test.Tick" );
    AutomationFrameStats                     stats;
    stats.begin();
    Util::foldFrame( *pProfiler, tickSlot, 1000, 1 );
    AutomationFrameStatsTestAccess::recordFrame( stats, 5.0, *pProfiler );
    Util::foldFrame( *pProfiler, slowSlot, 26000, 2 );
    AutomationFrameStatsTestAccess::recordFrame( stats, 60.0, *pProfiler );
    Util::foldFrame( *pProfiler, tickSlot, 3000, 1 );
    AutomationFrameStatsTestAccess::recordFrame( stats, 7.0, *pProfiler );

    AutomationFrameStats::Summary summary;
    SW_REQUIRE_TRUE( stats.end( summary ) );
    SW_EXPECT_EQUAL( 3u, summary._frameCount );
    SW_EXPECT_NEAR( 60.0, summary._maxMilliseconds, 1e-9 );
    SW_REQUIRE_EQUAL( size_t{ 1 }, summary._listWorstFrameScope.size() );
    SW_EXPECT_EQUAL( string( "Test.Load" ), string( summary._listWorstFrameScope[0]._pName ) );
    SW_EXPECT_EQUAL( uint64{ 52000000 }, summary._listWorstFrameScope[0]._nanos );
    SW_EXPECT_EQUAL( uint64{ 2 }, summary._listWorstFrameScope[0]._calls );

    // 다음 구간은 앞 구간의 가장 긴 프레임을 물려받지 않는다.
    stats.begin();
    Util::foldFrame( *pProfiler, tickSlot, 3000, 1 );
    AutomationFrameStatsTestAccess::recordFrame( stats, 7.0, *pProfiler );
    SW_REQUIRE_TRUE( stats.end( summary ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, summary._listWorstFrameScope.size() );
    SW_EXPECT_EQUAL( string( "Test.Tick" ), string( summary._listWorstFrameScope[0]._pName ) );
}

// 구간 동안 워커들이 놀던 시간은 프레임 · 창 전체에 쌓이고, 창 요약은 그것을 구간 시간으로 나눈 평균 워커 수다.
SW_TEST_CASE( AutomationFrameStatsTest, ScopeSummaryAveragesIdleWorkers )
{
    const unique_ptr<FrameProfilerSubsystem> pProfiler = Util::makeProfiler();
    const uint32                             slot      = pProfiler->registerScope( "Test.Join" );
    pProfiler->beginFrame();
    pProfiler->addSample( slot, 1000, 5000 );
    pProfiler->addSample( slot, 1000, 3000 );
    pProfiler->endFrame();
    SW_EXPECT_EQUAL( uint64{ 8000 }, pProfiler->getLastFrameIdleWorkerNanos( slot ) );
    pProfiler->beginFrame();
    pProfiler->addSample( slot, 2000 );
    pProfiler->endFrame();
    SW_EXPECT_EQUAL( uint64{ 0 }, pProfiler->getLastFrameIdleWorkerNanos( slot ) );

    const auto readIdleWorkersX10 = [&pProfiler]()
    {
        vector<FrameProfileScopeSummary> listSummary;
        pProfiler->collectScopeSummaries( listSummary );
        for ( const FrameProfileScopeSummary& summary : listSummary )
        {
            if ( summary._name == "Test.Join" )
                return summary._idleWorkersX10;
        }
        return int64{ -1 };
    };
    SW_EXPECT_EQUAL( int64{ 20 }, readIdleWorkersX10() ); // 8000 / 4000 = 2.0

    // 워밍업을 버린 뒤의 창은 앞 창의 유휴를 물려받지 않는다.
    pProfiler->reset();
    pProfiler->beginFrame();
    pProfiler->addSample( slot, 1000, 1000 );
    pProfiler->endFrame();
    SW_EXPECT_EQUAL( int64{ 10 }, readIdleWorkersX10() );
}

// 요약의 평균 · 백분위는 구간이 돈 프레임만의 값이다. 돈 프레임 수가 없으면 드문 끊김을 매 프레임 비용으로 읽는다.
SW_TEST_CASE( AutomationFrameStatsTest, ScopeSummaryCountsOnlyFramesTheScopeRan )
{
    const unique_ptr<FrameProfilerSubsystem> pProfiler = Util::makeProfiler();
    const uint32                             slot      = pProfiler->registerScope( "Test.Rare" );
    for ( uint32 frameIndex = 0; frameIndex < 10; ++frameIndex )
    {
        Util::foldFrame( *pProfiler, slot, 4000, frameIndex % 5 == 0 ? 1u : 0u );
    }

    vector<FrameProfileScopeSummary> listSummary;
    pProfiler->collectScopeSummaries( listSummary );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listSummary.size() );
    SW_EXPECT_EQUAL( int64{ 2 }, listSummary[0]._sampledFrames );
    SW_EXPECT_EQUAL( int64{ 4000 }, listSummary[0]._avgMicro );
}

// 꺼진 프로파일러에는 앞서 켜져 있던 때의 마지막 프레임 값이 남아 있다. 그것을 이 구간의 프레임으로 싣지 않는다.
SW_TEST_CASE( AutomationFrameStatsTest, WorstFrameTableIsEmptyWhileProfilerIsOff )
{
    const unique_ptr<FrameProfilerSubsystem> pProfiler = make_unique<FrameProfilerSubsystem>();
    FrameProfilerEnableRequest               request;
    request.set( *pProfiler, true );
    Util::foldFrame( *pProfiler, pProfiler->registerScope( "Test.Load" ), 26000, 1 );
    request.set( *pProfiler, false );

    AutomationFrameStats stats;
    stats.begin();
    AutomationFrameStatsTestAccess::recordFrame( stats, 60.0, *pProfiler );
    AutomationFrameStats::Summary summary;
    SW_REQUIRE_TRUE( stats.end( summary ) );
    SW_EXPECT_NEAR( 60.0, summary._maxMilliseconds, 1e-9 );
    SW_EXPECT_TRUE( summary._listWorstFrameScope.empty() );
}

// 구간 기록의 스코프 줄은 창 전체 보고의 줄과 같은 칸이다(읽는 스크립트가 한 벌이다). 손으로 쓴 줄을 리플렉션이 쓴 줄과 견준다 — `FrameProfileScopeSummary` 의 칸이 바뀌면 진다.
SW_TEST_CASE( AutomationFrameStatsTest, JSONScopeRowsMatchReportRows )
{
    AutomationFrameStats::Summary summary;
    summary._frameCount      = 3;
    summary._maxMilliseconds = 60.0;
    summary._p50Milliseconds = 7.0;
    summary._listWorstFrameScope.push_back( FrameStatsScopeSample{ "Test.Load", 52000999, 2, 520009990 } );

    JSONDocument written;
    SW_REQUIRE_TRUE( written.parse( AutomationFrameStats::toJSON( summary, "kit_test.json" ) ) );
    const optional<float64> maxMilliseconds = written.getRoot().get( "maxMs" ).read<float64>();
    SW_REQUIRE_TRUE( maxMilliseconds.has_value() );
    SW_EXPECT_NEAR( 60.0, *maxMilliseconds, 1e-9 );
    const JSONValue rows = written.getRoot().get( "worstFrameScopes" );
    SW_REQUIRE_EQUAL( size_t{ 1 }, rows.size() );

    FrameProfileScopeSummary row;
    row._name             = "Test.Load";
    row._sampledFrames    = 1;
    row._avgMicro         = 52000;
    row._p50Micro         = 52000;
    row._p99Micro         = 52000;
    row._minMicro         = 52000;
    row._maxMicro         = 52000;
    row._callsPerFrameX10 = 20;
    row._idleWorkersX10   = 100;
    JSONDocument reflected;
    JSONSerializer::writeObject( reflected.makeObject(), &row, *FrameProfileScopeSummary::StaticType() );
    SW_EXPECT_EQUAL( reflected.getRoot().describe(), rows.at( 0 ).describe() );

    // 표가 비어도 칸은 있다(읽는 쪽은 칸이 없으면 읽기 결함으로 본다).
    JSONDocument empty;
    SW_REQUIRE_TRUE( empty.parse( AutomationFrameStats::toJSON( AutomationFrameStats::Summary{}, "kit_test.json" ) ) );
    SW_EXPECT_TRUE( empty.getRoot().get( "worstFrameScopes" ).isArray() );
    SW_EXPECT_EQUAL( size_t{ 0 }, empty.getRoot().get( "worstFrameScopes" ).size() );
}

SW_TEST_FILE_END()
