// RenderStabilityConditionsTest — 사진 앞 렌더 정착 조건의 판정(`RenderStabilityConditions`)은 해당 없음 · 준비됨 · 진행 중의 세 값이고, 진행 중의 진척은 기다리는 동안 바뀐다.
#include "pch.h"

#include "Dev/Tools/Client/Automation/Watches/RenderStabilityConditions.h"

#include "Engine/Diagnostics/Automation/AutomationReadiness.h"
#include "Engine/Rendering/Renderer/Frame/View/FrameViewTarget.h"
#include "Engine/Rendering/Renderer/Frame/View/RenderConvergenceSample.h"
#include "Engine/Rendering/Renderer/Frame/View/TemporalJitterSequence.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Diagnostics/Automation/AutomationReadinessTestAccess.h"

SW_TEST_FILE_BEGIN( TestRenderStabilityConditions )

using namespace sw;

/**
 * @brief [RenderStabilityConditionsTest] TAA 조건은 카메라 정지 프레임만 본다 — 캐릭터가 늘 숨 쉬는 장면(물체 정지 프레임 0)도 서고, TAA 를 돌리지 않는 뷰는 해당 없음이다
 * @details 변이: 물체까지 본 정지 프레임(`_stillFrameCount`)을 보면 둘째 단언이 진다. TAA 를 안 돌리는 뷰를 진행 중으로 두면 첫 단언이 진다(Forward 뷰가 시한까지 기다렸다 — 실패 1).
 */
SW_TEST_CASE( RenderStabilityConditionsTest, TemporalAccumulationLooksAtTheCameraOnly )
{
    RenderConvergenceSample sample{};
    sample._bTemporalAccumulation = SW_FALSE;
    SW_EXPECT_TRUE( AutomationReadinessTestAccess::isNotApplicable( RenderStabilityConditions::evaluateTemporalAccumulation( sample, 16 ) ) );
    sample._bTemporalAccumulation   = SW_TRUE;
    sample._stillFrameCount         = 0; // 캐릭터가 숨 쉰다
    sample._cameraStillFrameCount   = 16;
    const AutomationReadiness ready = RenderStabilityConditions::evaluateTemporalAccumulation( sample, 16 );
    SW_EXPECT_FALSE( ready.isWaiting() );
    SW_EXPECT_FALSE( AutomationReadinessTestAccess::isNotApplicable( ready ) );
    sample._cameraStillFrameCount     = 5;
    const AutomationReadiness waiting = RenderStabilityConditions::evaluateTemporalAccumulation( sample, 16 );
    SW_EXPECT_TRUE( waiting.isWaiting() );
    SW_EXPECT_EQUAL( 5ull, static_cast<unsigned long long>( waiting.getProgress() ) ); // 진척은 쌓인 정지 프레임 수 — 카메라가 계속 움직이면 0 에 머문다
}

/**
 * @brief [RenderStabilityConditionsTest] TAA 조건은 정지 프레임이 문턱을 넘어도 지터가 바퀴의 처음(위상 0)일 때만 선다 — 다른 조건이 늦게 서도 사진이 같은 지터 위상에서 찍힌다
 * @details 변이: 위상을 보지 않으면 둘째 단언이 진다(post_process_material 의 끈 사진 · 되돌린 사진이 가장자리 0.11% 에서 갈렸다).
 */
SW_TEST_CASE( RenderStabilityConditionsTest, TemporalAccumulationWaitsForTheJitterCycleStart )
{
    RenderConvergenceSample sample{};
    sample._bTemporalAccumulation = SW_TRUE;
    sample._cameraStillFrameCount = 16;
    sample._temporalJitterPhase   = 0;
    SW_EXPECT_FALSE( RenderStabilityConditions::evaluateTemporalAccumulation( sample, 16 ).isWaiting() );
    sample._cameraStillFrameCount      = 19;
    sample._temporalJitterPhase        = 3;
    const AutomationReadiness offPhase = RenderStabilityConditions::evaluateTemporalAccumulation( sample, 16 );
    SW_EXPECT_TRUE( offPhase.isWaiting() );
    SW_EXPECT_EQUAL( 19ull, static_cast<unsigned long long>( offPhase.getProgress() ) ); // 위상을 기다리는 동안에도 진척이 늘어 정지 시한에 걸리지 않는다
    sample._cameraStillFrameCount = 24;
    sample._temporalJitterPhase   = 0;
    SW_EXPECT_FALSE( RenderStabilityConditions::evaluateTemporalAccumulation( sample, 16 ).isWaiting() );
}

