#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/RHICapabilities.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FramePassRecorder.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderFrameSettings.h"
#include "Engine/Rendering/Renderer/Frame/View/FrameViewTarget.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPipelineAsset.h"
#include "Engine/System/Config/OcclusionCullingSettings.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestFramePassRecorderGPUCommands )

// GPU 가 간접 인자 개수를 맡을지 — 주 시점을 컬링할 수 없는 프레임은 업로드 앞에서 CPU 개수 길로 보낸다(지난 프레임의 GPU 개수로 그리지 않는다).

using namespace sw;

namespace
{
    /** @struct FramePassRecorderTestAccess @brief `FramePassRecorder` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct FramePassRecorderTestAccess
    {
        static constexpr const utf8* kCanRunTwoPhaseOcclusion = "canRunTwoPhaseOcclusion";
        static constexpr const utf8* kCanGenerateCommandsOnGPU = "canGenerateCommandsOnGPU";
        static constexpr const utf8* kSelectScreenRadiusThreshold = "selectScreenRadiusThreshold";
        static constexpr const utf8* kIsMainDirectionalShadowSlot = "isMainDirectionalShadowSlot";
        static constexpr const utf8* kComputeSizeCullFactor = "computeSizeCullFactor";

        static bool    canRunTwoPhaseOcclusion( const RHICapabilities& caps, const OcclusionCullingSettings& config, const RenderPipelineAsset& pipeline ) { return test::ReflectedMethod<bool( const RHICapabilities&, const OcclusionCullingSettings&, const RenderPipelineAsset& )>::callStatic<FramePassRecorder>( kCanRunTwoPhaseOcclusion, caps, config, pipeline ); }
        static bool    canGenerateCommandsOnGPU( bool bGPUCullingSetting, bool bCullPSOsReady, const FrameViewTarget& mainView ) { return test::ReflectedMethod<bool( bool, bool, const FrameViewTarget& )>::callStatic<FramePassRecorder>( kCanGenerateCommandsOnGPU, bGPUCullingSetting, bCullPSOsReady, mainView ); }
        static float32 selectScreenRadiusThreshold( const RenderFrameSettings& settings, bool bCameraSlot, bool bMainDirectionalShadowSlot, bool bDrawsLocalTile ) { return test::ReflectedMethod<float32( const RenderFrameSettings&, bool, bool, bool )>::callStatic<FramePassRecorder>( kSelectScreenRadiusThreshold, settings, bCameraSlot, bMainDirectionalShadowSlot, bDrawsLocalTile ); }
        static bool    isMainDirectionalShadowSlot( uint32 cullViewIndex, uint32 mainShadowSlot, uint32 cascadeSlotBase, uint32 cascadeCount ) { return test::ReflectedMethod<bool( uint32, uint32, uint32, uint32 )>::callStatic<FramePassRecorder>( kIsMainDirectionalShadowSlot, cullViewIndex, mainShadowSlot, cascadeSlotBase, cascadeCount ); }
        static float32 computeSizeCullFactor( float32 threshold, float32 projectionScaleY ) { return test::ReflectedMethod<float32( float32, float32 )>::callStatic<FramePassRecorder>( kComputeSizeCullFactor, threshold, projectionScaleY ); }
    };

    /** @brief 컬링 상수 버퍼를 만든 것처럼 핸들 · 인덱스를 채웁니다(디바이스 없이 `isReadyForCulling` 만 본다). */
    void markCullConstantReady( RenderView& view )
    {
        view._cullCb._buffer = RHIBufferHandle{ 1u };
        view._cullCb._index  = RHIBufferSRVIndex{ 1u };
    }
} // namespace

/**
 * @brief [FramePassRecorderGPUCommandsTest] 설정 · PSO · 주 시점의 시점과 그림자 컬링 상수 버퍼가 모두 있어야 GPU 가 개수를 맡는다
 * @details 변이: 주 시점 조건을 빼면 상수 버퍼가 없는 프레임도 GPU 길이 되어 둘째 · 셋째 기대가 진다.
 */
SW_TEST_CASE( FramePassRecorderGPUCommandsTest, MainViewWithoutCullConstantsKeepsCPUCounts )
{
    FrameViewTarget mainView;
    SW_EXPECT_FALSE( FramePassRecorderTestAccess::canGenerateCommandsOnGPU( true, true, mainView ) ); // 상수 버퍼를 아직 못 만들었다

    markCullConstantReady( mainView._cullInput );
    SW_EXPECT_FALSE( FramePassRecorderTestAccess::canGenerateCommandsOnGPU( true, true, mainView ) ); // 그림자 슬롯은 돌 수 없다

    markCullConstantReady( mainView._shadowCullInput );
    SW_EXPECT_TRUE( FramePassRecorderTestAccess::canGenerateCommandsOnGPU( true, true, mainView ) );
    SW_EXPECT_FALSE( FramePassRecorderTestAccess::canGenerateCommandsOnGPU( false, true, mainView ) );
    SW_EXPECT_FALSE( FramePassRecorderTestAccess::canGenerateCommandsOnGPU( true, false, mainView ) );
}

