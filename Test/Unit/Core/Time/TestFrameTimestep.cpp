#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/FrameTimestep.h"
#include "Core/Time/Clock.h"

#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @struct FrameTimestepTestAccess @brief `FrameTimestep` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct FrameTimestepTestAccess
    {
        static bool      isConfigured( const FrameTimestep& self ) { return self.isConfigured(); }
        static bool      hasPendingStep( const FrameTimestep& self ) { return self.hasPendingStep(); }
        static FrameTimestep::Time nextStep( FrameTimestep& self, float32 timeScale ) { return self.nextStep( timeScale ); }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestFrameTimestep )

using namespace sw;

// ------------------------------------------------------------------------------
// 1) FrameTimestepTest — 가변 델타 클램프 · 고정 스텝 상한 · 잔액 처리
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

    /** @brief `configure` 로 넘기는 정책(엔진에서는 `EngineConfig.json` 의 값)이다. 몫이 6 이 되게 둔다. */
    FrameTimestep::Params makeTimestepDefaults()
    {
        return FrameTimestep::Params{ 0.1f, 1.0f / 60.0f, 6, 8 };
    }

    /** @brief 게임 걸음을 모두 돌리며 모은 합입니다. */
    struct FrameStepSum
    {
        uint32  _stepCount{ 0 };
        uint32  _fixedStepCount{ 0 };
        float32 _deltaSeconds{ 0.0f };
        float32 _maxDeltaSeconds{ 0.0f };
    };

    /** @brief `advance` 가 준 첫 걸음부터 `nextStep` 이 끝날 때까지 호스트 루프(App)처럼 돕니다. */
    void addFrameSteps( FrameTimestep& timeline, FrameTimestep::Time step, float32 timeScale, FrameStepSum& outSum )
    {
        while ( true )
        {
            ++outSum._stepCount;
            outSum._fixedStepCount += step._fixedStepCount;
            outSum._deltaSeconds += step._deltaTime.count();
            outSum._maxDeltaSeconds = MathUtil::max( outSum._maxDeltaSeconds, step._deltaTime.count() );
            if ( FrameTimestepTestAccess::hasPendingStep( timeline ) == false )
                return;
            step = FrameTimestepTestAccess::nextStep( timeline, timeScale );
        }
    }
} // namespace

/**
 * @brief [FrameTimestepTest] 가변 델타는 설정한 최대값에서 잘리고, 고정 스텝 수는 그 몫이다
 */
SW_TEST_CASE( FrameTimestepTest, VariableDeltaIsClampedAndSplitIntoFixedSteps )
{
    ManualClock clock = makeClock();
    FrameTimestep  timeline{ clock };
    // 2의 거듭제곱 분수로 준다 — 몫이 부동소수 오차 없이 딱 떨어진다(0.25 / 0.0625 = 4).
    timeline.configure( FrameTimestep::Params{ 0.25f, 0.0625f, 8, 8 } );
    timeline.start();

    clock.advance( kLongerThanAnyClamp );
    const FrameTimestep::Time frame = timeline.advance();

    SW_EXPECT_NEAR( 0.25f, frame._deltaTime.count(), 0.0001f );
    SW_EXPECT_NEAR( 0.0625f, frame._fixedDeltaTime.count(), 0.0001f );
    SW_EXPECT_EQUAL( 4u, frame._fixedStepCount );
}

/**
 * @brief [FrameTimestepTest] 스텝 수는 상한에서 잘리고, 넘친 잔액은 버린다
 * @details 상한만 두고 잔액을 남기면 다음 프레임이 더 많은 스텝을 요구한다 — 상한이 있어도
 *          빚이 쌓여 영영 못 따라잡는다. 시뮬레이션이 실시간보다 느려지는 쪽을 택한 자리다.
 *          두 번째 호출 전에는 시계를 밀지 않는다 — 잔액을 남겼다면 경과 없이도 스텝이 나온다.
 */
