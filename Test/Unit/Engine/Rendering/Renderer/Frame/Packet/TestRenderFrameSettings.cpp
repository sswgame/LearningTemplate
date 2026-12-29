#include "pch.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderFramePacket.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderFrameSettings.h"
#include "Engine/Rendering/Renderer/Frame/View/RenderView.h"

#include "Framework/ScopedGlobalVariableValue.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"

SW_TEST_FILE_BEGIN( TestRenderFrameSettings )

// 렌더 설정 사본 — 콘솔(전역 변수 표)이 게임 스레드에서 값을 바꾸면 그 뒤에 지은 패킷부터 새 값이 들고, 이미 지은 패킷(렌더 스레드가 그리는 프레임)은 끝까지 옛 값이다(nogpu).

using namespace sw;

/**
 * @brief [RenderFrameSettingsTest] 콘솔이 값을 바꾼 프레임의 패킷부터 새 값이 들고, 앞 패킷의 사본은 렌더 쪽이 그 프레임 동안 같은 값으로 본다
 * @details 변이: 패킷이 사본 대신 변수를 가리키면(참조 · 렌더 쪽 직접 읽기) 앞 패킷의 값이 콘솔 변경을 따라가 첫 기대가 진다.
 */
SW_TEST_CASE( RenderFrameSettingsTest, ConsoleChangeReachesTheNextPacketOnly )
{
    GlobalVariableManager& variables = engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>();
    GlobalVariableInfo*    pInfo     = variables.findVariable( "gv_motionBlur" );
    SW_REQUIRE_NOT_NULL( pInfo );
    test::ScopedGlobalVariableValue motionBlurValue{ *pInfo, "true" }; // 케이스가 어떻게 끝나도 앞 값으로 되돌린다
    SW_REQUIRE_TRUE( motionBlurValue.isApplied() );

    RenderFramePacket framePacket;
    framePacket._settings = RenderFrameSettings::capture(); // 이 프레임의 패킷(렌더 스레드가 그린다)
    SW_EXPECT_EQUAL( uint8{ SW_TRUE }, framePacket._settings._bMotionBlur );

    // 콘솔이 렌더 스레드가 그리는 도중에 바꾼다 — 그리는 프레임의 사본은 그대로다(패스 · 기록 워커가 모두 같은 값을 본다).
    SW_REQUIRE_TRUE( motionBlurValue.set( "false" ) );
    SW_EXPECT_EQUAL( uint8{ SW_TRUE }, framePacket._settings._bMotionBlur );
    uint8  seenOnRecordWorker = SW_FALSE;
    thread recordWorker( ThreadTestAccess::getKey(), "TestWorker", [&framePacket, &seenOnRecordWorker]()
    {
        seenOnRecordWorker = framePacket._settings._bMotionBlur;
    } );
    recordWorker.join();
    SW_EXPECT_EQUAL( uint8{ SW_TRUE }, seenOnRecordWorker );

    // 다음 프레임의 패킷부터 새 값이다.
    RenderFramePacket nextPacket;
    nextPacket._settings = RenderFrameSettings::capture();
    SW_EXPECT_EQUAL( uint8{ SW_FALSE }, nextPacket._settings._bMotionBlur );
}

/**
 * @brief [RenderFrameSettingsTest] 렌더 쪽이 쓸 수 없는 값(그림자 맵 한 변 0, RCAS 선명도 음수)은 변수 정의가 거절해 사본에 닿지 않는다
 */
SW_TEST_CASE( RenderFrameSettingsTest, OutOfRangeValuesNeverReachTheCopy )
{
    GlobalVariableManager& variables  = engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>();
    GlobalVariableInfo*    pShadowMap = variables.findVariable( "gv_shadowMapResolution" );
    GlobalVariableInfo*    pSharpness = variables.findVariable( "gv_upscalerSharpness" );
    SW_REQUIRE_NOT_NULL( pShadowMap );
    SW_REQUIRE_NOT_NULL( pSharpness );
    const RenderFrameSettings before = RenderFrameSettings::capture();
    const test::ScopedGlobalVariableValue shadowMapValue{ *pShadowMap, "0" };
    const test::ScopedGlobalVariableValue sharpnessValue{ *pSharpness, "-1" };
    SW_EXPECT_FALSE( shadowMapValue.isApplied() );
    SW_EXPECT_FALSE( sharpnessValue.isApplied() );

    const RenderFrameSettings settings = RenderFrameSettings::capture();
    SW_EXPECT_EQUAL( before._shadowMapResolution, settings._shadowMapResolution );
    SW_EXPECT_NEAR( before._upscalerSharpness, settings._upscalerSharpness, 1.0e-6f );
}

/**
 * @brief [RenderFrameSettingsTest] 피사계 심도 · 모션 블러는 설정 층(`RenderSettings::isFeatureScaledOff`)이 끄면 사용자 설정이 켜도 꺼진다 — 씬 쿠킹의 대조와 같은 판정이다
 * @details 변이: 사본이 설정 층을 보지 않으면(전처럼 사용자 설정만) 층이 끈 기능이 켜진 채로 떠 기대가 진다. 바탕 층은 둘을 켜므로 켬이다.
 */
