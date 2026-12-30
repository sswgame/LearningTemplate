#include "pch.h"

#include "Core/String/StringUtil.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Diagnostics/Profiling/ProfileStatGroup.h"
#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHITimestampFrame.h"
#include "Engine/Rendering/Renderer/Frame/Timeline/GPUFrameTimer.h"
#include "Engine/Rendering/Renderer/Frame/Timeline/GPUPassTimeline.h"
#include "Engine/Rendering/Renderer/Frame/Timeline/GPUTimelineExporter.h"
#include "Engine/Rendering/Renderer/Frame/Timeline/GPUTimestampSlotLayout.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderGraphPassDesc.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestGPUPassTimeline )

using namespace sw;

namespace
{
    /** @struct GPUPassTimelineTestAccess @brief `GPUPassTimeline` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GPUPassTimelineTestAccess
    {
        static constexpr const utf8* kReportFrame = "reportFrame";

        static void reportFrame( GPUPassTimeline& self, const RHITimestampFrame& frame, const vector<RenderGraphPassDesc>& listPass, const vector<RenderGraphPassDesc>& listFramePass ) { test::ReflectedMethod<void( const RHITimestampFrame&, const vector<RenderGraphPassDesc>&, const vector<RenderGraphPassDesc>& )>::call( self, kReportFrame, frame, listPass, listFramePass ); }

        /** @brief 패스 @p passName 의 GPU 패스 구간이 지난 프레임에 받은 시간(ms)입니다. 그 구간이 없으면 비어 있다. */
        static optional<float64> findPassMilliseconds( const FrameProfilerSubsystem& profiler, string_view passName )
        {
            const string scopeName = GPUPassTimeline::makePassScopeName( passName );
            for ( uint32 slot = 0; slot < profiler.getScopeCount(); ++slot )
            {
                if ( profiler.findScopeGroup( slot ) == &ProfileStatGroup::kGPUPass && StringUtil::equals( profiler.findScopeName( slot ), scopeName.c_str() ) )
                    return profiler.getLastFrameMilliseconds( slot );
            }
            return nullopt;
        }
    };
} // namespace

/** @brief [GPUPassTimelineTest] 칸 배치: 뷰 패스 쌍 · 프레임 패스 쌍 · 예약 셋이 겹치지 않고, 측정 칸 밖의 프레임 패스는 칸이 없다. */
SW_TEST_CASE( GPUPassTimelineTest, SlotLayoutDoesNotOverlap )
{
    const uint32 lastViewSlot = GPUTimestampSlotLayout::kTimedPassCapacity * 2u - 1u;
    const uint32 firstFrame   = GPUTimestampSlotLayout::findFramePassSlot( 0 );
    const uint32 lastFrame    = GPUTimestampSlotLayout::findFramePassSlot( GPUTimestampSlotLayout::kTimedFramePassCapacity - 1u ) + 1u;
    SW_EXPECT_TRUE( firstFrame > lastViewSlot );
    SW_EXPECT_TRUE( lastFrame <= GPUTimestampSlotLayout::kReservedSlotBegin );
    SW_EXPECT_EQUAL( GPUTimestampSlotLayout::findFramePassSlot( 1 ), firstFrame + 2u );
    SW_EXPECT_EQUAL( GPUTimestampSlotLayout::findFramePassSlot( GPUTimestampSlotLayout::kTimedFramePassCapacity ), constant::InvalidIndex::kUint32 );
    SW_EXPECT_TRUE( GPUTimestampSlotLayout::kFrameBegin < constant::render::kMaxGPUTimestampSlot );
}

/** @brief [GPUPassTimelineTest] 슬롯 비트 집합: 64 를 넘는 칸도 서고, 빈 집합은 any 가 거짓이다. */
SW_TEST_CASE( GPUPassTimelineTest, SlotMaskCrossesWords )
{
    GPUTimestampSlotMask mask;
    SW_EXPECT_FALSE( mask.any() );
    mask.set( 100u );
    SW_EXPECT_TRUE( mask.any() );
    SW_EXPECT_TRUE( mask.test( 100u ) );
    SW_EXPECT_FALSE( mask.test( 36u ) ); // 같은 단어 자리(100 - 64)의 첫 단어 비트가 아니다
    SW_EXPECT_FALSE( mask.test( constant::render::kMaxGPUTimestampSlot ) );

    GPUTimestampSlotAtomicMask atomicMask;
    atomicMask.set( 3u );
    atomicMask.set( 127u );
    const GPUTimestampSlotMask loaded = atomicMask.load();
    SW_EXPECT_TRUE( loaded.test( 3u ) && loaded.test( 127u ) );
    atomicMask.clear();
    SW_EXPECT_FALSE( atomicMask.load().any() );
}