SW_TEST_CASE( FrameTimestepTest, StepCountIsCappedAndTheOverflowIsDropped )
{
    ManualClock clock = makeClock();
    FrameTimestep  timeline{ clock };
    // 0.25초가 쌓이면 4스텝이 필요하지만 상한은 2 — 0.125초가 남는다.
    timeline.configure( FrameTimestep::Params{ 0.25f, 0.0625f, 2, 8 } );
    timeline.start();

    clock.advance( kLongerThanAnyClamp );
    const FrameTimestep::Time capped = timeline.advance();
    SW_EXPECT_EQUAL( 2u, capped._fixedStepCount );

    const FrameTimestep::Time next = timeline.advance();
    SW_EXPECT_TRUE_MSG( next._fixedStepCount == 0u,
                        "버려야 할 잔액이 다음 프레임으로 넘어왔다 — 고정 스텝 스파이럴이다" );
}

/**
 * @brief [FrameTimestepTest] 1 이하 배율은 자른 델타에 곱해지고, 1 초과 배율은 1 배속 크기의 걸음을 늘린다 — 0 이면 멈춘다
 */
SW_TEST_CASE( FrameTimestepTest, TimeScaleShrinksTheStepOrAddsSteps )
{
    ManualClock clock = makeClock();
    FrameTimestep  timeline{ clock };
    timeline.configure( FrameTimestep::Params{ 0.25f, 0.0625f, 16, 8 } );
    timeline.start();

    clock.advance( kLongerThanAnyClamp );
    const FrameTimestep::Time slow = timeline.advance( 0.5f );
    SW_EXPECT_NEAR( 0.125f, slow._deltaTime.count(), 0.0001f );
    SW_EXPECT_EQUAL( 2u, slow._fixedStepCount );
    SW_EXPECT_FALSE( FrameTimestepTestAccess::hasPendingStep( timeline ) );

    clock.advance( kLongerThanAnyClamp );
    const FrameTimestep::Time fast = timeline.advance( 2.0f );
    SW_EXPECT_NEAR( 0.25f, fast._deltaTime.count(), 0.0001f );
    SW_EXPECT_EQUAL( 4u, fast._fixedStepCount );
    SW_REQUIRE_TRUE( FrameTimestepTestAccess::hasPendingStep( timeline ) );
    const FrameTimestep::Time second = FrameTimestepTestAccess::nextStep( timeline, 2.0f );
    SW_EXPECT_NEAR( 0.25f, second._deltaTime.count(), 0.0001f );
    SW_EXPECT_EQUAL( 4u, second._fixedStepCount );
    SW_EXPECT_NEAR( 0.0f, second._unscaledDeltaTime.count(), 0.0001f ); // 실제 경과는 첫 걸음만 받는다
    SW_EXPECT_FALSE( FrameTimestepTestAccess::hasPendingStep( timeline ) );

    clock.advance( kLongerThanAnyClamp );
    const FrameTimestep::Time frozen = timeline.advance( 0.0f );
    SW_EXPECT_NEAR( 0.0f, frozen._deltaTime.count(), 0.0001f );
    SW_EXPECT_EQUAL( 0u, frozen._fixedStepCount );
    SW_EXPECT_FALSE( FrameTimestepTestAccess::hasPendingStep( timeline ) );
}

/**
 * @brief [FrameTimestepTest] 고정 프레임 델타에서 4 배속 30 프레임은 1 배속 120 프레임과 같은 걸음 · 고정 스텝을 낸다
 * @details 배율을 곱한 델타 하나를 넘기면 고정 스텝이 프레임 상한(6)에서 버려지고 가변 틱이 네 배 큰 델타를 받는다.
 */
SW_TEST_CASE( FrameTimestepTest, ScaledFramesGiveTheSameStepsAsOneTimesFrames )
{
    constexpr float32 kFrameSeconds = 1.0f / 60.0f;
    FrameTimestep        oneTimes;
    FrameTimestep        fast;
    oneTimes.configure( makeTimestepDefaults() );
    oneTimes.start();
    fast.configure( makeTimestepDefaults() );
    fast.start();

    FrameStepSum expected{};
    for ( uint32 frameIndex = 0; frameIndex < 120; ++frameIndex )
    {
        addFrameSteps( oneTimes, oneTimes.advance( 1.0f, RealSeconds{ kFrameSeconds } ), 1.0f, expected );
    }
    FrameStepSum actual{};
    for ( uint32 frameIndex = 0; frameIndex < 30; ++frameIndex )
    {
        addFrameSteps( fast, fast.advance( 4.0f, RealSeconds{ kFrameSeconds } ), 4.0f, actual );
    }

    SW_EXPECT_EQUAL( expected._stepCount, actual._stepCount );
    SW_EXPECT_EQUAL( expected._fixedStepCount, actual._fixedStepCount );
    SW_EXPECT_NEAR( expected._deltaSeconds, actual._deltaSeconds, 1e-5f );
    SW_EXPECT_NEAR( kFrameSeconds, actual._maxDeltaSeconds, 1e-6f );
}

