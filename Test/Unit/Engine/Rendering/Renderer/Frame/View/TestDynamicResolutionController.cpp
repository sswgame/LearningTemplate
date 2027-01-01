#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Renderer/Frame/View/DynamicResolutionController.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestDynamicResolutionController )

// 자동 렌더 배율 조정기 — GPU 프레임 표본으로 예산을 깨면 내리고, 하한에서 멈추고, 여유가 오래 가야 올리고, 같은 순번은 한 번만 세고,
// 단계 뒤 표본을 버리고, 타임스탬프 없는 시계면 열 상한만 걸고, 프레임 상한이 있으면 그 주기가 예산이고, 틀린 설정은 거절한다. 렌더러 없는 순수 계산.

using namespace sw;

namespace
{
    DynamicResolutionThermalLimit makeThermalLimit( float32 budgetRatio, float32 maxScale )
    {
        DynamicResolutionThermalLimit limit;
        limit._budgetRatio = budgetRatio;
        limit._maxScale    = maxScale;
        return limit;
    }

    /** @brief 엔진 설정 `_render._autoRenderScale` 과 같은 모양의 설정입니다(연속 수만 짧게). 버리는 표본은 0 — 따로 보는 테스트가 켠다. */
    DynamicResolutionSettings makeConfig()
    {
        DynamicResolutionSettings config;
        config._budget           = Duration::fromMilliseconds( 16.7 );
        config._minScale         = 0.5f;
        config._stepDown         = 0.1f;
        config._stepUp           = 0.05f;
        config._overRatio        = 1.05f;
        config._headroomRatio    = 0.8f;
        config._downFrames       = 3;
        config._upFrames         = 5;
        config._discardSamples   = 0;
        config._thermalLight     = makeThermalLimit( 1.0f, 1.0f );
        config._thermalModerate  = makeThermalLimit( 0.9f, 0.85f );
        config._thermalSevere    = makeThermalLimit( 0.8f, 0.7f );
        config._thermalCritical  = makeThermalLimit( 0.7f, 0.5f );
        config._thermalEmergency = makeThermalLimit( 0.7f, 0.5f );
        config._thermalShutdown  = makeThermalLimit( 0.7f, 0.5f );
        return config;
    }

    /** @brief 순번이 하나씩 오르는 표본을 @p count 개 넣습니다(렌더 스레드가 프레임마다 하나씩 읽은 것과 같다). */
    class SampleSequence
    {
    public:
        void feed( DynamicResolutionController& adjuster, float32 gpuMs, uint32 count )
        {
            for ( uint32 index = 0; index < count; ++index )
            {
                ++_serial;
                adjuster.update( GPUFrameSample{ _serial, gpuMs } );
            }
        }

    private:
        uint32 _serial{ 0 };
    };

    constexpr float32 kTolerance = 1.0e-5f;
} // namespace

SW_TEST_CASE( RenderScaleAdjusterTest, StaysAtOneWithinBudget )
{
    DynamicResolutionController adjuster;
    SampleSequence      samples;
    SW_EXPECT_TRUE( adjuster.configure( makeConfig() ) );
    samples.feed( adjuster, 16.7f, 100 ); // 예산 그대로는 깬 것이 아니다
    SW_EXPECT_NEAR( 1.0f, adjuster.getScale(), kTolerance );
}

SW_TEST_CASE( RenderScaleAdjusterTest, StepsDownAfterConsecutiveOverBudget )
{
    DynamicResolutionController adjuster;
    SampleSequence      samples;
    SW_EXPECT_TRUE( adjuster.configure( makeConfig() ) );
    samples.feed( adjuster, 25.0f, 2 );
    SW_EXPECT_NEAR( 1.0f, adjuster.getScale(), kTolerance );
    samples.feed( adjuster, 10.0f, 1 ); // 연속이 끊기면 다시 센다
    samples.feed( adjuster, 25.0f, 2 );
    SW_EXPECT_NEAR( 1.0f, adjuster.getScale(), kTolerance );
    samples.feed( adjuster, 25.0f, 1 );
    SW_EXPECT_NEAR( 0.9f, adjuster.getScale(), kTolerance );
}

SW_TEST_CASE( RenderScaleAdjusterTest, StopsAtMinScale )
{
    DynamicResolutionController adjuster;
    SampleSequence      samples;
    SW_EXPECT_TRUE( adjuster.configure( makeConfig() ) );
    samples.feed( adjuster, 40.0f, 300 );
    SW_EXPECT_NEAR( 0.5f, adjuster.getScale(), kTolerance );
}

