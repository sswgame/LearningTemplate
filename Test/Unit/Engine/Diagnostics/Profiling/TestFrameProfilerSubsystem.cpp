// FrameProfilerSubsystem — `parallelFor` 자리별 청크 수가 보고의 카운터 줄로 실리는지.
#include "pch.h"

#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"
#include "Core/Task/ParallelForSiteTable.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestFrameProfilerSubsystem )

using namespace sw;

namespace
{
    /** @brief 자리 하나의 청크 수를 짓습니다. */
    ParallelForSiteStats makeSite( const utf8* pName, uint64 callerChunkCount, uint64 workerChunkCount )
    {
        ParallelForSiteStats site;
        site._pName            = pName;
        site._callerChunkCount = callerChunkCount;
        site._workerChunkCount = workerChunkCount;
        return site;
    }

    /** @brief @p site 를 더하고 프레임 하나를 접습니다. */
    void recordFrame( FrameProfilerSubsystem& profiler, const ParallelForSiteStats& site )
    {
        profiler.beginFrame();
        profiler.addParallelForCounts( span<const ParallelForSiteStats>( &site, 1 ) );
        profiler.endFrame();
    }

    /** @brief 보고에 실린 카운터 @p pName 의 프레임당 합 × 10 입니다. 줄이 없으면 -1 입니다. */
    int64 findCountPerFrameX10( const FrameProfilerSubsystem& profiler, const utf8* pName )
    {
        vector<FrameProfileScopeSummary> listSummary;
        profiler.collectScopeSummaries( listSummary );
        for ( const FrameProfileScopeSummary& summary : listSummary )
        {
            if ( StringUtil::equals( summary._name.c_str(), pName ) )
                return summary._callsPerFrameX10;
        }
        return -1;
    }
} // namespace

/** @brief [FrameProfilerTest] 자리별 청크 수는 부른 스레드와 워커의 카운터 줄로 보고에 실리고, 워커가 돌지 않은 자리에는 워커 줄이 없다 */
SW_TEST_CASE( FrameProfilerTest, ReportsParallelForChunksPerSite )
{
    const unique_ptr<FrameProfilerSubsystem> pProfiler = make_unique<FrameProfilerSubsystem>();
    FrameProfilerEnableRequest               request;
    request.set( *pProfiler, true );

    recordFrame( *pProfiler, makeSite( "Split.cpp:10", 3, 5 ) );
    recordFrame( *pProfiler, makeSite( "Split.cpp:10", 1, 7 ) );
    SW_EXPECT_EQUAL( int64{ 20 }, findCountPerFrameX10( *pProfiler, "Task.CallerChunks.Split.cpp:10" ) );
    SW_EXPECT_EQUAL( int64{ 60 }, findCountPerFrameX10( *pProfiler, "Task.WorkerChunks.Split.cpp:10" ) );

    // 같은 번호가 다른 자리를 가리키면(태스크 매니저가 새로 섰다) 앞 자리의 줄에 섞지 않는다.
    recordFrame( *pProfiler, makeSite( "Serial.cpp:20", 4, 0 ) );
    SW_EXPECT_EQUAL( int64{ 40 }, findCountPerFrameX10( *pProfiler, "Task.CallerChunks.Serial.cpp:20" ) );
    SW_EXPECT_EQUAL( int64{ -1 }, findCountPerFrameX10( *pProfiler, "Task.WorkerChunks.Serial.cpp:20" ) );
    SW_EXPECT_EQUAL( int64{ 20 }, findCountPerFrameX10( *pProfiler, "Task.CallerChunks.Split.cpp:10" ) );
    request.set( *pProfiler, false );
}

/** @brief [FrameProfilerTest] 계측이 꺼져 있으면 자리별 청크 수로 구간을 등록하지 않는다 */
SW_TEST_CASE( FrameProfilerTest, IgnoresParallelForChunksWhileDisabled )
{
    const unique_ptr<FrameProfilerSubsystem> pProfiler = make_unique<FrameProfilerSubsystem>();
    recordFrame( *pProfiler, makeSite( "Split.cpp:10", 3, 5 ) );
    SW_EXPECT_EQUAL( 0u, pProfiler->getScopeCount() );
}

SW_TEST_FILE_END()