/** @brief [FrameTimestepTest] 소수 배속은 남는 몫을 누적한다 — 2.5 배속 두 프레임은 다섯 걸음이다 */
SW_TEST_CASE( FrameTimestepTest, FractionalScaleCarriesTheRemainder )
{
    FrameTimestep timeline;
    timeline.configure( makeTimestepDefaults() );
    timeline.start();

    FrameStepSum first{};
    addFrameSteps( timeline, timeline.advance( 2.5f, RealSeconds{ 1.0f / 60.0f } ), 2.5f, first );
    FrameStepSum second{};
    addFrameSteps( timeline, timeline.advance( 2.5f, RealSeconds{ 1.0f / 60.0f } ), 2.5f, second );

    SW_EXPECT_EQUAL( 2u, first._stepCount );
    SW_EXPECT_EQUAL( 3u, second._stepCount );
}

/**
 * @brief [FrameTimestepTest] 벽시계 실행은 걸음 수를 상한에서 자르고(걸음을 키우지 않는다), 고정 프레임 델타 실행은 자르지 않는다
 */
SW_TEST_CASE( FrameTimestepTest, OnlyWallClockRunsCapTheStepCount )
{
    ManualClock clock = makeClock();
    FrameTimestep  timeline{ clock };
    timeline.configure( makeTimestepDefaults() );
    timeline.start();

    clock.advance( sw::Duration::fromMilliseconds( 20 ) );
    FrameStepSum capped{};
    addFrameSteps( timeline, timeline.advance( 16.0f ), 16.0f, capped );
    SW_EXPECT_EQUAL( 8u, capped._stepCount );
    SW_EXPECT_NEAR( 0.02f, capped._maxDeltaSeconds, 1e-6f );
    SW_EXPECT_TRUE( timeline.isStepCapped() ); // 호스트가 이것을 보고 한 번 로그를 남긴다

    FrameStepSum deterministic{};
    addFrameSteps( timeline, timeline.advance( 16.0f, RealSeconds{ 1.0f / 60.0f } ), 16.0f, deterministic );
    SW_EXPECT_EQUAL( 16u, deterministic._stepCount );
    SW_EXPECT_FALSE( timeline.isStepCapped() );

    (void)timeline.advance( 8.0f );
    SW_EXPECT_FALSE( timeline.isStepCapped() ); // 상한과 같으면 다 난다
}

/**
 * @brief [FrameTimestepTest] 남은 걸음 루프는 씬 진행 → 결정적 시계 → 다음 걸음의 게임 갱신 순서로 돌고, 종료 요청 · 걸음 안의 정지 · 호스트가 닫은 프레임에서 멈춘다
 * @details 변이: 호스트가 프레임을 닫았는데 다음 걸음을 하나 더 돌리면 조건 대기가 1 배속보다 한 걸음 늦게 놓인다.
 */