/**
 * @brief [FramePassRecorderGPUCommandsTest] 화면 크기 문턱은 시점 슬롯 · 방향광 그림자 슬롯이 따로 받고, 점광 · 스폿 타일까지 그리는 합친 칸과 점광 · 비 가림 · 추가 뷰 그림자 슬롯은 0 이다
 * @details 변이: 타일 조건을 빼면 셋째 기대가, 시점 · 그림자 값을 바꿔 쓰면 첫 둘이 진다.
 */
SW_TEST_CASE( FramePassRecorderGPUCommandsTest, ScreenRadiusThresholdPerCullSlot )
{
    RenderFrameSettings settings;
    SW_EXPECT_EQUAL( 0.01f, settings._shadowRadiusThreshold ); // 언리얼 r.Shadow.RadiusThreshold 기본값
    SW_EXPECT_EQUAL( 0.0f, settings._viewRadiusThreshold );    // 시점은 기본 끔
    settings._viewRadiusThreshold = 0.002f;

    SW_EXPECT_EQUAL( 0.002f, FramePassRecorderTestAccess::selectScreenRadiusThreshold( settings, true, false, false ) );
    SW_EXPECT_EQUAL( 0.01f, FramePassRecorderTestAccess::selectScreenRadiusThreshold( settings, false, true, false ) );
    SW_EXPECT_EQUAL( 0.0f, FramePassRecorderTestAccess::selectScreenRadiusThreshold( settings, false, true, true ) );
    SW_EXPECT_EQUAL( 0.0f, FramePassRecorderTestAccess::selectScreenRadiusThreshold( settings, false, false, false ) );

    // 셰이더는 반지름 < 값 × 거리면 뺀다 — 화면 반지름(반지름 × 배율 ÷ 거리) < 문턱과 같다. 0 · 배율 없음은 끔이다.
    SW_EXPECT_EQUAL( 0.005f, FramePassRecorderTestAccess::computeSizeCullFactor( 0.01f, 2.0f ) );
    SW_EXPECT_EQUAL( 0.0f, FramePassRecorderTestAccess::computeSizeCullFactor( 0.0f, 2.0f ) );
    SW_EXPECT_EQUAL( 0.0f, FramePassRecorderTestAccess::computeSizeCullFactor( 0.01f, 0.0f ) );
}

/**
 * @brief [FramePassRecorderGPUCommandsTest] 방향광 그림자 슬롯은 주 시점의 합친 칸과 캐스케이드 구간뿐이다
 * @details 변이: 구간 끝을 포함하면 뒤에 붙는 점광 타일 첫 슬롯이 문턱을 받는다.
 */
SW_TEST_CASE( FramePassRecorderGPUCommandsTest, MainDirectionalShadowSlotRange )
{
    // 합친 칸 1, 캐스케이드 4..6
    SW_EXPECT_TRUE( FramePassRecorderTestAccess::isMainDirectionalShadowSlot( 1, 1, 4, 3 ) );
    SW_EXPECT_TRUE( FramePassRecorderTestAccess::isMainDirectionalShadowSlot( 4, 1, 4, 3 ) );
    SW_EXPECT_TRUE( FramePassRecorderTestAccess::isMainDirectionalShadowSlot( 6, 1, 4, 3 ) );
    SW_EXPECT_FALSE( FramePassRecorderTestAccess::isMainDirectionalShadowSlot( 7, 1, 4, 3 ) );
    SW_EXPECT_FALSE( FramePassRecorderTestAccess::isMainDirectionalShadowSlot( 3, 1, 4, 3 ) );
    SW_EXPECT_FALSE( FramePassRecorderTestAccess::isMainDirectionalShadowSlot( 4, 1, 4, 0 ) );
}

/**
 * @brief [FramePassRecorderGPUCommandsTest] 2 단계 가림은 뒤 단계 패스(`LateOcclusion`)가 있는 파이프라인에서만 쓴다 — 없으면 앞 단계가 빠뜨린 것을 다시 볼 자리가 없다
 * @details 변이: 패스 확인을 빼면 포워드의 기대가 진다(앞 단계만 돌고 뒤 단계를 기록했다고 센다).
 */
SW_TEST_CASE( FramePassRecorderGPUCommandsTest, TwoPhaseOcclusionNeedsLatePass )
{
    RenderPipelineAsset deferred;
    RenderPipelineAsset forward;
    SW_REQUIRE_TRUE( deferred.load( AssetID{ string_view( "engine/pipelines/deferred/deferred_pipeline.xml" ) }, SerializeFormat::XML ) );
    SW_REQUIRE_TRUE( forward.load( AssetID{ string_view( "engine/pipelines/forward/forward_pipeline.xml" ) }, SerializeFormat::XML ) );
    RHICapabilities caps{};
    caps._bMultiDrawIndirect = SW_TRUE;
    OcclusionCullingSettings config{};
    config._bTwoPhase = true;
    SW_EXPECT_TRUE( FramePassRecorderTestAccess::canRunTwoPhaseOcclusion( caps, config, deferred ) );
    SW_EXPECT_FALSE( FramePassRecorderTestAccess::canRunTwoPhaseOcclusion( caps, config, forward ) );

    caps._bTileBasedRenderer = SW_TRUE;
    SW_EXPECT_FALSE( FramePassRecorderTestAccess::canRunTwoPhaseOcclusion( caps, config, deferred ) );
}

SW_TEST_FILE_END()
