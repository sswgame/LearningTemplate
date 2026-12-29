/**
 * @file TestProfilerExportBench.cpp
 * @brief 프로파일러 내보내기의 수에 따라 느는 자리입니다 — 타임라인 사건 10 만 · 100 만의 트레이스 JSON, 자원 10 만 개의 메모리 스냅숏 찍기와 CSV 쓰기.
 *        시간 문턱은 두지 않고 값을 로그(`ProfilerExportBenchTest.*`)로 남긴다.
 * @details 재는 법: Release 에서 `App --test --test-run-disabled --test-filter=ProfilerExportBenchTest.*` 5 번, 줄마다 중앙값.
 *          스냅숏의 태그 시트는 할당 수가 아니라 태그 수만큼 줄을 내므로(통계를 읽기만 한다) 수에 따라 느는 몫은 GPU 자원 시트로 잰다.
 */
#include "pch.h"

#include "Core/Diagnostics/MemoryProfiler.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Tools/Profiling/Memory/MemorySnapshot.h"
#include "Dev/Tools/Profiling/Memory/MemorySnapshotExport.h"
#include "Dev/Tools/Profiling/Memory/MemorySnapshotSources.h"
#include "Dev/Tools/Profiling/ProfilerTraceFile.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIMemoryTracker.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Tools/Profiling/Memory/MemorySnapshotSourcesTestAccess.h"

#if !defined( SW_SHIPPING )

SW_TEST_FILE_BEGIN( TestProfilerExportBench )

using namespace sw;

namespace
{
    struct ProfilerExportBenchInternal
    {
        static constexpr uint32 kThreadCount    = 8;
        static constexpr uint32 kSlotCount      = 64;
        static constexpr uint32 kEventsPerFrame = 1000;

        /** @brief 스레드 여덟에 고루 든 사건 @p eventCount 개를 트레이스 JSON 으로 바꾸는 시간을 로그로 남깁니다. 글이 나왔으면 true 입니다. */
        static bool measureTrace( uint32 eventCount )
        {
            const uint32                   threadEventCount = eventCount / kThreadCount;
            vector<ProfilerTimelineThread> listThread( kThreadCount );
            for ( uint32 threadIndex = 0; threadIndex < kThreadCount; ++threadIndex )
            {
                StringBuilder<constant::buffer::kMax32> threadName;
                threadName.appendFormat( "Worker %#", threadIndex );
                listThread[threadIndex]._name = threadName.toString();
                listThread[threadIndex]._listEvent.reserve( threadEventCount );
                for ( uint32 index = 0; index < threadEventCount; ++index )
                {
                    const uint64 beginNanos = 1000 + static_cast<uint64>( index ) * 1000;
                    listThread[threadIndex]._listEvent.push_back( { beginNanos, beginNanos + 700, index % kSlotCount, 0 } );
                }
            }
            vector<uint64> listFrameBegin;
            for ( uint32 index = 0; index < threadEventCount; index += kEventsPerFrame )
            {
                listFrameBegin.push_back( 1000 + static_cast<uint64>( index ) * 1000 );
            }
            vector<string> listSlotName;
            for ( uint32 slot = 0; slot < kSlotCount; ++slot )
            {
                StringBuilder<constant::buffer::kMax32> slotName;
                slotName.appendFormat( "GT.Bench.slot%#", slot );
                listSlotName.push_back( slotName.toString() );
            }
            ProfilerTraceMeta meta;
            meta._processName = "Bench";

            const Stopwatch watch;
            const string    json = ProfilerTraceFile::makeTraceJSON( listThread, listFrameBegin, listSlotName, meta );
            SW_LOG_INFO_ID( "ProfilerExportBenchTest.TraceJSONCost", "%# events: %# us (%# bytes)", threadEventCount * kThreadCount, watch.getElapsed().toMicroseconds(), json.size() );
            return json.empty() == false;
        }

        /** @brief GPU 자원 @p bufferCount 개를 든 추적기와 지금 할당 프로파일러의 스냅숏을 찍고 CSV 로 쓰는 시간을 로그로 남깁니다. 줄 수가 맞고 파일을 썼으면 true 입니다. */
        static bool measureSnapshot( uint32 bufferCount )
        {
            RHIMemoryTracker tracker;
            for ( uint32 index = 0; index < bufferCount; ++index )
            {
                tracker.recordAllocation( RHIMemoryKey::makeBuffer( RHIBufferHandle{ index + 1 } ), RHIMemoryType::Buffer, 1024 );
            }
            MemorySnapshotSources sources{};
            sources._pProfiler      = engine::EngineScopeUtil::findSubsystem<MemoryProfiler>();
            sources._pGPUTracker    = &tracker;
            sources._gpuBackendName = "Bench";

            const Stopwatch      collectWatch;
            const MemorySnapshot snapshot      = MemorySnapshotSourcesTestAccess::collect( sources, "bench", "local" );
            const int64          collectMicros = collectWatch.getElapsed().toMicroseconds();

            StringBuilder<constant::buffer::kMax64> folderName;
            folderName.appendFormat( "Snapshot%#", bufferCount );
            const AbsolutePath folder = test::TestRunner::makeScratchPath( folderName.view() );
            if ( FileUtil::ensureFolderExists( folder ).has_value() == false )
                return false;
            const Stopwatch                    writeWatch;
            const expected<MemorySnapshotExport::Result> written = MemorySnapshotExport::writeSnapshot( snapshot, folder );
            SW_LOG_INFO_ID( "ProfilerExportBenchTest.MemorySnapshotCost", "%# resources, %# tag rows: collect %# us / write CSV %# us", bufferCount,
                            snapshot.getSheet( MemorySheetType::Tags )._listRow.size(), collectMicros, writeWatch.getElapsed().toMicroseconds() );
            return written.has_value() && snapshot.getSheet( MemorySheetType::GPUResources )._listRow.size() == bufferCount;
        }
    };
} // namespace

/** @brief [ProfilerExportBenchTest] 타임라인 사건 10 만 · 100 만 개의 트레이스 JSON 변환(`ProfilerTraceFile::makeTraceJSON`) 비용입니다. */
SW_TEST_CASE( ProfilerExportBenchTest, TraceJSONCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = ProfilerExportBenchInternal;
    SW_EXPECT_TRUE( Internal::measureTrace( 100000 ) );
    SW_EXPECT_TRUE( Internal::measureTrace( 1000000 ) );
}

/** @brief [ProfilerExportBenchTest] 자원 1 천 · 10 만 개의 메모리 스냅숏 찍기와 CSV 쓰기 비용입니다. */
SW_TEST_CASE( ProfilerExportBenchTest, MemorySnapshotCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = ProfilerExportBenchInternal;
    SW_EXPECT_TRUE( Internal::measureSnapshot( 1000 ) );
    SW_EXPECT_TRUE( Internal::measureSnapshot( 100000 ) );
}

SW_TEST_FILE_END()

#endif