/** @brief [GPUPassTimelineTest] 프레임 패스의 칸 쌍이 GPU 패스 구간(`ProfileStatGroup::kGPUPass`)이 된다(gpu.timings · 렌더 디버거가 읽는다). 기록되지 않은 칸 쌍은 구간이 없다. */
SW_TEST_CASE( GPUPassTimelineTest, ReportsFramePassSpans )
{
    unique_ptr<FrameProfilerSubsystem> pProfiler = make_unique<FrameProfilerSubsystem>();
    FrameProfilerEnableRequest         request;
    request.set( *pProfiler, true );
    GPUPassTimeline timeline;
    timeline.linkProfiler( pProfiler.get() );

    vector<RenderGraphPassDesc> listPass( 1 );
    listPass[0]._name = "Shadow";
    vector<RenderGraphPassDesc> listFramePass( 2 );
    listFramePass[0]._name = "Cull";
    listFramePass[1]._name = "Grid";

    RHITimestampFrame frame;
    frame._listMicro.assign( constant::render::kMaxGPUTimestampSlot, -1.0f );
    frame._listMicro[0]            = 100.0f; // Shadow 100 ~ 400 us
    frame._listMicro[1]            = 400.0f;
    const uint32 cullSlot       = GPUTimestampSlotLayout::findFramePassSlot( 0 );
    frame._listMicro[cullSlot]     = 10.0f; // Cull 10 ~ 60 us
    frame._listMicro[cullSlot + 1] = 60.0f;
    GPUPassTimelineTestAccess::reportFrame( timeline, frame, listPass, listFramePass );
    pProfiler->endFrame();

    SW_EXPECT_NEAR( 0.05, GPUPassTimelineTestAccess::findPassMilliseconds( *pProfiler, "Cull" ).value_or( -1.0 ), 1e-6 );
    SW_EXPECT_NEAR( 0.3, GPUPassTimelineTestAccess::findPassMilliseconds( *pProfiler, "Shadow" ).value_or( -1.0 ), 1e-6 );
    // Grid 는 칸이 기록되지 않았다 — 구간은 등록됐지만 시간이 0 이다.
    SW_EXPECT_NEAR( 0.0, GPUPassTimelineTestAccess::findPassMilliseconds( *pProfiler, "Grid" ).value_or( 0.0 ), 0.0 );
}

/** @brief [GPUPassTimelineTest] 컴퓨트 큐 프레임 패스는 그래픽스 큐 패스와 겹친 시간을 따로 낸다. 패스 시간은 그대로이고 그래픽스 큐 패스는 겹침 구간이 없다. */
SW_TEST_CASE( GPUPassTimelineTest, ReportsAsyncPassGraphicsOverlap )
{
    unique_ptr<FrameProfilerSubsystem> pProfiler = make_unique<FrameProfilerSubsystem>();
    FrameProfilerEnableRequest         request;
    request.set( *pProfiler, true );
    GPUPassTimeline timeline;
    timeline.linkProfiler( pProfiler.get() );

    vector<RenderGraphPassDesc> listPass( 2 );
    listPass[0]._name = "Shadow";
    listPass[1]._name = "Opaque";
    vector<RenderGraphPassDesc> listFramePass( 2 );
    listFramePass[0]._name = "Cull";
    listFramePass[1]._name = "Grid";

    RHITimestampFrame frame;
    frame._listMicro.assign( constant::render::kMaxGPUTimestampSlot, -1.0f );
    frame._listMicro[0]            = 100.0f; // Shadow 100 ~ 300 us
    frame._listMicro[1]            = 300.0f;
    frame._listMicro[2]            = 400.0f; // Opaque 400 ~ 900 us
    frame._listMicro[3]            = 900.0f;
    const uint32 cullSlot       = GPUTimestampSlotLayout::findFramePassSlot( 0 );
    frame._listMicro[cullSlot]     = 0.0f; // Cull(그래픽스) 0 ~ 50 us
    frame._listMicro[cullSlot + 1] = 50.0f;
    const uint32 gridSlot       = GPUTimestampSlotLayout::findFramePassSlot( 1 );
    frame._listMicro[gridSlot]     = 200.0f; // Grid(컴퓨트) 200 ~ 500 us: Shadow 와 100, Opaque 와 100
    frame._listMicro[gridSlot + 1] = 500.0f;
    frame._computeQueueMask.set( gridSlot );
    frame._computeQueueMask.set( gridSlot + 1u );
    GPUPassTimelineTestAccess::reportFrame( timeline, frame, listPass, listFramePass );
    pProfiler->endFrame();

    SW_EXPECT_NEAR( 0.3, GPUPassTimelineTestAccess::findPassMilliseconds( *pProfiler, "Grid" ).value_or( -1.0 ), 1e-6 );
    SW_EXPECT_NEAR( 0.2, GPUPassTimelineTestAccess::findPassMilliseconds( *pProfiler, "Grid (graphics overlap)" ).value_or( -1.0 ), 1e-6 );
    SW_EXPECT_FALSE( GPUPassTimelineTestAccess::findPassMilliseconds( *pProfiler, "Cull (graphics overlap)" ).has_value() );
}