SW_TEST_CASE( FrameTimestepTest, PendingStepsDriveTheHostInOrder )
{
    enum class Call : uint8
    {
        AdvanceScene,
        AdvanceClock,
        UpdateGame
    };
    struct RecordingStepHost
    {
        vector<Call> _listCall;
        float32      _timeScale{ 4.0f };
        float32      _scaleAfterFirstStep{ 4.0f };
        GameSeconds  _sceneDelta{};
        uint32       _endFrameAfterSceneCount{ 0 }; ///< 씬 진행을 이만큼 돈 뒤 프레임을 닫는다(0 = 닫지 않는다)
        uint32       _sceneCount{ 0 };
        bool         _bQuitAfterFirstStep{ false };
        bool         _bQuit{ false };

        bool         isQuitRequested() const { return _bQuit; }
        float32      getTimeScale() const { return _timeScale; }
        void         advanceStepClock() { _listCall.push_back( Call::AdvanceClock ); }
        void         updateGameStep( const FrameTimestep::Time& ) { _listCall.push_back( Call::UpdateGame ); }
        GameStepFlow advanceGameStep( GameSeconds deltaTime )
        {
            _listCall.push_back( Call::AdvanceScene );
            _sceneDelta += deltaTime;
            _timeScale = _scaleAfterFirstStep;
            _bQuit     = _bQuitAfterFirstStep;
            return ++_sceneCount == _endFrameAfterSceneCount ? GameStepFlow::EndFrame : GameStepFlow::Continue;
        }
    };

    constexpr float32 kFrameSeconds = 1.0f / 60.0f;
    FrameTimestep        timeline;
    timeline.configure( makeTimestepDefaults() );
    timeline.start();

    RecordingStepHost         full{};
    const optional<FrameTimestep::Time> last = timeline.runPendingSteps( timeline.advance( 4.0f, RealSeconds{ kFrameSeconds } ), full );
    SW_REQUIRE_EQUAL( size_t{ 9 }, full._listCall.size() );
    for ( size_t index = 0; index < full._listCall.size(); ++index )
    {
        SW_EXPECT_TRUE( full._listCall[index] == static_cast<Call>( index % 3 ) );
    }
    SW_EXPECT_NEAR( kFrameSeconds * 3.0f, full._sceneDelta.count(), 1e-6f ); // 마지막 걸음은 부른 쪽의 `Engine::update` 가 흘린다
    SW_REQUIRE_TRUE( last.has_value() );
    SW_EXPECT_NEAR( kFrameSeconds, last->_deltaTime.count(), 1e-6f );

    RecordingStepHost stopping{};
    stopping._scaleAfterFirstStep     = 0.0f;
    const optional<FrameTimestep::Time> stopped = timeline.runPendingSteps( timeline.advance( 4.0f, RealSeconds{ kFrameSeconds } ), stopping );
    SW_EXPECT_EQUAL( size_t{ 3 }, stopping._listCall.size() );
    SW_REQUIRE_TRUE( stopped.has_value() );
    SW_EXPECT_EQUAL( 0.0f, stopped->_deltaTime.count() );

    RecordingStepHost quit{};
    quit._bQuitAfterFirstStep = true;
    (void)timeline.runPendingSteps( timeline.advance( 4.0f, RealSeconds{ kFrameSeconds } ), quit );
    SW_EXPECT_EQUAL( size_t{ 3 }, quit._listCall.size() );

    // 둘째 걸음의 씬 진행 뒤에 호스트가 프레임을 닫는다 — 셋째 걸음의 게임 갱신을 돌지 않고, 부른 쪽이 진행할 걸음이 없다.
    RecordingStepHost ending{};
    ending._endFrameAfterSceneCount = 2;
    const optional<FrameTimestep::Time> ended = timeline.runPendingSteps( timeline.advance( 4.0f, RealSeconds{ kFrameSeconds } ), ending );
    SW_EXPECT_FALSE( ended.has_value() );
    SW_REQUIRE_EQUAL( size_t{ 4 }, ending._listCall.size() ); // 씬 → 시계 → 게임 → 씬
    SW_EXPECT_TRUE( ending._listCall.back() == Call::AdvanceScene );
    SW_EXPECT_NEAR( kFrameSeconds * 2.0f, ending._sceneDelta.count(), 1e-6f );
    SW_EXPECT_FALSE( FrameTimestepTestAccess::hasPendingStep( timeline ) );
}

/** @brief [FrameTimestepTest] 걸음 안에서 배속을 바꾸면(정지) 남은 걸음을 버린다 */
SW_TEST_CASE( FrameTimestepTest, ChangingTheScaleDuringAFrameDropsTheRemainingSteps )
{
    FrameTimestep timeline;
    timeline.configure( makeTimestepDefaults() );
    timeline.start();

    (void)timeline.advance( 4.0f, RealSeconds{ 1.0f / 60.0f } );
    SW_REQUIRE_TRUE( FrameTimestepTestAccess::hasPendingStep( timeline ) );
    const FrameTimestep::Time stopped = FrameTimestepTestAccess::nextStep( timeline, 0.0f );

    SW_EXPECT_NEAR( 0.0f, stopped._deltaTime.count(), 1e-6f );
    SW_EXPECT_EQUAL( 0u, stopped._fixedStepCount );
    SW_EXPECT_FALSE( FrameTimestepTestAccess::hasPendingStep( timeline ) );
}

