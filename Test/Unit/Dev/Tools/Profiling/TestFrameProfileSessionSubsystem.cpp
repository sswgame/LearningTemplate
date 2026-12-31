#include "pch.h"

#include "Core/Base/expected.h"
#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Tools/DevToolsVariables.h"
#include "Dev/Tools/Profiling/FrameProfileSessionSubsystem.h"
#include "Dev/Tools/Profiling/TraceRecorder.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Serializer/JSONSerializer.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestFrameProfileSessionSubsystem )
using namespace sw;

namespace
{
    /** @struct FrameProfileSessionSubsystemTestAccess @brief `FrameProfileSessionSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct FrameProfileSessionSubsystemTestAccess
    {
        static constexpr const utf8* kIsMeasureWindowDone = "isMeasureWindowDone";
        static constexpr const utf8* kFindMemoryRound = "findMemoryRound";
        static constexpr const utf8* kFindPacingBinIndex = "findPacingBinIndex";
        static constexpr const utf8* kComputePacing = "computePacing";
        static constexpr const utf8* kRecordFrameInterval = "recordFrameInterval";

        static void                                      recordFrameInterval( FrameProfileSessionSubsystem& self, int64 intervalMicro, const FrameProfilerSubsystem& profiler ) { test::ReflectedMethod<void( int64, const FrameProfilerSubsystem& )>::call( self, kRecordFrameInterval, intervalMicro, profiler ); }

        static bool                                      isMeasureWindowDone( uint64 frames, uint64 frameTarget, int64 elapsedMicro, int64 secondsTarget ) { return test::ReflectedMethod<bool( uint64, uint64, int64, int64 )>::callStatic<FrameProfileSessionSubsystem>( kIsMeasureWindowDone, frames, frameTarget, elapsedMicro, secondsTarget ); }
        static optional<uint32>                          findMemoryRound( uint64 frameNumber, uint64 frameTarget ) { return test::ReflectedMethod<optional<uint32>( uint64, uint64 )>::callStatic<FrameProfileSessionSubsystem>( kFindMemoryRound, frameNumber, frameTarget ); }
        static uint32                                    findPacingBinIndex( int64 intervalMicro ) { return test::ReflectedMethod<uint32( int64 )>::callStatic<FrameProfileSessionSubsystem>( kFindPacingBinIndex, intervalMicro ); }
        static FrameProfileSessionSubsystem::FramePacing computePacing( const uint32* pBins, uint32 binCount ) { return test::ReflectedMethod<FrameProfileSessionSubsystem::FramePacing( const uint32*, uint32 )>::callStatic<FrameProfileSessionSubsystem>( kComputePacing, pBins, binCount ); }
    };
} // namespace

/**
 * @brief [FrameProfileSessionSubsystemTest] 측정 창은 프레임 목표와 시간 목표 가운데 먼저 닿는 쪽이 닫는다
 * @details 장시간 실행(soak)은 `-gv_profileSeconds` 로 끊는다. 시간 목표만 주면 프레임 목표 0 은 "기준 없음" 이어야 하고
 *          (0 프레임에서 바로 닫히면 soak 이 워밍업 직후 끝난다), 둘 다 주면 먼저 닿는 쪽이 닫는다.
 */
SW_TEST_CASE( FrameProfileSessionSubsystemTest, MeasureWindowClosesOnTheFirstTargetReached )
{
    using sw::FrameProfileSessionSubsystem;
    constexpr int64 kSecond = 1000000;

    // 프레임 목표만
    SW_EXPECT_FALSE( FrameProfileSessionSubsystemTestAccess::isMeasureWindowDone( 99, 100, 3600 * kSecond, 0 ) );
    SW_EXPECT_TRUE( FrameProfileSessionSubsystemTestAccess::isMeasureWindowDone( 100, 100, 0, 0 ) );

    // 시간 목표만 — 프레임 목표 0 은 "기준 없음" 이다
    SW_EXPECT_FALSE( FrameProfileSessionSubsystemTestAccess::isMeasureWindowDone( 1000000, 0, 9 * kSecond, 10 ) );
    SW_EXPECT_TRUE( FrameProfileSessionSubsystemTestAccess::isMeasureWindowDone( 1, 0, 10 * kSecond, 10 ) );

    // 둘 다 — 먼저 닿는 쪽
    SW_EXPECT_TRUE( FrameProfileSessionSubsystemTestAccess::isMeasureWindowDone( 100, 100, 1 * kSecond, 600 ) );
    SW_EXPECT_TRUE( FrameProfileSessionSubsystemTestAccess::isMeasureWindowDone( 5, 100, 600 * kSecond, 600 ) );
    SW_EXPECT_FALSE( FrameProfileSessionSubsystemTestAccess::isMeasureWindowDone( 5, 100, 1 * kSecond, 600 ) );

    // 둘 다 없으면 닫지 않는다(그때는 계측 자체가 꺼져 있다)
    SW_EXPECT_FALSE( FrameProfileSessionSubsystemTestAccess::isMeasureWindowDone( 1000000, 0, 3600 * kSecond, 0 ) );
}

/**
 * @brief [FrameProfileSessionSubsystemTest] 페이싱은 중앙 간격을 화면 주기로 보고 그 1.5 배 · 2.5 배를 넘은 프레임을 센다
 * @details 165 Hz VSync(주기 6.06 ms)에서 한 주기를 놓친 12 ms 프레임은 고정 문턱 over16ms 에 걸리지 않는다(VulkanVsyncFrameMiss).
 *          중앙 간격 기준이면 주기를 하나 놓친 프레임과 둘 놓친 프레임이 갈린다. 프레임이 없으면 모두 0 이다.
 */
SW_TEST_CASE( FrameProfileSessionSubsystemTest, PacingCountsFramesMissingVsyncPeriods )
{
    using sw::FrameProfileSessionSubsystem;
    uint32 arrBin[FrameProfileSessionSubsystem::kPacingBinCount]{};

    const FrameProfileSessionSubsystem::FramePacing empty = FrameProfileSessionSubsystemTestAccess::computePacing( arrBin, FrameProfileSessionSubsystem::kPacingBinCount );
    SW_EXPECT_EQUAL( empty._medianMicro, static_cast<int64>( 0 ) );
    SW_EXPECT_EQUAL( empty._overOneAndHalfMedian, 0u );
    SW_EXPECT_EQUAL( empty._overTwoAndHalfMedian, 0u );

    arrBin[60]                                             = 100; // 6.0 ~ 6.1 ms — 제 주기
    arrBin[121]                                            = 3;   // 12.1 ms — 주기 하나 놓침
    arrBin[182]                                            = 2;   // 18.2 ms — 주기 둘 놓침
    const FrameProfileSessionSubsystem::FramePacing pacing = FrameProfileSessionSubsystemTestAccess::computePacing( arrBin, FrameProfileSessionSubsystem::kPacingBinCount );
    SW_EXPECT_EQUAL( pacing._medianMicro, static_cast<int64>( 6050 ) );
    SW_EXPECT_EQUAL( pacing._overOneAndHalfMedian, 5u );
    SW_EXPECT_EQUAL( pacing._overTwoAndHalfMedian, 2u );
}

/**
 * @brief [FrameProfileSessionSubsystemTest] p95 는 최근접 순위(`SampleStats`)로 고른 칸의 가운데 값이다
 * @details 부하 예산(`load-budget`)이 이 값을 본다. 105 프레임의 p95 는 100 번째라 제 주기 칸이고, 110 프레임이면 105 번째라 긴 프레임 칸이다.
 */
SW_TEST_CASE( FrameProfileSessionSubsystemTest, PacingP95UsesNearestRank )
{
    using sw::FrameProfileSessionSubsystem;
    uint32 arrBin[FrameProfileSessionSubsystem::kPacingBinCount]{};
    SW_EXPECT_EQUAL( FrameProfileSessionSubsystemTestAccess::computePacing( arrBin, FrameProfileSessionSubsystem::kPacingBinCount )._p95Micro, static_cast<int64>( 0 ) );

    arrBin[60]  = 100; // 6.0 ~ 6.1 ms
    arrBin[121] = 5;   // 12.1 ms
    SW_EXPECT_EQUAL( FrameProfileSessionSubsystemTestAccess::computePacing( arrBin, FrameProfileSessionSubsystem::kPacingBinCount )._p95Micro, static_cast<int64>( 6050 ) );
    arrBin[121] = 10;
    SW_EXPECT_EQUAL( FrameProfileSessionSubsystemTestAccess::computePacing( arrBin, FrameProfileSessionSubsystem::kPacingBinCount )._p95Micro, static_cast<int64>( 12150 ) );
}

/**
 * @brief [FrameProfileSessionSubsystemTest] 100 ms 를 넘는 간격의 p95 는 고운 칸 끝(99.95 ms)에서 잘리지 않는다
 */
SW_TEST_CASE( FrameProfileSessionSubsystemTest, PacingP95AboveHundredMillisecondsIsNotClipped )
{
    using sw::FrameProfileSessionSubsystem;
    uint32 arrBin[FrameProfileSessionSubsystem::kPacingBinCount]{};
    arrBin[FrameProfileSessionSubsystemTestAccess::findPacingBinIndex( 146000 )] = 10;
    SW_EXPECT_EQUAL( FrameProfileSessionSubsystemTestAccess::computePacing( arrBin, FrameProfileSessionSubsystem::kPacingBinCount )._p95Micro, static_cast<int64>( 145000 ) );
    SW_EXPECT_EQUAL( FrameProfileSessionSubsystemTestAccess::findPacingBinIndex( 99999 ), FrameProfileSessionSubsystem::kPacingFineBinCount - 1 );
    SW_EXPECT_EQUAL( FrameProfileSessionSubsystemTestAccess::findPacingBinIndex( 3600000000LL ), FrameProfileSessionSubsystem::kPacingBinCount - 1 );
}

/** @brief [FrameProfileSessionSubsystemTest] 메모리 회차는 측정 프레임을 열로 고르게 나눈다. 프레임 목표가 없거나 회차 수보다 적으면 회차가 없다 */
SW_TEST_CASE( FrameProfileSessionSubsystemTest, MemoryRoundsSplitTheFrameTargetEvenly )
{
    using sw::FrameProfileSessionSubsystem;
    SW_EXPECT_EQUAL( 0u, FrameProfileSessionSubsystemTestAccess::findMemoryRound( 1, 600 ).value_or( 99u ) );
    SW_EXPECT_EQUAL( 0u, FrameProfileSessionSubsystemTestAccess::findMemoryRound( 60, 600 ).value_or( 99u ) );
    SW_EXPECT_EQUAL( 1u, FrameProfileSessionSubsystemTestAccess::findMemoryRound( 61, 600 ).value_or( 99u ) );
    SW_EXPECT_EQUAL( 9u, FrameProfileSessionSubsystemTestAccess::findMemoryRound( 600, 600 ).value_or( 99u ) );
    SW_EXPECT_EQUAL( 9u, FrameProfileSessionSubsystemTestAccess::findMemoryRound( 700, 600 ).value_or( 99u ) ); // 창이 닫히는 프레임이 밀려도 끝 회차다
    SW_EXPECT_FALSE( FrameProfileSessionSubsystemTestAccess::findMemoryRound( 5, 0 ).has_value() );
    SW_EXPECT_FALSE( FrameProfileSessionSubsystemTestAccess::findMemoryRound( 5, 9 ).has_value() );
}

/**
 * @brief [FrameProfileSessionSubsystemTest] 회차마다 100 바이트 · 2 블록씩 새면 기울기가 그 값이고, 프레임 안에서 오르내리기만 하면 0 이다
 * @details 회차의 최솟값을 보므로 프레임마다 잡았다 놓는 몫이 기울기에 들지 않는다. 첫 회차의 큰 준비 몫(캐시)도 버린다.
 */
SW_TEST_CASE( FrameProfileSessionSubsystemTest, MemoryCurveSeparatesLeaksFromChurn )
{
    using namespace sw;
    FrameProfileSessionSubsystem::MemoryCurve leakCurve;
    FrameProfileSessionSubsystem::MemoryCurve churnCurve;
    FrameProfileSessionSubsystem::MemoryCurve fillCurve; // 앞 절반에서만 차는 풀
    for ( uint32 round = 0; round < FrameProfileSessionSubsystem::kMemoryRoundCount; ++round )
    {
        fillCurve.record( round, LeakCurvePoint{ MathUtil::min( round, FrameProfileSessionSubsystem::kMemoryWarmupRoundCount ) * 1000u, 1u } );
        const uint64 warmBytes = round == 0 ? 500u : 5000u; // 첫 회차에는 캐시가 아직 비어 있다
        for ( uint64 frame = 0; frame < 4; ++frame )
        {
            leakCurve.record( round, LeakCurvePoint{ warmBytes + round * 100u + frame, 10u + round * 2u } );
            churnCurve.record( round, LeakCurvePoint{ warmBytes + ( ( round + frame ) % 4 ) * 1000u, 10u + frame } );
        }
    }
    FrameProfileMemoryTag leakRow;
    leakCurve.writeTo( leakRow );
    SW_EXPECT_EQUAL( int64( 100 ), leakRow._slopeBytesPerRound );
    SW_EXPECT_EQUAL( int64( 2 ), leakRow._slopeBlocksPerRound );
    SW_EXPECT_EQUAL( int64( 500 ), leakRow._liveBytesFirst );
    SW_EXPECT_EQUAL( int64( 5900 ), leakRow._liveBytesLast );
    SW_EXPECT_EQUAL( uint64( 5903 ), leakCurve._peakBytes );

    FrameProfileMemoryTag churnRow;
    churnCurve.writeTo( churnRow );
    SW_EXPECT_EQUAL( int64( 0 ), churnRow._slopeBytesPerRound );
    SW_EXPECT_EQUAL( int64( 0 ), churnRow._slopeBlocksPerRound );

    FrameProfileMemoryTag fillRow;
    fillCurve.writeTo( fillRow );
    SW_EXPECT_EQUAL( int64( 0 ), fillRow._slopeBytesPerRound );
    SW_EXPECT_EQUAL( int64( 5000 ), fillRow._liveBytesLast );

    FrameProfileMemoryTag untouched;
    FrameProfileSessionSubsystem::MemoryCurve{}.writeTo( untouched );
    SW_EXPECT_EQUAL( int64( 0 ), untouched._slopeBytesPerRound );
}

namespace FrameProfileSessionTestUtil
{
    static constexpr uint64 kNoSlowFrame = 0;
    static constexpr int64  kSlowFrameIntervalMicro = 10000000; ///< 실제 간격(수 us)이 넘을 수 없는 길이