/** @brief [GPUPassTimelineTest] 바쁜 시간은 그래픽스 제출 조각 사이의 빈 구간을 빼고, 그 안에서 비동기 컴퓨트가 돈 시간은 남긴다. */
SW_TEST_CASE( GPUPassTimelineTest, BusyTimeSkipsQueueGaps )
{
    vector<float32> listMicro( constant::render::kMaxGPUTimestampSlot, -1.0f );
    SW_EXPECT_NEAR( 100.0f, GPUFrameTimer::measureBusyMicro( listMicro, 0.0f, 100.0f ), 1e-3f ); // 적힌 구간이 없으면 전체

    listMicro[GPUTimestampSlotLayout::kQueueGapSlotBegin]      = 20.0f;
    listMicro[GPUTimestampSlotLayout::kQueueGapSlotBegin + 1u] = 60.0f;
    SW_EXPECT_NEAR( 60.0f, GPUFrameTimer::measureBusyMicro( listMicro, 0.0f, 100.0f ), 1e-3f );

    listMicro[GPUTimestampSlotLayout::kAsyncSpanSlotBegin]      = 10.0f; // 빈 구간과 겹치는 것은 20 ~ 35
    listMicro[GPUTimestampSlotLayout::kAsyncSpanSlotBegin + 1u] = 35.0f;
    SW_EXPECT_NEAR( 75.0f, GPUFrameTimer::measureBusyMicro( listMicro, 0.0f, 100.0f ), 1e-3f );
    // 구간 밖의 빈 구간은 빼지 않는다.
    SW_EXPECT_NEAR( 30.0f, GPUFrameTimer::measureBusyMicro( listMicro, 70.0f, 100.0f ), 1e-3f );
}

namespace
{
    /** @brief GPU 구간 열고 닫기를 깊이와 함께 적어 두는 출력입니다. */
    class RecordingGPUTimeline final : public IProfilerGPUTimeline
    {
    public:
        struct Zone
        {
            const ProfileZoneSite* _pSite;
            uint32                 _gpuContext;
            uint32                 _depth;
            int64                  _beginNanos;
            int64                  _endNanos;
        };

        vector<Zone>   _listZone;
        vector<size_t> _listOpenZone; ///< 열린 구간의 `_listZone` 번호(안쪽이 뒤)
        uint32         _contextCount{ 0 };
        uint32         _depth{ 0 };

        uint32 createGPUContext( RHIBackend, const utf8*, int64 ) override { return _contextCount++; }
        void   syncGPUClock( uint32, int64 ) override {}
        void   beginGPUZone( uint32 gpuContext, const ProfileZoneSite& site, int64 gpuBeginNanos ) override
        {
            _listOpenZone.push_back( _listZone.size() );
            _listZone.push_back( Zone{ &site, gpuContext, _depth, gpuBeginNanos, gpuBeginNanos } );
            ++_depth;
        }
        void endGPUZone( uint32, int64 gpuEndNanos ) override
        {
            --_depth;
            _listZone[_listOpenZone.back()]._endNanos = gpuEndNanos;
            _listOpenZone.pop_back();
        }
    };
} // namespace