/**
 * @brief [FrameTimestepTest] 막 만든 것은 설정 전이고, configure 한 값이 그대로 정책이다(다른 값으로 몰래 바꾸지 않는다)
 * @details 값의 출처는 설정 파일 하나다. 범위 밖 값은 설정 로드(`Min`)가 막고, 여기 오는 값은 그대로 쓴다.
 */
SW_TEST_CASE( FrameTimestepTest, UnconfiguredTimelineWaitsForTheConfiguredPolicy )
{
    FrameTimestep timeline;
    SW_EXPECT_FALSE( FrameTimestepTestAccess::isConfigured( timeline ) );
    timeline.configure( makeTimestepDefaults() );
    SW_EXPECT_TRUE( FrameTimestepTestAccess::isConfigured( timeline ) );
    timeline.start();

    // 정책만 본다 — 경과는 덮어쓴 프레임 시간으로 준다(벽시계를 재우지 않는다).
    const FrameTimestep::Time frame = timeline.advance( 1.0f, RealSeconds{ kLongerThanAnyClamp.toSecondsFloat32() } );

    const FrameTimestep::Params policy = makeTimestepDefaults();
    SW_EXPECT_NEAR( policy._maxFrameDeltaTime, frame._deltaTime.count(), 0.0001f );
    SW_EXPECT_NEAR( policy._fixedDeltaTime, frame._fixedDeltaTime.count(), 0.0001f );
    SW_EXPECT_TRUE_MSG( frame._fixedStepCount <= policy._maxFixedStepPerFrame, "상한을 넘겨 스텝을 돌렸다" );
    // 둘의 몫은 6 이다 — 부동소수 나눗셈이라 5 로 떨어질 수 있어 아래를 열어 둔다.
    SW_EXPECT_TRUE( frame._fixedStepCount >= 5u );
}

/**
 * @brief [FrameTimestepTest] 만들어 두고 한참 뒤에 start 해도 첫 델타는 "방금" 부터다
 * @details `App` 은 이 객체를 멤버로 만들어 두고 창·RHI·모듈을 다 세운 뒤에야 `start()` 를
 *          부른다. 그 사이의 시간이 첫 델타에 섞이면 첫 프레임이 상한 가득한 고정 스텝을 돌아
 *          시작하자마자 한 박자 건너뛴 것처럼 보인다. 옛 프레임 타이머의 "첫 델타가 부팅 이후
 *          시간" 함정과 같은 자리를 이 층에서도 막아 둔다.
 */
SW_TEST_CASE( FrameTimestepTest, StartRewindsTheTimerBeforeTheFirstFrame )
{
    ManualClock clock = makeClock();
    FrameTimestep  timeline{ clock };
    timeline.configure( FrameTimestep::Params{ 0.25f, 0.0625f, 8, 8 } );

    // 만든 시점과 루프 진입 사이에 시간이 흐른다.
    clock.advance( kLongerThanAnyClamp );
    timeline.start();

    // 루프에 들어가 한 프레임(0.1 초)을 보낸다. 타이머가 아예 돌지 않았다면 0 이고, start 이전의 시간이 섞이면 상한(0.25)이다.
    clock.advance( sw::Duration::fromMilliseconds( 100 ) );
    const FrameTimestep::Time firstFrame = timeline.advance();
    SW_EXPECT_NEAR( 0.1f, firstFrame._deltaTime.count(), 1e-5f );
}

/**
 * @brief [FrameTimestepTest] 덮어쓴 프레임 시간은 벽시계를 무시한다 — 프레임마다 그 시간, 고정 스텝은 정확히 한 번(자동화 시나리오의 1/60)
 * @details 시나리오 파일이 적는 값(`0.0166667`)은 고정 델타(1/60)보다 아주 조금 크다 — 누산 반올림으로 한 프레임이 0 스텝 · 다음이 2 스텝이 되면
 *          같은 시나리오가 프레임마다 다른 물리 스텝을 본다.
 */