SW_TEST_CASE( RenderScaleAdjusterTest, StepsUpSlowlyAndCapsAtOne )
{
    DynamicResolutionController adjuster;
    SampleSequence      samples;
    SW_EXPECT_TRUE( adjuster.configure( makeConfig() ) );
    samples.feed( adjuster, 40.0f, 6 ); // 0.8
    samples.feed( adjuster, 8.0f, 4 );
    SW_EXPECT_NEAR( 0.8f, adjuster.getScale(), kTolerance );
    samples.feed( adjuster, 8.0f, 1 );
    SW_EXPECT_NEAR( 0.85f, adjuster.getScale(), kTolerance );
    samples.feed( adjuster, 8.0f, 200 );
    SW_EXPECT_NEAR( 1.0f, adjuster.getScale(), kTolerance );
}

SW_TEST_CASE( RenderScaleAdjusterTest, MiddleBandHoldsScale )
{
    DynamicResolutionController adjuster;
    SampleSequence      samples;
    SW_EXPECT_TRUE( adjuster.configure( makeConfig() ) );
    samples.feed( adjuster, 40.0f, 3 );   // 0.9
    samples.feed( adjuster, 15.0f, 200 ); // 여유(예산의 0.8배 = 13.4)도 깸(17.5)도 아닌 구간
    SW_EXPECT_NEAR( 0.9f, adjuster.getScale(), kTolerance );
}

/**
 * @brief [RenderScaleAdjusterTest] 감사 RN-8 "16.67 ms 고정에서 배율 복귀": vsync 60 Hz 면 벽시계는 늘 16.67 ms 라 여유가 서지 않았다.
 *        GPU 시간은 부하가 걷히면 예산 아래로 내려가므로 `_upFrames` × 단계 수 표본 안에 1.0 으로 돌아온다.
 */
SW_TEST_CASE( RenderScaleAdjusterTest, ScaleReturnsWhenGPUHasHeadroomAtFixedVsyncInterval )
{
    DynamicResolutionController         adjuster;
    SampleSequence              samples;
    DynamicResolutionSettings config = makeConfig();
    SW_EXPECT_TRUE( adjuster.configure( config ) );
    samples.feed( adjuster, 30.0f, config._downFrames * 5u ); // 무거운 장면 — 0.5 까지
    SW_EXPECT_NEAR( 0.5f, adjuster.getScale(), kTolerance );
    // 부하가 걷혔다. 화면은 여전히 16.67 ms 마다 바뀌지만(vsync) GPU 는 6 ms 만 쓴다.
    const uint32 stepCount = 10; // (1 - 0.5) / 0.05
    samples.feed( adjuster, 6.0f, config._upFrames * stepCount );
    SW_EXPECT_NEAR( 1.0f, adjuster.getScale(), kTolerance );
}

/** @brief [RenderScaleAdjusterTest] 같은 순번의 표본(시계가 아직 새 프레임을 읽지 못했다)은 한 번만 센다. 순번 0(아직 없음)은 세지 않는다. */
SW_TEST_CASE( RenderScaleAdjusterTest, SameSerialCountsOnce )
{
    DynamicResolutionController adjuster;
    SW_EXPECT_TRUE( adjuster.configure( makeConfig() ) );
    for ( uint32 index = 0; index < 10; ++index )
    {
        adjuster.update( GPUFrameSample{ 0, 40.0f } );
        adjuster.update( GPUFrameSample{ 7, 40.0f } );
    }
    SW_EXPECT_NEAR( 1.0f, adjuster.getScale(), kTolerance ); // 깬 표본은 하나뿐이다(내림은 셋)
    adjuster.update( GPUFrameSample{ 8, 40.0f } );
    adjuster.update( GPUFrameSample{ 9, 40.0f } );
    SW_EXPECT_NEAR( 0.9f, adjuster.getScale(), kTolerance );
}

/** @brief [RenderScaleAdjusterTest] 단계를 바꾼 뒤 `_discardSamples` 개의 표본은 옛 배율로 그린 프레임이라 버린다 — 연속으로 두 단계 내려가지 않는다. */
SW_TEST_CASE( RenderScaleAdjusterTest, SamplesAfterAStepAreDiscarded )
{
    DynamicResolutionController         adjuster;
    SampleSequence              samples;
    DynamicResolutionSettings config = makeConfig();
    config._discardSamples             = 4;
    SW_EXPECT_TRUE( adjuster.configure( config ) );
    samples.feed( adjuster, 40.0f, 3 );
    SW_EXPECT_NEAR( 0.9f, adjuster.getScale(), kTolerance );
    samples.feed( adjuster, 40.0f, 4 + 2 ); // 버림 넷 + 둘 — 아직 셋이 아니다
    SW_EXPECT_NEAR( 0.9f, adjuster.getScale(), kTolerance );
    samples.feed( adjuster, 40.0f, 1 );
    SW_EXPECT_NEAR( 0.8f, adjuster.getScale(), kTolerance );
}