/** @brief [GPUPassTimelineTest] Tracy 내보내기: 프레임 패스는 프레임 그래프(Compute) 구간의 자식으로, 뷰 패스는 그 형제로 나간다. */
SW_TEST_CASE( GPUPassTimelineTest, ExportNestsFramePassesUnderCompute )
{
    const ProfileZoneSite frameSite{ "Frame", "", "", 0, 0 };
    const ProfileZoneSite computeSite{ "Compute", "", "", 1, 0 };
    const ProfileZoneSite viewPassSite{ "Opaque", "", "", 2, 0 };
    const ProfileZoneSite framePassSite{ "Culling", "", "", 3, 0 };

    RHITimestampFrame frame;
    frame._listMicro.assign( constant::render::kMaxGPUTimestampSlot, -1.0f );
    frame._listMicro[GPUTimestampSlotLayout::kFrameBegin]   = 0.0f;
    frame._listMicro[GPUTimestampSlotLayout::kComputeBegin] = 1.0f;
    frame._listMicro[GPUTimestampSlotLayout::kComputeEnd]   = 10.0f;
    const uint32 framePassSlot                           = GPUTimestampSlotLayout::findFramePassSlot( 0 );
    frame._listMicro[framePassSlot]                         = 2.0f;
    frame._listMicro[framePassSlot + 1u]                    = 5.0f;
    frame._listMicro[0]                                     = 11.0f; // 뷰 패스 0
    frame._listMicro[1]                                     = 20.0f;

    RecordingGPUTimeline backend;
    GPUTimelineExporter  exporter;
    SW_EXPECT_TRUE( exporter.openContext( backend, RHIBackend::Vulkan, "test", nullptr, &backend, 0 ) );
    const vector<const ProfileZoneSite*> listPassSite{ &viewPassSite };
    const vector<const ProfileZoneSite*> listFramePassSite{ &framePassSite };
    SW_EXPECT_EQUAL( exporter.exportFrame( backend, frame, frameSite, computeSite, listPassSite, listFramePassSite ), 4u );

    SW_EXPECT_EQUAL( backend._depth, 0u );
    SW_EXPECT_EQUAL( backend._listZone.size(), size_t{ 4 } );
    if ( backend._listZone.size() != 4 )
        return;
    SW_EXPECT_TRUE( backend._listZone[0]._pSite == &frameSite );
    SW_EXPECT_TRUE( backend._listZone[1]._pSite == &computeSite );
    SW_EXPECT_EQUAL( backend._listZone[1]._depth, 1u );
    SW_EXPECT_TRUE( backend._listZone[2]._pSite == &framePassSite );
    SW_EXPECT_EQUAL( backend._listZone[2]._depth, 2u );
    SW_EXPECT_TRUE( backend._listZone[3]._pSite == &viewPassSite );
    SW_EXPECT_EQUAL( backend._listZone[3]._depth, 1u );
}

/**
 * @brief [GPUPassTimelineTest] 프레임 그래프 구간이 기록되지 않은 프레임의 프레임 패스는 프레임 구간 바로 아래로 나간다
 * @details 변이: 부모가 없을 때 자식을 버리면 낸 구간이 0 이고 그 프레임의 컬링 구간이 뷰어에서 빠진다.
 */
SW_TEST_CASE( GPUPassTimelineTest, ExportKeepsFramePassesWithoutFrameGraphSpan )
{
    const ProfileZoneSite frameSite{ "Frame", "", "", 0, 0 };
    const ProfileZoneSite computeSite{ "Compute", "", "", 1, 0 };
    const ProfileZoneSite framePassSite{ "Culling", "", "", 3, 0 };

    RHITimestampFrame frame;
    frame._listMicro.assign( constant::render::kMaxGPUTimestampSlot, -1.0f );
    const uint32 framePassSlot        = GPUTimestampSlotLayout::findFramePassSlot( 0 );
    frame._listMicro[framePassSlot]      = 2.0f;
    frame._listMicro[framePassSlot + 1u] = 5.0f;

    RecordingGPUTimeline backend;
    GPUTimelineExporter  exporter;
    SW_REQUIRE_TRUE( exporter.openContext( backend, RHIBackend::Vulkan, "test", nullptr, &backend, 0 ) );
    const vector<const ProfileZoneSite*> listPassSite{};
    const vector<const ProfileZoneSite*> listFramePassSite{ &framePassSite };
    SW_EXPECT_EQUAL( 2u, exporter.exportFrame( backend, frame, frameSite, computeSite, listPassSite, listFramePassSite ) );
    SW_EXPECT_EQUAL( 0u, backend._depth );
    SW_REQUIRE_EQUAL( size_t{ 2 }, backend._listZone.size() );
    SW_EXPECT_TRUE( backend._listZone[0]._pSite == &frameSite );
    SW_EXPECT_TRUE( backend._listZone[1]._pSite == &framePassSite );
    SW_EXPECT_EQUAL( 1u, backend._listZone[1]._depth );
    SW_EXPECT_EQUAL( int64{ 2000 }, backend._listZone[1]._beginNanos );
    SW_EXPECT_EQUAL( int64{ 5000 }, backend._listZone[1]._endNanos );
}