/**
 * @brief [RenderStabilityConditionsTest] 주 시점보다 늦게 생긴 추가 뷰(에디터 게임 뷰)도 TAA 조건이 기다린다 — 카메라 정지 프레임은 뷰들의 최소이고, 지터 위상은 렌더러 하나라 두 뷰가 같은 프레임에 바퀴 처음에 닿는다
 * @details 프레임 흐름은 `FrameRenderer`(프레임마다 `advanceFrame`, 주 시점의 첫 프레임에 `restart`)와 `getConvergenceSample` 을 그대로 따른다.
 *          주 시점은 16 프레임에 문턱과 위상 0 을 모두 채우지만 추가 뷰는 그때 정지 프레임이 11 이라, 둘 다 채우는 다음 바퀴 처음(24)에 선다.
 *          변이: 주 시점만 더하면 16 에 서서 단언이 진다.
 */
SW_TEST_CASE( RenderStabilityConditionsTest, TemporalAccumulationWaitsForLateExtraView )
{
    constexpr uint32       kMinStillFrames = 16;
    constexpr uint32       kExtraViewFrame = 5; // 추가 뷰가 생긴 프레임(주 시점 기준)
    TemporalJitterSequence jitter;
    uint32                 mainStill  = 0;
    uint32                 extraStill = 0;
    uint32                 readyFrame = 0;
    for ( uint32 frame = 0; frame < 64u && readyFrame == 0; ++frame )
    {
        jitter.advanceFrame();
        if ( frame == 0 )
            jitter.restart(); // 주 시점의 첫 프레임은 기록을 버린다
        mainStill  = RenderConvergenceSample::advanceStillFrames( mainStill, frame == 0, true, false );
        extraStill = RenderConvergenceSample::advanceStillFrames( extraStill, frame <= kExtraViewFrame, true, false );
        RenderConvergenceSample sample{};
        sample.addTemporalView( mainStill, jitter.getNextSampleIndex( TemporalJitterSequence::kSampleCount ) );
        if ( frame >= kExtraViewFrame )
            sample.addTemporalView( extraStill, jitter.getNextSampleIndex( TemporalJitterSequence::kSampleCount ) );
        if ( RenderStabilityConditions::evaluateTemporalAccumulation( sample, kMinStillFrames ).isWaiting() == false )
            readyFrame = frame;
    }
    SW_EXPECT_EQUAL( 24u, readyFrame );
}

/** @brief [RenderStabilityConditionsTest] 실시간 GI 조건은 실시간 볼륨이 없으면 해당 없음, 오차가 문턱 이하면 준비됨, 위면 진행 중이고 프레임이 쌓이면 진척이 바뀐다 */
SW_TEST_CASE( RenderStabilityConditionsTest, RealtimeGIWaitsForTheHistory )
{
    RenderConvergenceSample sample{};
    sample._giError = 0.5f;
    SW_EXPECT_TRUE( AutomationReadinessTestAccess::isNotApplicable( RenderStabilityConditions::evaluateRealtimeGI( sample, 0.0002f ) ) );
    sample._bRealtimeGI             = SW_TRUE;
    sample._giAccumulatedFrames     = 8;
    const AutomationReadiness early = RenderStabilityConditions::evaluateRealtimeGI( sample, 0.0002f );
    sample._giAccumulatedFrames     = 9; // 갱신 주기 안에서는 오차가 그대로여도 프레임은 쌓인다 — 정지로 보지 않는다
    const AutomationReadiness later = RenderStabilityConditions::evaluateRealtimeGI( sample, 0.0002f );
    SW_EXPECT_TRUE( early.isWaiting() );
    SW_EXPECT_TRUE( later.isWaiting() );
    SW_EXPECT_TRUE( early.getProgress() != later.getProgress() );
    sample._giError = 0.0002f;
    SW_EXPECT_FALSE( RenderStabilityConditions::evaluateRealtimeGI( sample, 0.0002f ).isWaiting() );
}