    /**
     * @brief 측정 창 하나(@p frameCount 프레임)를 @p path 의 보고까지 돌려 읽습니다. 프레임마다 시계가 2 us 넘게 가기를 기다려 간격이 0 이 아니다.
     * @details 프레임 @p slowFrame 은 `Test.Window.Slow`, 나머지는 `Test.Window.Fast` 구간을 한 번 돌리고, 그 프레임 뒤에 긴 간격 하나를 더 넣는다(시간에 기대지 않는 가장 긴 프레임).
     */
    void runWindow( sw::FrameProfileSessionSubsystem& session, int32 frameCount, const sw::AbsolutePath& path, sw::FrameProfileReport& outReport, uint64 slowFrame = kNoSlowFrame )
    {
        using namespace sw;
        session.resetMeasureWindow();
        SW_REQUIRE_TRUE( gv_profileFrames.trySet( frameCount ) );
        gv_profileReportPath.set( path.str() );
        const uint64 frameLimit = FrameProfileSessionSubsystem::kWarmupFrames + static_cast<uint64>( frameCount ) + 2; // 여는 프레임 · 워밍업을 버리는 프레임
        for ( uint64 frame = 0; frame < frameLimit && session.isCompleted() == false; ++frame )
        {
            const MonotonicNanoseconds start = MonotonicClock::now();
            while ( ( MonotonicClock::now() - start ).toMicroseconds() < 2 )
            {
            }
            FrameProfilerSubsystem& profiler = engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>();
            const bool              bSlow    = slowFrame != kNoSlowFrame && frame == slowFrame;
            profiler.addSample( profiler.registerScope( bSlow ? "Test.Window.Slow" : "Test.Window.Fast" ), 1000 );
            profiler.endFrame();
            SW_EXPECT_FALSE( session.onFrameEnd( "" ).has_value() );
            if ( bSlow )
                FrameProfileSessionSubsystemTestAccess::recordFrameInterval( session, kSlowFrameIntervalMicro, profiler );
        }
        SW_EXPECT_TRUE( gv_profileFrames.trySet( 0 ) );
        gv_profileReportPath.set( "" );
        SW_REQUIRE_TRUE( session.isCompleted() );
        string text;
        SW_REQUIRE_TRUE( FileUtil::readTextFile( path, text ).has_value() );
        SW_REQUIRE_TRUE( JSONSerializer::deserialize( &outReport, *FrameProfileReport::StaticType(), text ).isRead() );
    }
} // namespace FrameProfileSessionTestUtil

/**
 * @brief [FrameProfileSessionSubsystemTest] 한 프로세스가 부하 규모를 차례로 재면 뒤 창의 보고에 앞 창의 프레임이 섞이지 않는다
 * @details 변이: `begin` 이 모은 값을 새로 만들지 않으면 한 프레임만 잰 둘째 창의 최악 프레임 목록에 앞 창의 간격이 남는다.
 */
SW_TEST_CASE( FrameProfileSessionSubsystemTest, SecondWindowStartsEmpty )
{
    using namespace sw;
    TraceRecorder                recorder{ engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>() };
    FrameProfileSessionSubsystem session{ nullptr, recorder };
    session.setExitOnCompletion( false );

    session.setLoadScale( 50 );
    FrameProfileReport first;
    FrameProfileSessionTestUtil::runWindow( session, 8, test::TestRunner::makeScratchPath( "first.profile.json" ), first );
    SW_EXPECT_EQUAL( 50u, first._scale );
    SW_EXPECT_EQUAL( int64( 8 ), first._frames );
    SW_REQUIRE_EQUAL( size_t( FrameProfileReport::kWorstFrameCount ), first._listWorstFrameMicro.size() );
    SW_EXPECT_TRUE( first._listWorstFrameMicro.back() > 0 );
    // 히치 줄은 임계값마다 하나이고 그 임계값을 함께 싣는다(임계값을 더해도 보고 칸을 따로 고치지 않는다).
    SW_REQUIRE_EQUAL( SW_COUNT_OF( FrameProfileSessionSubsystem::kArrHitchThresholdMicro ), first._listHitchCount.size() );
    for ( size_t index = 0; index < first._listHitchCount.size(); ++index )
    {
        SW_EXPECT_EQUAL( FrameProfileSessionSubsystem::kArrHitchThresholdMicro[index], first._listHitchCount[index]._thresholdMicro );
    }

    session.setLoadScale( 200 );
    FrameProfileReport second;
    FrameProfileSessionTestUtil::runWindow( session, 1, test::TestRunner::makeScratchPath( "second.profile.json" ), second );
    SW_EXPECT_EQUAL( 200u, second._scale );
    SW_EXPECT_EQUAL( int64( 1 ), second._frames );
    SW_REQUIRE_EQUAL( size_t( FrameProfileReport::kWorstFrameCount ), second._listWorstFrameMicro.size() );
    SW_EXPECT_TRUE( second._listWorstFrameMicro[0] > 0 );
    SW_EXPECT_EQUAL( int64( 0 ), second._listWorstFrameMicro[1] );
}

/**
 * @brief [FrameProfileSessionSubsystemTest] 창 보고의 구간 표 `_listWorstFrameScope` 는 가장 긴 프레임의 것이다
 * @details 변이: 프레임마다 덮어쓰면 마지막 프레임의 구간(`Fast`)이 남고, 표를 잡지 않으면 비어 끊김의 원인 구간을 알 수 없다.
 */
SW_TEST_CASE( FrameProfileSessionSubsystemTest, WorstFrameScopesAreTheLongestFrames )
{
    using namespace sw;
    TraceRecorder                recorder{ engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>() };
    FrameProfileSessionSubsystem session{ nullptr, recorder };
    session.setExitOnCompletion( false );

    FrameProfileReport report;
    FrameProfileSessionTestUtil::runWindow( session, 8, test::TestRunner::makeScratchPath( "worst.profile.json" ), report, FrameProfileSessionSubsystem::kWarmupFrames + 3 );
    SW_REQUIRE_EQUAL( size_t( FrameProfileReport::kWorstFrameCount ), report._listWorstFrameMicro.size() );
    SW_EXPECT_EQUAL( FrameProfileSessionTestUtil::kSlowFrameIntervalMicro, report._listWorstFrameMicro[0] );

    bool bSlowRow = false;
    for ( const FrameProfileScopeSummary& row : report._listWorstFrameScope )
    {
        SW_EXPECT_TRUE( row._name != "Test.Window.Fast" );
        if ( row._name != "Test.Window.Slow" )
            continue;
        bSlowRow = true;
        SW_EXPECT_EQUAL( int64( 1 ), row._sampledFrames );
        SW_EXPECT_EQUAL( int64( 10 ), row._callsPerFrameX10 );
        SW_EXPECT_EQUAL( int64( 1 ), row._maxMicro );
    }
    SW_EXPECT_TRUE( bSlowRow );
}

SW_TEST_FILE_END()