SW_TEST_CASE( RenderFrameSettingsTest, ScaledOffFeaturesStayOffInTheCopy )
{
    GlobalVariableInfo* pInfo = engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>().findVariable( "gv_motionBlur" );
    SW_REQUIRE_NOT_NULL( pInfo );
    const test::ScopedGlobalVariableValue motionBlurValue{ *pInfo, "true" };
    SW_REQUIRE_TRUE( motionBlurValue.isApplied() );

    const RenderSettings&     renderConfig = engine::EngineScopeUtil::getSubsystem<EngineConfig>()._render;
    const RenderFrameSettings settings     = RenderFrameSettings::capture();
    SW_EXPECT_EQUAL( renderConfig.isFeatureScaledOff( RenderPipelineFeature::DepthOfField ) ? uint8{ SW_FALSE } : uint8{ SW_TRUE }, settings._bDepthOfField );
    SW_EXPECT_EQUAL( renderConfig.isFeatureScaledOff( RenderPipelineFeature::MotionBlur ) ? uint8{ SW_FALSE } : uint8{ SW_TRUE }, settings._bMotionBlur );

    RenderSettings offLayer{};
    offLayer._bDepthOfField = false;
    offLayer._bMotionBlur   = true;
    SW_EXPECT_TRUE( offLayer.isFeatureScaledOff( RenderPipelineFeature::DepthOfField ) );
    SW_EXPECT_FALSE( offLayer.isFeatureScaledOff( RenderPipelineFeature::MotionBlur ) );
    SW_EXPECT_FALSE( offLayer.isFeatureScaledOff( RenderPipelineFeature::DBufferDecal ) ); // 끄는 칸이 없는 기능
}

/**
 * @brief [RenderFrameSettingsTest] 안티에일리어싱 요청은 이름(gv_antiAliasing=FXAA)으로 사본에 들고, TAA 요청은 지터 패스가 없는 파이프라인에서만 FXAA 로 그린다
 * @details 변이: 지터 패스가 있어도 FXAA 로 바꾸면(조건 뒤집힘) 첫 TAA 기대가 지고, None · FXAA 를 바꾸면 마지막 두 기대가 진다.
 */
SW_TEST_CASE( RenderFrameSettingsTest, AntiAliasingResolvesTAAWithoutTemporalPassToFXAA )
{
    GlobalVariableInfo* pInfo = engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>().findVariable( "gv_antiAliasing" );
    SW_REQUIRE_NOT_NULL( pInfo );
    test::ScopedGlobalVariableValue antiAliasingValue{ *pInfo, "TAA" };
    SW_REQUIRE_TRUE( antiAliasingValue.isApplied() );
    const RenderFrameSettings taa = RenderFrameSettings::capture();
    SW_EXPECT_TRUE( taa.resolveAntiAliasing( true ) == AntiAliasingMethod::TAA );
    SW_EXPECT_TRUE( taa.resolveAntiAliasing( false ) == AntiAliasingMethod::FXAA );

    SW_REQUIRE_TRUE( antiAliasingValue.set( "FXAA" ) );
    SW_EXPECT_TRUE( RenderFrameSettings::capture().resolveAntiAliasing( true ) == AntiAliasingMethod::FXAA );
    SW_REQUIRE_TRUE( antiAliasingValue.set( "None" ) );
    SW_EXPECT_TRUE( RenderFrameSettings::capture().resolveAntiAliasing( false ) == AntiAliasingMethod::None );
}

/**
 * @brief [RenderFrameSettingsTest] 컬링 고정은 절두체만 붙잡고 행렬은 따라간다. 뽑은 적이 없는 절두체는 붙잡지 않는다
 * @details 변이: 뽑은 적을 보지 않으면 첫 기대가 지고, 행렬까지 붙잡으면 `_viewProj` 기대가 진다.
 */
SW_TEST_CASE( RenderFrameSettingsTest, FrozenCullingHoldsOnlyTheFrustum )
{
    float4x4 moved{}; // 항등에서 x 이동 — 왼쪽 평면의 w 가 달라진다
    moved._41 = 5.0f;

    RenderView view{};
    view.setViewProjection( float4x4{}, true );
    SW_EXPECT_EQUAL( uint8{ SW_TRUE }, view._bHasFrustum );
    const float32 heldDistance = view._frustum._arrPlane[0]._w;

    view.setViewProjection( moved, true );
    SW_EXPECT_NEAR( 5.0f, view._viewProj._41, 1.0e-6f );
    SW_EXPECT_NEAR( heldDistance, view._frustum._arrPlane[0]._w, 1.0e-6f );

    view.setViewProjection( moved, false );
    SW_EXPECT_TRUE( MathUtil::abs( view._frustum._arrPlane[0]._w - heldDistance ) > 1.0e-3f );
}

SW_TEST_FILE_END()
