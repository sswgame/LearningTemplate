#include "pch.h"

#include "Core/String/StringUtil.h"
#include "Core/Time/FrameClock.h"
#include "Core/Time/IClock.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestFrameClock )

using namespace sw;

// ------------------------------------------------------------------------------
// 1) FrameClockTest — 가변 델타 클램프 · 고정 스텝 상한 · 잔액 처리
//
// 이 정책이 무너지면 증상은 "무거운 장면에서 게임이 점점 더 느려진다" 다. 프레임이 길어질수록
// 고정 스텝을 더 부르고 그래서 더 길어지는 되먹임이라, 한 번 빠지면 스스로 빠져나오지 못한다.
// 그런데 그 되먹임은 느린 프레임에서만 나타나므로 실행해 봐서는 좀처럼 걸리지 않는다.
//
// 시계는 손으로 민다(`ManualClock`) — 잠들지 않고 경과를 정확히 정하므로 단언은 정확한 값이다.
// 예전에는 실제로 잠들어 "충분히 오래 잤으니 상한에서 잘렸다" 는 한 방향 단언만 걸 수 있었다.
// ------------------------------------------------------------------------------

namespace
{
    /** @brief 최대 델타보다 긴 시간입니다. 상한에서 잘린다. */
    constexpr sw::Duration kLongerThanAnyClamp = sw::Duration::fromMilliseconds( 300 );

    /** @brief 시험용 시계입니다. 0 이 아닌 시각에서 시작한다(타이머의 기준점 0 과 섞이지 않게). */
    ManualClock makeClock()
    {
        return ManualClock{ MonotonicMilliseconds{ 1000 } };
    }

    /** @brief 만들 때 넘기는 정책(엔진에서는 `EngineConfig.json` 의 값)이다. 몫이 6 이 되게 둔다. */
    FrameClockParams makeTimestepDefaults()
    {
        return FrameClockParams{ 0.1f, 1.0f / 60.0f, 6 };
    }
} // namespace

/**
 * @brief [FrameClockTest] 가변 델타는 설정한 최대값에서 잘리고, 고정 스텝 수는 그 몫이다
 */
SW_TEST_CASE( FrameClockTest, VariableDeltaIsClampedAndSplitIntoFixedSteps )
{
    ManualClock clock = makeClock();
    FrameClock  timeline{ makeTimestepDefaults(), clock };
    // 2의 거듭제곱 분수로 준다 — 몫이 부동소수 오차 없이 딱 떨어진다(0.25 / 0.0625 = 4).
    timeline.configure( FrameClockParams{ 0.25f, 0.0625f, 8 } );
    timeline.start();

    clock.advance( kLongerThanAnyClamp );
    const FrameTime frame = timeline.advance();

    SW_EXPECT_NEAR( 0.25f, frame._deltaTime.count(), 0.0001f );
    SW_EXPECT_NEAR( 0.0625f, frame._fixedDeltaTime.count(), 0.0001f );
    SW_EXPECT_EQUAL( 4u, frame._fixedStepCount );
}

/**
 * @brief [FrameClockTest] 스텝 수는 상한에서 잘리고, 넘친 잔액은 버린다
 * @details 상한만 두고 잔액을 남기면 다음 프레임이 더 많은 스텝을 요구한다 — 상한이 있어도
 *          빚이 쌓여 영영 못 따라잡는다. 시뮬레이션이 실시간보다 느려지는 쪽을 택한 자리다.
 *          두 번째 호출 전에는 시계를 밀지 않는다 — 잔액을 남겼다면 경과 없이도 스텝이 나온다.
 */
SW_TEST_CASE( FrameClockTest, StepCountIsCappedAndTheOverflowIsDropped )
{
    ManualClock clock = makeClock();
    FrameClock  timeline{ makeTimestepDefaults(), clock };
    // 0.25초가 쌓이면 4스텝이 필요하지만 상한은 2 — 0.125초가 남는다.
    timeline.configure( FrameClockParams{ 0.25f, 0.0625f, 2 } );
    timeline.start();

    clock.advance( kLongerThanAnyClamp );
    const FrameTime capped = timeline.advance();
    SW_EXPECT_EQUAL( 2u, capped._fixedStepCount );

    const FrameTime next = timeline.advance();
    SW_EXPECT_TRUE_MSG( next._fixedStepCount == 0u,
                        "버려야 할 잔액이 다음 프레임으로 넘어왔다 — 고정 스텝 스파이럴이다" );
}

/**
 * @brief [FrameClockTest] 시간 배율은 자른 델타에 곱해지고 고정 스텝 수도 따라간다 — 0 이면 멈춘다
 */
