#include "pch.h"

#include "Engine/Rendering/Graphics/View/PostProcessSettings.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassKindInfo.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestScreenSpaceReflection )

// 화면 공간 반사 — 패스 종류 줄(전용 실행 · 블렌드 · 입력 계약)과 기본값(꺼짐).

using namespace sw;

/**
 * @brief [ScreenSpaceReflectionTest] 표 줄 — 장면 색 사본 · 깊이 · G버퍼 노멀을 읽고 장면 색 위에 프리멀티플라이로 블렌드하는 전용 실행이며, 파이프라인 XML 에 쓸 수 있다.
 *        원본을 가리키는 끄기(kBypassesToSource)는 쓰지 않는다 — 출력이 반투명도 그리는 장면 색이다
 */
SW_TEST_CASE( ScreenSpaceReflectionTest, PassTypeRowDeclaresBlendedDrawOverSceneColor )
{
    const RenderPassKindInfo& info = RenderPassKindInfo::find( RenderPassKind::ScreenSpaceReflection );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( RenderPassKind::ScreenSpaceReflection ).isPipelinePass() );
    SW_EXPECT_TRUE( info.getBlend() == RenderPassBlend::Premultiplied );
    SW_EXPECT_FALSE( info.isGenericFullscreen() );
    SW_EXPECT_FALSE( info.shouldBypassToSource() );
    SW_EXPECT_TRUE( info.getInputContract().hasRole( EngineTextureRole::SceneColorCopy ) );
    SW_EXPECT_TRUE( info.getInputContract().hasRole( EngineTextureRole::SceneDepth ) );
    SW_EXPECT_TRUE( info.getInputContract().hasRole( EngineTextureRole::GBufferNormal ) );
    SW_EXPECT_TRUE( info.getInputContract().hasRole( EngineTextureRole::GBufferAlbedo ) ); // 그려짐 판정(알베도 알파의 셰이딩 모델) — 걸지 않으면 무효 인덱스라 판정이 늘 같다
    SW_EXPECT_TRUE( info.getInputContract().hasRole( EngineTextureRole::GBufferMaterial ) );
    SW_EXPECT_FALSE( info.getInputContract().hasRole( EngineTextureRole::SourceColor ) ); // 쓰는 장면 색을 읽지 않는다 — 사본을 읽는다
}

/** @brief [ScreenSpaceReflectionTest] 기본 후처리 값은 반사를 끈다(세기 0) — 패스가 그리지 않아 지금 그림이 그대로다 */
SW_TEST_CASE( ScreenSpaceReflectionTest, DefaultValuesTurnReflectionsOff )
{
    const PostProcessSettings values;
    SW_EXPECT_NEAR( 0.0f, values._screenSpaceReflectionIntensity, 0.0f );
    SW_EXPECT_TRUE( values._screenSpaceReflectionMaxRoughness > 0.0f );
}

SW_TEST_FILE_END()
