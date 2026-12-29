// AutomationTimelineTest — 시나리오 벽시계의 프레임 종류별 합계와 단계 앞 대기(nogpu): 대기 프레임만 대기에 쌓이고, 가장 긴 다섯만 긴 순으로 남는다.
#include "pch.h"

#include "Core/String/StringUtil.h"

#include "Dev/Tools/Client/Automation/Scenario/AutomationTimeline.h"

#include "Framework/ScopedAllocationCount.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAutomationTimeline )

using namespace sw;

namespace
{
    constexpr Duration makeMilliseconds( int64 milliseconds )
    {
        return Duration::fromMilliseconds( milliseconds );
    }
} // namespace

/** @brief [AutomationTimelineTest] 그리는 대기 · 조건 대기 · 그리지 않는 진행만 단계 앞 대기에 쌓이고, 단계가 닫으면 0 부터 다시 센다 */
SW_TEST_CASE( AutomationTimelineTest, OnlyWaitFramesAccumulateBeforeAStep )
{
    AutomationTimeline timeline;
    timeline.closeWait( "Expect", 1, 0 ); // 쌓인 대기가 없다
    SW_EXPECT_TRUE( timeline.getSlowestWaits().empty() );

    timeline.recordFrame( AutomationFrameType::Start, makeMilliseconds( 100 ) );
    timeline.recordFrame( AutomationFrameType::BackgroundHold, makeMilliseconds( 50 ) );
    timeline.recordFrame( AutomationFrameType::StepRan, makeMilliseconds( 7 ) );
    timeline.closeWait( "Expect", 2, 3 );
    SW_EXPECT_TRUE( timeline.getSlowestWaits().empty() ); // 시작 · 백그라운드 · 단계 프레임은 대기가 아니다

    timeline.recordFrame( AutomationFrameType::ScheduledWait, makeMilliseconds( 10 ) );
    timeline.recordFrame( AutomationFrameType::ConditionHold, makeMilliseconds( 20 ) );
    timeline.recordFrame( AutomationFrameType::SimulationOnly, makeMilliseconds( 30 ) );
    timeline.closeWait( "Screenshot", 3, 9 );
    SW_REQUIRE_EQUAL( size_t( 1 ), timeline.getSlowestWaits().size() );
    const AutomationTimeline::SlowWait& wait = timeline.getSlowestWaits().front();
    SW_EXPECT_EQUAL( string( "Screenshot" ), wait._stepType );
    SW_EXPECT_EQUAL( uint32( 3 ), wait._stepNumber );
    SW_EXPECT_EQUAL( uint32( 9 ), wait._frameIndex );
    SW_EXPECT_EQUAL( uint32( 3 ), wait._waitedFrameCount );
    SW_EXPECT_TRUE( wait._waited == makeMilliseconds( 60 ) );

    timeline.closeWait( "Pass", 4, 10 ); // 앞 단계가 닫았다 — 다시 쌓인 것이 없다
    SW_EXPECT_EQUAL( size_t( 1 ), timeline.getSlowestWaits().size() );

    SW_EXPECT_EQUAL( uint32( 1 ), timeline.getSlice( AutomationFrameType::Start )._frameCount );
    SW_EXPECT_TRUE( timeline.getSlice( AutomationFrameType::Start )._time == makeMilliseconds( 100 ) );
    SW_EXPECT_EQUAL( uint32( 1 ), timeline.getSlice( AutomationFrameType::ConditionHold )._frameCount );
    SW_EXPECT_TRUE( timeline.getSlice( AutomationFrameType::SimulationOnly )._time == makeMilliseconds( 30 ) );
}

/** @brief [AutomationTimelineTest] 단계 앞 대기는 긴 순으로 `kSlowestWaitKeep` 개만 남는다 — 가장 짧은 것이 빠지고, 길이가 같으면 먼저 온 것이 앞에 남는다 */
SW_TEST_CASE( AutomationTimelineTest, KeepsTheLongestWaitsInOrder )
{
    static constexpr int64 kArrWaitMilliseconds[] = { 10, 50, 30, 50, 20, 40, 5, 20 }; // 단계 순번은 1 부터
    AutomationTimeline     timeline;
    uint32                 stepNumber = 0;
    for ( const int64 waitMilliseconds : kArrWaitMilliseconds )
    {
        ++stepNumber;
        timeline.recordFrame( AutomationFrameType::ConditionHold, makeMilliseconds( waitMilliseconds ) );
        timeline.closeWait( "WaitUntil", stepNumber, stepNumber );
    }
    const vector<AutomationTimeline::SlowWait>& listWait = timeline.getSlowestWaits();
    SW_REQUIRE_EQUAL( static_cast<size_t>( AutomationTimeline::kSlowestWaitKeep ), listWait.size() );
    // 50(2 번) · 50(4 번) · 40(6 번) · 30(3 번) · 20(5 번) — 10 은 밀려났고 5 와 뒤의 20 은 들지 못했다
    static constexpr uint32 kArrExpectedStepNumber[] = { 2, 4, 6, 3, 5 };
    for ( size_t index = 0; index < listWait.size(); ++index )
    {
        SW_EXPECT_EQUAL( kArrExpectedStepNumber[index], listWait[index]._stepNumber );
    }
}