/** @brief [RenderScaleAdjusterTest] 타임스탬프가 없는 시계(Unsupported)면 표본으로 내린 배율을 버리고 열 상한만 건다. 데우는 중 · 꺼짐 · 준비는 받는다. */
SW_TEST_CASE( RenderScaleAdjusterTest, UnsupportedClockKeepsOnlyThermalCap )
{
    DynamicResolutionController adjuster;
    SampleSequence      samples;
    SW_EXPECT_TRUE( adjuster.configure( makeConfig() ) );
    SW_EXPECT_TRUE( adjuster.applyTimerState( GPUFrameTimerState::Off ) ); // 원한다는 표시가 렌더 스레드에 닿기 전
    SW_EXPECT_TRUE( adjuster.applyTimerState( GPUFrameTimerState::WarmingUp ) );
    SW_EXPECT_TRUE( adjuster.applyTimerState( GPUFrameTimerState::Ready ) );
    samples.feed( adjuster, 40.0f, 3 );
    SW_EXPECT_NEAR( 0.9f, adjuster.getScale(), kTolerance );

    GPUFrameTimer clock;
    clock.setWanted( true );
    std::ignore = clock.readBack( nullptr, false ); // 타임스탬프 능력이 없는 디바이스
    SW_EXPECT_FALSE( adjuster.applyTimerState( clock.getState() ) );
    SW_EXPECT_NEAR( 1.0f, adjuster.getScale(), kTolerance );
    adjuster.setThermalStatus( ThermalStatus::Severe ); // 타임스탬프가 없어도 열 상한은 걸린다
    SW_EXPECT_FALSE( adjuster.applyTimerState( clock.getState() ) );
    SW_EXPECT_NEAR( 0.7f, adjuster.getScale(), kTolerance );
    adjuster.setThermalStatus( ThermalStatus::None ); // 오를 근거(표본)가 없으니 식으면 바로 1 로
    SW_EXPECT_FALSE( adjuster.applyTimerState( clock.getState() ) );
    SW_EXPECT_NEAR( 1.0f, adjuster.getScale(), kTolerance );
}

/** @brief [RenderScaleAdjusterTest] 프레임 상한이 있으면 GPU 예산은 설정의 `_budget` 이 아니라 그 상한의 프레임 주기다. */
SW_TEST_CASE( RenderScaleAdjusterTest, FrameRateLimitSetsTheBudget )
{
    DynamicResolutionController adjuster;
    SampleSequence              samples;
    SW_EXPECT_TRUE( adjuster.configure( makeConfig() ) );
    adjuster.setFrameRateLimit( 30 );
    samples.feed( adjuster, 25.0f, 10 ); // 33.3 ms 예산 안
    SW_EXPECT_NEAR( 1.0f, adjuster.getScale(), kTolerance );
    adjuster.setFrameRateLimit( 0 );
    samples.feed( adjuster, 25.0f, 3 ); // 설정의 16.7 ms 를 깬다
    SW_EXPECT_NEAR( 0.9f, adjuster.getScale(), kTolerance );
}

/** @brief [RenderScaleAdjusterTest] 열 상태마다 배율 상한이 설정의 `_maxScale` 이고, Unknown · None 은 제한하지 않는다. 상한이 지금 배율보다 낮으면 바로 내린다. */
SW_TEST_CASE( RenderScaleAdjusterTest, ThermalStatusCapsScale )
{
    DynamicResolutionController adjuster;
    SW_EXPECT_TRUE( adjuster.configure( makeConfig() ) );
    const struct
    {
        ThermalStatus _status;
        float32       _maxScale;
    } arrCase[] = {
        {  ThermalStatus::Unknown,  1.0f},
        {     ThermalStatus::None,  1.0f},
        {    ThermalStatus::Light,  1.0f},
        { ThermalStatus::Moderate, 0.85f},
        {   ThermalStatus::Severe,  0.7f},
        { ThermalStatus::Critical,  0.5f},
        {ThermalStatus::Emergency,  0.5f},
        { ThermalStatus::Shutdown,  0.5f},
    };
    for ( const auto& testCase : arrCase )
    {
        adjuster.setThermalStatus( testCase._status );
        SW_EXPECT_NEAR( testCase._maxScale, adjuster.getMaxScale(), kTolerance );
    }
    adjuster.setThermalStatus( ThermalStatus::None );
    SW_EXPECT_NEAR( 0.5f, adjuster.getScale(), kTolerance ); // 식으면 상한만 풀리고 배율은 여유 표본으로 오른다
    adjuster.reset();
    SW_EXPECT_NEAR( 1.0f, adjuster.getScale(), kTolerance );
    adjuster.setThermalStatus( ThermalStatus::Severe );
    SW_EXPECT_NEAR( 0.7f, adjuster.getScale(), kTolerance ); // 기다리지 않고 바로 상한으로
}