/**
 * @brief [GPUPassTimelineTest] 비동기 컴퓨트 큐의 프레임 패스가 그래픽스 큐 패스와 겹치면 컴퓨트 큐 줄에 나가고, 두 줄 모두 제 길이를 지킨다
 * @details 한 트리에 담으면 뒤에 시작한 그래픽스 패스가 컴퓨트 패스의 끝으로 잘려 길이 0 이 되고, 프레임 그래프 구간 뒤에 끝난 컴퓨트 패스도 그 끝에서 잘린다.
 */
SW_TEST_CASE( GPUPassTimelineTest, ExportKeepsOverlappingComputeQueuePass )
{
    const ProfileZoneSite frameSite{ "Frame", "", "", 0, 0 };
    const ProfileZoneSite computeSite{ "Compute", "", "", 1, 0 };
    const ProfileZoneSite asyncSite{ "Particles", "", "", 2, 0 };
    const ProfileZoneSite cullSite{ "Culling", "", "", 3, 0 };

    RHITimestampFrame frame;
    frame._listMicro.assign( constant::render::kMaxGPUTimestampSlot, -1.0f );
    frame._listMicro[GPUTimestampSlotLayout::kFrameBegin]   = 0.0f;
    frame._listMicro[GPUTimestampSlotLayout::kComputeBegin] = 1.0f;
    frame._listMicro[GPUTimestampSlotLayout::kComputeEnd]   = 10.0f;
    const uint32 asyncSlot                               = GPUTimestampSlotLayout::findFramePassSlot( 0 );
    const uint32 cullSlot                                = GPUTimestampSlotLayout::findFramePassSlot( 1 );
    frame._listMicro[asyncSlot]                             = 2.0f; // 컴퓨트 큐 2 ~ 14 us — 프레임 그래프 구간(1 ~ 10) 뒤까지 돈다
    frame._listMicro[asyncSlot + 1u]                        = 14.0f;
    frame._listMicro[cullSlot]                              = 4.0f; // 그래픽스 큐 4 ~ 8 us
    frame._listMicro[cullSlot + 1u]                         = 8.0f;
    frame._computeQueueMask.set( asyncSlot );
    frame._computeQueueMask.set( asyncSlot + 1u );

    RecordingGPUTimeline backend;
    GPUTimelineExporter  exporter;
    SW_REQUIRE_TRUE( exporter.openContext( backend, RHIBackend::Vulkan, "test", "test async compute", &backend, 0 ) );
    SW_EXPECT_EQUAL( 2u, backend._contextCount );
    const vector<const ProfileZoneSite*> listPassSite{};
    const vector<const ProfileZoneSite*> listFramePassSite{ &asyncSite, &cullSite };
    SW_EXPECT_EQUAL( 4u, exporter.exportFrame( backend, frame, frameSite, computeSite, listPassSite, listFramePassSite ) );

    SW_REQUIRE_EQUAL( size_t{ 4 }, backend._listZone.size() );
    const RecordingGPUTimeline::Zone& cullZone  = backend._listZone[2];
    const RecordingGPUTimeline::Zone& asyncZone = backend._listZone[3];
    SW_EXPECT_TRUE( cullZone._pSite == &cullSite );
    SW_EXPECT_EQUAL( 0u, cullZone._gpuContext );
    SW_EXPECT_EQUAL( int64{ 4000 }, cullZone._beginNanos );
    SW_EXPECT_EQUAL( int64{ 8000 }, cullZone._endNanos );
    SW_EXPECT_TRUE( asyncZone._pSite == &asyncSite );
    SW_EXPECT_EQUAL( 1u, asyncZone._gpuContext );
    SW_EXPECT_EQUAL( 0u, asyncZone._depth );
    SW_EXPECT_EQUAL( int64{ 2000 }, asyncZone._beginNanos );
    SW_EXPECT_EQUAL( int64{ 14000 }, asyncZone._endNanos );

    // 컴퓨트 큐 줄이 없는 출력에서는 겹치는 구간을 그래픽스 큐 트리에 끼우지 않는다.
    RecordingGPUTimeline singleBackend;
    GPUTimelineExporter  singleExporter;
    SW_REQUIRE_TRUE( singleExporter.openContext( singleBackend, RHIBackend::Vulkan, "test", nullptr, &singleBackend, 0 ) );
    SW_EXPECT_EQUAL( 3u, singleExporter.exportFrame( singleBackend, frame, frameSite, computeSite, listPassSite, listFramePassSite ) );
}

SW_TEST_FILE_END()