SW_TEST_CASE( FrameTimestepTest, OverrideFrameSecondsIgnoresTheWallClock )
{
    ManualClock clock = makeClock();
    FrameTimestep  timeline{ clock };
    timeline.configure( FrameTimestep::Params{ 0.1f, 1.0f / 60.0f, 6, 8 } );
    timeline.start();

    for ( const float32 overrideSeconds : { 1.0f / 60.0f, 0.0166667f } )
    {
        for ( uint32 frameIndex = 0; frameIndex < 600; ++frameIndex )
        {
            // 벽시계를 한 번 크게 흔든다 — 덮어쓴 시간이면 결과가 같아야 한다.
            if ( frameIndex == 3 )
                clock.advance( kLongerThanAnyClamp );
            const FrameTimestep::Time frame = timeline.advance( 1.0f, RealSeconds{ overrideSeconds } );
            SW_EXPECT_NEAR( overrideSeconds, frame._deltaTime.count(), 1e-6f );
            SW_EXPECT_EQUAL( 1u, frame._fixedStepCount );
        }
    }
}

/**
 * @brief [FrameTimestepTest] 시간 배율 0(정지 메뉴)이어도 실제 경과(`_unscaledDeltaTime`)는 흐른다 — UI · 화면 전환 페이드가 그 값으로 돈다
 * @details 게임 시간만 있으면 정지 메뉴가 뜬 동안 로딩 페이드가 반쯤 검은 채로 멈춘다. 실제 경과도 최대 델타로 자른다.
 */
SW_TEST_CASE( FrameTimestepTest, UnscaledDeltaIgnoresTheTimeScale )
{
    FrameTimestep timeline;
    timeline.configure( FrameTimestep::Params{ 0.1f, 1.0f / 60.0f, 6, 8 } );
    timeline.start();
    const FrameTimestep::Time paused = timeline.advance( 0.0f, RealSeconds{ 0.02f } );
    SW_EXPECT_NEAR( 0.0f, paused._deltaTime.count(), 1e-6f );
    SW_EXPECT_EQUAL( 0u, paused._fixedStepCount );
    SW_EXPECT_NEAR( 0.02f, paused._unscaledDeltaTime.count(), 1e-6f );
    const FrameTimestep::Time fast = timeline.advance( 4.0f, RealSeconds{ 0.5f } );
    SW_EXPECT_NEAR( 0.1f, fast._unscaledDeltaTime.count(), 1e-6f ); // 최대 델타로 자른 값, 배율은 곱하지 않는다
    FrameStepSum sum{};
    addFrameSteps( timeline, fast, 4.0f, sum );
    SW_EXPECT_EQUAL( 4u, sum._stepCount );
    SW_EXPECT_NEAR( 0.4f, sum._deltaSeconds, 1e-5f );
}

/** @brief [FrameTimestepTest] 자식 역할: 0 고정 스텝 정책을 건다. 멈춰야 한다(단언만이면 단언 없는 구성이 앞 정책 0 을 남겨 시간이 멈췄다). */
SW_TEST_CHILD_ROLE( FrameTimestepTest, ZeroPolicyChild )
{
    FrameTimestep timeline;
    timeline.configure( FrameTimestep::Params{ 0.1f, 0.0f, 6, 8 } );
    SW_EXPECT_TRUE( false ); // 여기까지 오면 멈추지 않은 것이다
}

/** @brief [FrameTimestepTest] 0 이하 시간 정책은 모든 구성에서 까닭을 남기고 프로세스를 멈춘다(0 이 아닌 종료 코드) */
SW_TEST_CASE( FrameTimestepTest, ZeroPolicyStopsTheProcess, ._pTags = "slow", ._timeout = Duration::fromSeconds( 180 ) )
{
    const test::ChildRunResult child = test::ChildRunResult::runChildRole( "FrameTimestepTest.ZeroPolicyChild", {}, Duration::fromSeconds( 120 ) );
    SW_EXPECT_TRUE_MSG( child._exitCode.has_value() && *child._exitCode != 0, child.getOutputTail() );
    SW_EXPECT_TRUE_MSG( StringUtil::contains( child._output, "FrameTimestep needs positive time policy values" ), child.getOutputTail() );
}

SW_TEST_FILE_END()