/** @brief [AutomationTimelineTest] 가장 긴 프레임은 종류를 가리지 않고 긴 순으로 남고, 그 프레임에서 로그가 끊긴 구간의 앞뒤 줄이 요약에 적힌다 */
SW_TEST_CASE( AutomationTimelineTest, KeepsTheSlowestFramesWithTheirLogGap )
{
    static constexpr int64 kArrFrameMilliseconds[] = { 10, 50, 30, 20, 40, 5 }; // 단계 순번은 1 부터
    AutomationTimeline     timeline;
    uint32                 stepNumber = 0;
    for ( const int64 frameMilliseconds : kArrFrameMilliseconds )
    {
        ++stepNumber;
        AutomationTimeline::SlowFrame frame;
        frame._type       = AutomationFrameType::ConditionHold;
        frame._stepType   = "WaitUntil";
        frame._stepNumber = stepNumber;
        frame._time       = makeMilliseconds( frameMilliseconds );
        frame._logGap     = AutomationLogGap{ makeMilliseconds( frameMilliseconds - 1 ), "Test.Before", "Test.After" };
        timeline.recordSlowFrame( std::move( frame ) );
    }
    SW_EXPECT_FALSE( timeline.isAmongSlowestFrames( makeMilliseconds( 10 ) ) ); // 다섯째(10)보다 길지 않다
    SW_EXPECT_TRUE( timeline.isAmongSlowestFrames( makeMilliseconds( 11 ) ) );

    const vector<AutomationTimeline::SlowFrame>& listFrame = timeline.getSlowestFrames();
    SW_REQUIRE_EQUAL( static_cast<size_t>( AutomationTimeline::kSlowestFrameKeep ), listFrame.size() );
    static constexpr uint32 kArrExpectedStepNumber[] = { 2, 5, 3, 4, 1 }; // 50 · 40 · 30 · 20 · 10
    for ( size_t index = 0; index < listFrame.size(); ++index )
    {
        SW_EXPECT_EQUAL( kArrExpectedStepNumber[index], listFrame[index]._stepNumber );
    }
    const string line = timeline.describe();
    SW_EXPECT_TRUE_MSG( StringUtil::endsWith( line, "; slowest frame 50ms held WaitUntil #2 (no log for 49ms after 'Test.Before' before 'Test.After')" ), line );
}

/** @brief [AutomationTimelineTest] 로그가 끊긴 구간은 프레임마다 가장 긴 하나이고, 앞 프레임의 줄도 앞 줄로 친다. 꺼낸 뒤로 줄이 없으면 뒤 줄은 빈 글이다 */
SW_TEST_CASE( AutomationTimelineTest, LogGapNamesTheLinesAroundTheSilence )
{
    AutomationLogGapTracker tracker;
    tracker.start( MonotonicNanoseconds{ 100 } );
    tracker.recordLine( "Test.First", MonotonicNanoseconds{ 110 } );
    tracker.recordLine( "Test.Second", MonotonicNanoseconds{ 160 } );
    tracker.recordLine( "Test.Third", MonotonicNanoseconds{ 170 } );
    const AutomationLogGap firstFrame = tracker.finishFrame( MonotonicNanoseconds{ 180 }, true );
    SW_EXPECT_EQUAL( int64{ 50 }, firstFrame._time.toNanoseconds() );
    SW_EXPECT_EQUAL( string( "Test.First" ), firstFrame._afterLogID );
    SW_EXPECT_EQUAL( string( "Test.Second" ), firstFrame._beforeLogID );

    const AutomationLogGap secondFrame = tracker.finishFrame( MonotonicNanoseconds{ 200 }, true );
    SW_EXPECT_EQUAL( int64{ 20 }, secondFrame._time.toNanoseconds() ); // 앞 프레임의 50 이 남지 않는다
    SW_EXPECT_EQUAL( string( "Test.Third" ), secondFrame._afterLogID );
    SW_EXPECT_TRUE( secondFrame._beforeLogID.empty() );
}