SW_TEST_CASE( FrameClockTest, TimeScaleMultipliesTheClampedDelta )
{
    ManualClock clock = makeClock();
    FrameClock  timeline{ makeTimestepDefaults(), clock };
    timeline.configure( FrameClockParams{ 0.25f, 0.0625f, 16 } );
    timeline.start();

    clock.advance( kLongerThanAnyClamp );
    const FrameTime slow = timeline.advance( 0.5f );
    SW_EXPECT_NEAR( 0.125f, slow._deltaTime.count(), 0.0001f );
    SW_EXPECT_EQUAL( 2u, slow._fixedStepCount );

    clock.advance( kLongerThanAnyClamp );
    const FrameTime fast = timeline.advance( 2.0f );
    SW_EXPECT_NEAR( 0.5f, fast._deltaTime.count(), 0.0001f );
    SW_EXPECT_EQUAL( 8u, fast._fixedStepCount );

    clock.advance( kLongerThanAnyClamp );
    const FrameTime frozen = timeline.advance( 0.0f );
    SW_EXPECT_NEAR( 0.0f, frozen._deltaTime.count(), 0.0001f );
    SW_EXPECT_EQUAL( 0u, frozen._fixedStepCount );
}

/**
 * @brief [FrameClockTest] 정책 없이 만든 시간선은 설정 전이고, configure 한 값이 그대로 정책이다(다른 값으로 몰래 바꾸지 않는다)
 * @details 값의 출처는 설정 파일 하나다. 범위 밖 값은 설정 로드(`Min`)가 막고, 여기 오는 값은 그대로 쓴다.
 */
SW_TEST_CASE( FrameClockTest, UnconfiguredTimelineWaitsForTheConfiguredPolicy )
{
    FrameClock timeline;
    SW_EXPECT_FALSE( timeline.isConfigured() );
    timeline.configure( makeTimestepDefaults() );
    SW_EXPECT_TRUE( timeline.isConfigured() );
    timeline.start();

    // 정책만 본다 — 경과는 덮어쓴 프레임 시간으로 준다(벽시계를 재우지 않는다).
    const FrameTime frame = timeline.advance( 1.0f, RealSeconds{ kLongerThanAnyClamp.toSecondsFloat32() } );

    const FrameClockParams policy = makeTimestepDefaults();
    SW_EXPECT_NEAR( policy._maxFrameDeltaTime, frame._deltaTime.count(), 0.0001f );
    SW_EXPECT_NEAR( policy._fixedDeltaTime, frame._fixedDeltaTime.count(), 0.0001f );
    SW_EXPECT_TRUE_MSG( frame._fixedStepCount <= policy._maxFixedStepPerFrame, "상한을 넘겨 스텝을 돌렸다" );
    // 둘의 몫은 6 이다 — 부동소수 나눗셈이라 5 로 떨어질 수 있어 아래를 열어 둔다.
    SW_EXPECT_TRUE( frame._fixedStepCount >= 5u );
}

/**
 * @brief [FrameClockTest] 만들어 두고 한참 뒤에 start 해도 첫 델타는 "방금" 부터다
 * @details `App` 은 이 객체를 멤버로 만들어 두고 창·RHI·모듈을 다 세운 뒤에야 `start()` 를
 *          부른다. 그 사이의 시간이 첫 델타에 섞이면 첫 프레임이 상한 가득한 고정 스텝을 돌아
 *          시작하자마자 한 박자 건너뛴 것처럼 보인다. 옛 프레임 타이머의 "첫 델타가 부팅 이후
 *          시간" 함정과 같은 자리를 이 층에서도 막아 둔다.
 */
SW_TEST_CASE( FrameClockTest, StartRewindsTheTimerBeforeTheFirstFrame )
{
    ManualClock clock = makeClock();
    FrameClock  timeline{ makeTimestepDefaults(), clock };
    timeline.configure( FrameClockParams{ 0.25f, 0.0625f, 8 } );

    // 만든 시점과 루프 진입 사이에 시간이 흐른다.
    clock.advance( kLongerThanAnyClamp );
    timeline.start();

    // 루프에 들어가 한 프레임(0.1 초)을 보낸다. 타이머가 아예 돌지 않았다면 0 이고, start 이전의 시간이 섞이면 상한(0.25)이다.
    clock.advance( sw::Duration::fromMilliseconds( 100 ) );
    const FrameTime firstFrame = timeline.advance();
    SW_EXPECT_NEAR( 0.1f, firstFrame._deltaTime.count(), 1e-5f );
}