/**
 * @brief [RenderStabilityConditionsTest] 기록 수렴 조건은 고정 비율 기록 가운데 첫 표본이 가장 많이 남은 몫을 문턱과 견준다
 * @details 변이: 몫의 최대 대신 마지막 기록을 두면 덜 모인 구름(0.93)을 안개(0.9)가 가려 준비됨이 된다. 비율을 적지 않은 기록은 몫이 1 이라 끝나지 않는다.
 */
SW_TEST_CASE( RenderStabilityConditionsTest, HistoryConvergenceWaitsForTheSlowestFixedWeightHistory )
{
    FrameAttachmentHistory clouds{};
    clouds._historyWeight     = 0.93f;
    clouds._accumulatedFrames = 17;
    FrameAttachmentHistory fog{};
    fog._historyWeight     = 0.9f;
    fog._accumulatedFrames = 60;
    FrameAttachmentHistory undeclared{};
    undeclared._accumulatedFrames = 200;

    RenderConvergenceSample sample{};
    SW_EXPECT_TRUE( AutomationReadinessTestAccess::isNotApplicable( RenderStabilityConditions::evaluateHistoryConvergence( sample, 0.002f ) ) );
    sample.addFixedWeightHistory( clouds._accumulatedFrames, clouds.computeFirstSampleShare() );
    sample.addFixedWeightHistory( fog._accumulatedFrames, fog.computeFirstSampleShare() );
    const AutomationReadiness waiting = RenderStabilityConditions::evaluateHistoryConvergence( sample, 0.002f );
    SW_EXPECT_TRUE( waiting.isWaiting() );
    SW_EXPECT_EQUAL( 17u, static_cast<uint32>( waiting.getProgress() ) ); // 진척은 덜 모인 구름의 프레임 수

    clouds._accumulatedFrames = 91; // 0.93^90 ≈ 0.0015
    RenderConvergenceSample later{};
    later.addFixedWeightHistory( clouds._accumulatedFrames, clouds.computeFirstSampleShare() );
    later.addFixedWeightHistory( fog._accumulatedFrames, fog.computeFirstSampleShare() );
    SW_EXPECT_FALSE( RenderStabilityConditions::evaluateHistoryConvergence( later, 0.002f ).isWaiting() );
    later.addFixedWeightHistory( undeclared._accumulatedFrames, undeclared.computeFirstSampleShare() );
    SW_EXPECT_TRUE( RenderStabilityConditions::evaluateHistoryConvergence( later, 0.002f ).isWaiting() ); // 비율을 모르는 기록이 하나라도 있으면 기다린다
}

/** @brief [RenderStabilityConditionsTest] 노출 조건은 재지 않는 뷰에서 해당 없음, 오차 상한이 문턱 이하면 준비됨, 위면 진행 중이고 상한이 줄면 진척이 바뀐다 */
SW_TEST_CASE( RenderStabilityConditionsTest, AutoExposureWaitsForTheErrorBound )
{
    RenderConvergenceSample sample{};
    sample._exposureErrorEv = 8.0f;
    SW_EXPECT_TRUE( AutomationReadinessTestAccess::isNotApplicable( RenderStabilityConditions::evaluateAutoExposure( sample, 0.05f ) ) );
    sample._bAutoExposure                  = SW_TRUE;
    const AutomationReadiness wideError    = RenderStabilityConditions::evaluateAutoExposure( sample, 0.05f );
    sample._exposureErrorEv                = 4.0f;
    const AutomationReadiness smallerError = RenderStabilityConditions::evaluateAutoExposure( sample, 0.05f );
    SW_EXPECT_TRUE( wideError.isWaiting() );
    SW_EXPECT_TRUE( smallerError.isWaiting() );
    SW_EXPECT_TRUE( wideError.getProgress() != smallerError.getProgress() );
    sample._exposureErrorEv = 0.04f;
    SW_EXPECT_FALSE( RenderStabilityConditions::evaluateAutoExposure( sample, 0.05f ).isWaiting() );
}

SW_TEST_FILE_END()