/** @brief [AutomationTimelineTest] 남기지 않는 프레임은 빈 구간을 주고 글을 할당하지 않는다(프레임마다 도는 길). 버린 프레임의 구간은 다음 프레임에 남지 않는다 */
SW_TEST_CASE( AutomationTimelineTest, LogGapOfAnUnkeptFrameAllocatesNothing )
{
    const string            longID = "Test.LogIDLongerThanTheSmallStringCapacity"; // 짧은 글 칸을 넘어야 복사가 힙을 쓴다
    AutomationLogGapTracker tracker;
    tracker.start( MonotonicNanoseconds{ 100 } );
    tracker.recordLine( longID, MonotonicNanoseconds{ 110 } );
    tracker.recordLine( longID, MonotonicNanoseconds{ 190 } );
    SW_EXPECT_EQUAL( int64{ 0 }, tracker.finishFrame( MonotonicNanoseconds{ 200 }, false )._time.toNanoseconds() ); // 버퍼는 이 프레임이 잡았다

    const test::ScopedAllocationCount allocationCount;
    for ( int64 frame = 0; frame < 4; ++frame )
    {
        const AutomationLogGap gap = tracker.finishFrame( MonotonicNanoseconds{ 210 + frame * 10 }, false );
        SW_EXPECT_EQUAL( int64{ 0 }, gap._time.toNanoseconds() );
        SW_EXPECT_TRUE( gap._afterLogID.empty() );
    }
    if ( test::ScopedAllocationCount::kCountsAreActive )
        SW_EXPECT_EQUAL( uint64{ 0 }, allocationCount.getCount() );

    const AutomationLogGap kept = tracker.finishFrame( MonotonicNanoseconds{ 245 }, true );
    SW_EXPECT_EQUAL( int64{ 5 }, kept._time.toNanoseconds() ); // 버린 프레임의 80 · 10 이 남지 않는다
    SW_EXPECT_EQUAL( longID, kept._afterLogID );
}

/** @brief [AutomationTimelineTest] 요약 한 줄은 종류마다 `이름 ms/프레임`, 무거운 단계 종류 넷, 가장 긴 대기 하나를 적는다(ms 는 반올림) */
SW_TEST_CASE( AutomationTimelineTest, DescribeNamesTypesStepsAndTheLongestWait )
{
    AutomationTimeline timeline;
    const string       emptyLine = timeline.describe();
    SW_EXPECT_TRUE_MSG( StringUtil::startsWith( emptyLine, "start 0ms/0f, backgroundHold 0ms/0f, held 0ms/0f, step 0ms/0f, scheduledWait 0ms/0f, simulationOnly 0ms/0f; steps" ), emptyLine );
    SW_EXPECT_FALSE_MSG( StringUtil::contains( emptyLine, "longest wait" ), emptyLine ); // 대기가 없으면 적지 않는다

    timeline.recordFrame( AutomationFrameType::Start, Duration::fromMicroseconds( 1500 ) ); // 1.5 ms → 2 ms
    timeline.recordFrame( AutomationFrameType::ScheduledWait, makeMilliseconds( 10 ) );
    timeline.recordFrame( AutomationFrameType::ConditionHold, makeMilliseconds( 20 ) );
    timeline.closeWait( "Expect", 5, 2 );
    static constexpr const utf8* kArrStepType[]              = { "LoadScene", "Screenshot", "Expect", "Press", "Record" };
    static constexpr int64       kArrStepFrameMilliseconds[] = { 40, 30, 20, 10, 1 };
    for ( size_t index = 0; index < std::size( kArrStepType ); ++index )
    {
        timeline.recordFrame( AutomationFrameType::StepRan, makeMilliseconds( kArrStepFrameMilliseconds[index] ) );
        timeline.recordStepFrame( kArrStepType[index], makeMilliseconds( kArrStepFrameMilliseconds[index] ) );
    }
    timeline.recordStepFrame( "Expect", makeMilliseconds( 15 ) ); // 같은 종류는 한 칸에 더한다 — 35 ms 로 둘째가 된다

    const string line = timeline.describe();
    SW_EXPECT_TRUE_MSG( StringUtil::startsWith( line, "start 2ms/1f, backgroundHold 0ms/0f, held 20ms/1f, step 101ms/5f, scheduledWait 10ms/1f, simulationOnly 0ms/0f" ), line );
    SW_EXPECT_TRUE_MSG( StringUtil::contains( line, "; steps LoadScene 40ms/1f Expect 35ms/2f Screenshot 30ms/1f Press 10ms/1f;" ), line );
    SW_EXPECT_FALSE_MSG( StringUtil::contains( line, "Record" ), line ); // 다섯째로 무거운 종류는 적지 않는다
    SW_EXPECT_TRUE_MSG( StringUtil::endsWith( line, "; longest wait 30ms/2f before Expect #5" ), line );
}

SW_TEST_FILE_END()