/**
 * @brief [FrameClockTest] 덮어쓴 프레임 시간은 벽시계를 무시한다 — 프레임마다 그 시간, 고정 스텝은 정확히 한 번(자동화 시나리오의 1/60)
 * @details 시나리오 파일이 적는 값(`0.0166667`)은 고정 델타(1/60)보다 아주 조금 크다 — 누산 반올림으로 한 프레임이 0 스텝 · 다음이 2 스텝이 되면
 *          같은 시나리오가 프레임마다 다른 물리 스텝을 본다.
 */
SW_TEST_CASE( FrameClockTest, OverrideFrameSecondsIgnoresTheWallClock )
{
    ManualClock clock = makeClock();
    FrameClock  timeline{ makeTimestepDefaults(), clock };
    timeline.configure( FrameClockParams{ 0.1f, 1.0f / 60.0f, 6 } );
    timeline.start();

    for ( const float32 overrideSeconds : { 1.0f / 60.0f, 0.0166667f } )
    {
        for ( uint32 frameIndex = 0; frameIndex < 600; ++frameIndex )
        {
            // 벽시계를 한 번 크게 흔든다 — 덮어쓴 시간이면 결과가 같아야 한다.
            if ( frameIndex == 3 )
                clock.advance( kLongerThanAnyClamp );
            const FrameTime frame = timeline.advance( 1.0f, RealSeconds{ overrideSeconds } );
            SW_EXPECT_NEAR( overrideSeconds, frame._deltaTime.count(), 1e-6f );
            SW_EXPECT_EQUAL( 1u, frame._fixedStepCount );
        }
    }
}

/**
 * @brief [FrameClockTest] 시간 배율 0(정지 메뉴)이어도 실제 경과(`_unscaledDeltaTime`)는 흐른다 — UI · 화면 전환 페이드가 그 값으로 돈다
 * @details 게임 시간만 있으면 정지 메뉴가 뜬 동안 로딩 페이드가 반쯤 검은 채로 멈춘다. 실제 경과도 최대 델타로 자른다.
 */
SW_TEST_CASE( FrameClockTest, UnscaledDeltaIgnoresTheTimeScale )
{
    FrameClock timeline{ makeTimestepDefaults() };
    timeline.configure( FrameClockParams{ 0.1f, 1.0f / 60.0f, 6 } );
    timeline.start();
    const FrameTime paused = timeline.advance( 0.0f, RealSeconds{ 0.02f } );
    SW_EXPECT_NEAR( 0.0f, paused._deltaTime.count(), 1e-6f );
    SW_EXPECT_EQUAL( 0u, paused._fixedStepCount );
    SW_EXPECT_NEAR( 0.02f, paused._unscaledDeltaTime.count(), 1e-6f );
    const FrameTime fast = timeline.advance( 4.0f, RealSeconds{ 0.5f } );
    SW_EXPECT_NEAR( 0.1f, fast._unscaledDeltaTime.count(), 1e-6f ); // 최대 델타로 자른 값, 배율은 곱하지 않는다
    SW_EXPECT_NEAR( 0.4f, fast._deltaTime.count(), 1e-5f );
}

/** @brief [FrameClockTest] 자식 역할: 0 고정 스텝 정책을 건다. 멈춰야 한다(단언만이면 단언 없는 구성이 앞 정책 0 을 남겨 시간이 멈췄다). */
SW_TEST_CHILD_ROLE( FrameClockTest, ZeroPolicyChild )
{
    FrameClock timeline;
    timeline.configure( FrameClockParams{ 0.1f, 0.0f, 6 } );
    SW_EXPECT_TRUE( false ); // 여기까지 오면 멈추지 않은 것이다
}

/** @brief [FrameClockTest] 0 이하 시간 정책은 모든 구성에서 까닭을 남기고 프로세스를 멈춘다(0 이 아닌 종료 코드) */
SW_TEST_CASE( FrameClockTest, ZeroPolicyStopsTheProcess, ._tags = "slow", ._timeout = Duration::fromSeconds( 180 ) )
{
    const test::ChildRunResult child = test::runChildRole( "FrameClockTest.ZeroPolicyChild", {}, Duration::fromSeconds( 120 ) );
    SW_EXPECT_TRUE_MSG( child._exitCode.has_value() && *child._exitCode != 0, child.getOutputTail() );
    SW_EXPECT_TRUE_MSG( StringUtil::contains( child._output, "FrameClock needs positive time policy values" ), child.getOutputTail() );
}

SW_TEST_FILE_END()