/** @brief [RenderScaleAdjusterTest] 열 상한 아래에서만 오르고, 식으면 상한이 풀려 다시 한 단계씩 오른다. 상한이 걸린 동안 reset 도 상한으로 돌아간다. */
SW_TEST_CASE( RenderScaleAdjusterTest, ThermalCapHoldsStepUpUntilCooled )
{
    DynamicResolutionController adjuster;
    SampleSequence      samples;
    SW_EXPECT_TRUE( adjuster.configure( makeConfig() ) );
    adjuster.setThermalStatus( ThermalStatus::Moderate );
    samples.feed( adjuster, 8.0f, 200 ); // 여유가 길어도 0.85 를 넘지 않는다
    SW_EXPECT_NEAR( 0.85f, adjuster.getScale(), kTolerance );
    adjuster.reset();
    SW_EXPECT_NEAR( 0.85f, adjuster.getScale(), kTolerance );
    adjuster.setThermalStatus( ThermalStatus::None );
    SW_EXPECT_NEAR( 0.85f, adjuster.getScale(), kTolerance ); // 식어도 튀어 오르지 않는다
    samples.feed( adjuster, 8.0f, 5 );
    SW_EXPECT_NEAR( 0.9f, adjuster.getScale(), kTolerance );
}

/** @brief [RenderScaleAdjusterTest] 열 단계의 `_budgetRatio` 가 예산을 줄여, 평소 예산 안의 GPU 시간도 깬 것으로 센다. */
SW_TEST_CASE( RenderScaleAdjusterTest, ThermalBudgetRatioStepsDownEarlier )
{
    DynamicResolutionController adjuster;
    SampleSequence      samples;
    SW_EXPECT_TRUE( adjuster.configure( makeConfig() ) );
    samples.feed( adjuster, 15.0f, 10 ); // 16.7 ms 예산 안
    SW_EXPECT_NEAR( 1.0f, adjuster.getScale(), kTolerance );
    adjuster.setThermalStatus( ThermalStatus::Moderate ); // 상한 0.85 로 바로 내린다
    adjuster.setThermalStatus( ThermalStatus::Light );    // 예산은 그대로(1.0), 상한 1
    samples.feed( adjuster, 15.0f, 10 );
    SW_EXPECT_NEAR( 0.85f, adjuster.getScale(), kTolerance ); // 깸도 여유도 아니다
    adjuster.setThermalStatus( ThermalStatus::Severe );       // 상한 0.7, 예산 16.7 x 0.8 = 13.4 ms
    samples.feed( adjuster, 15.0f, 3 );                       // 15 > 13.4 x 1.05 — 깸
    SW_EXPECT_NEAR( 0.6f, adjuster.getScale(), kTolerance );
}

/** @brief [RenderScaleAdjusterTest] 열 단계 제한은 범위 안이고, 뜨거운 단계일수록 느슨해지지 않아야 한다. */
SW_TEST_CASE( RenderScaleAdjusterTest, RejectsInvalidThermalLimits )
{
    DynamicResolutionController         adjuster;
    DynamicResolutionSettings config = makeConfig();
    config._thermalSevere._maxScale    = 0.4f; // _minScale(0.5) 아래
    SW_EXPECT_TRUE( adjuster.configure( config ) == false );
    config                            = makeConfig();
    config._thermalCritical._maxScale = 0.8f; // Severe(0.7)보다 느슨하다
    SW_EXPECT_TRUE( adjuster.configure( config ) == false );
    config                            = makeConfig();
    config._thermalLight._budgetRatio = 0.0f;
    SW_EXPECT_TRUE( adjuster.configure( config ) == false );
}

SW_TEST_CASE( RenderScaleAdjusterTest, RejectsInvalidConfig )
{
    DynamicResolutionController         adjuster;
    DynamicResolutionSettings config = makeConfig();
    config._stepUp                     = config._stepDown; // 진동한다
    SW_EXPECT_TRUE( ValidationContext::validateToExpected( config, {} ).has_value() == false );
    SW_EXPECT_TRUE( adjuster.configure( config ) == false );
    config           = makeConfig();
    config._minScale = 0.0f;
    SW_EXPECT_TRUE( adjuster.configure( config ) == false );
    config             = makeConfig();
    config._downFrames = 0;
    SW_EXPECT_TRUE( adjuster.configure( config ) == false );
    SW_EXPECT_TRUE( ValidationContext::validateToExpected( DynamicResolutionSettings{}, {} ).has_value() == false ); // 파일이 빈 칸을 남기면 거절한다(기본값이 없다)
    SW_EXPECT_NEAR( 1.0f, adjuster.update( GPUFrameSample{ 1, 100.0f } ), kTolerance );                                // 설정 전에는 건드리지 않는다
}

SW_TEST_FILE_END()
