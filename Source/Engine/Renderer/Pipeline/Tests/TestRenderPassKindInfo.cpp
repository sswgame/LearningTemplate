// RenderPassKindInfo — 패스 표의 PSO 기본 블렌드(끔 · 곧은 알파 · 미리 곱한 알파)가 그 패스가 그리는 방식과 맞는다(nogpu).
#include "pch.h"

#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Renderer/Pipeline/RenderPassKindInfo.h"

using namespace sw;

/**
 * @brief [RenderPassKindInfoTest] 위에 섞는 패스는 블렌드가 켜져 있고(UI · 안개 · 반사 · HDR UI 합성은 미리 곱한 알파), 덮어쓰는 출력 패스는 블렌드가 없다.
 *        결함이면 HDR UI 합성이 장면 출력 RT 를 덮어써 HDR 모니터에 장면이 검고 UI 만 남는다(블렌드 깃발 없이 프리멀티플라이 깃발만 적었던 결함)
 */
SW_TEST_CASE( RenderPassKindInfoTest, BlendMatchesHowThePassDraws )
{
    SW_EXPECT_TRUE( RenderPassKindInfo::find( RenderPassKind::DisplayCompositeUI ).getBlend() == RenderPassBlend::Premultiplied );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( RenderPassKind::Canvas ).getBlend() == RenderPassBlend::Premultiplied );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( RenderPassKind::Fog ).getBlend() == RenderPassBlend::Premultiplied );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( RenderPassKind::ScreenSpaceReflection ).getBlend() == RenderPassBlend::Premultiplied );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( RenderPassKind::Transparent ).getBlend() == RenderPassBlend::Straight );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( RenderPassKind::Decal ).getBlend() == RenderPassBlend::Straight );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( RenderPassKind::DisplayEncodeHDR10 ).getBlend() == RenderPassBlend::None );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( RenderPassKind::DisplayEncodeScRGB ).getBlend() == RenderPassBlend::None );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( RenderPassKind::Present ).getBlend() == RenderPassBlend::None );
}

/**
 * @brief [RenderPassKindInfoTest] 패스 셰이더가 읽어도 되는 역할은 입력 계약(필수 · 선택)과 기록 칸이다 — 쿠커 · 런타임 PSO 검사가 이 값과 `g_<Role>Index` 해석 하나를 본다
 * @details 변이: 표의 기본 기록 칸(`_defaultHistoryRole`, TAA 의 GBufferAlbedo)을 빼면 TAA 셰이더가 계약 밖을 읽는다고 쿠킹이 멈춰 둘째 단언이 진다. 이름 해석이 앞뒤 꼴을 보지 않으면 마지막 두 단언이 진다.
 */
SW_TEST_CASE( RenderPassKindInfoTest, ReadableRolesComeFromTheContract )
{
    const auto hasRole = []( uint64 mask, EngineTextureRole role )
    { return ( ( mask >> static_cast<uint32>( role ) ) & 1u ) != 0; };
    const uint64 taa = RenderPassKindInfo::find( RenderPassKind::TAA ).getReadableRoleMask();
    SW_EXPECT_TRUE( hasRole( taa, EngineTextureRole::SourceColor ) );
    SW_EXPECT_TRUE( hasRole( taa, EngineTextureRole::GBufferAlbedo ) );
    SW_EXPECT_FALSE( hasRole( taa, EngineTextureRole::Distortion ) );
    SW_EXPECT_EQUAL( RenderPassKindInfo::kAnyRoleMask, RenderPassKindInfo::find( RenderPassKind::Shadow ).getReadableRoleMask() ); // 계약 없는 메시 패스는 보지 않는다

    EngineTextureRole role = EngineTextureRole::Invalid;
    SW_EXPECT_TRUE( tryParseRoleIndexVariable( "g_SceneDepthIndex", role ) );
    SW_EXPECT_TRUE( role == EngineTextureRole::SceneDepth );
    SW_EXPECT_FALSE( tryParseRoleIndexVariable( "g_PlasmaIndex", role ) );
    SW_EXPECT_FALSE( tryParseRoleIndexVariable( "SceneDepthIndex", role ) );
    // 프레임이 스스로 거는 칸(노출 · 그레이딩 LUT)은 첨부 역할이 아니다. 받으면 톤맵 셰이더의 g_AutoExposureIndex 가 계약 밖 읽기로 쿠킹 오류가 된다.
    SW_EXPECT_FALSE( tryParseRoleIndexVariable( "g_AutoExposureIndex", role ) );
    SW_EXPECT_FALSE( tryParseAttachmentRole( "ColorGradingLUT", role ) );
    SW_EXPECT_FALSE( tryParseAttachmentRole( "Invalid", role ) );
    SW_EXPECT_TRUE( string_view{ getEngineTextureRoleName( EngineTextureRole::Invalid ) } == "Invalid" );
}

/**
 * @brief [RenderPassKindInfoTest] 깊이 프리패스는 모양을 바꾸는 머티리얼(정점 변형 · 컷오프 · 변위)을 머티리얼 셰이더로 그리고, 그림자를 끈 머티리얼도 빼지 않는다
 * @details 프리패스가 돈 프레임의 불투명 패스는 깊이를 쓰지 않아 프리패스에서 빠진 배치는 장면 깊이에 없다 — 정점 변형(지형)을 빼자 그 아래 물이 지형을 덮었다.
 *          변이: 정점 변형을 그림자 패스만으로 되돌리면 첫 단언이, 등장 디더의 픽셀 스테이지를 빼면 마지막 단언이 진다.
 */
SW_TEST_CASE( RenderPassKindInfoTest, DepthPrepassDrawsShapeChangingMaterialsWithTheirShader )
{
    const RenderPassKindInfo& prepass = RenderPassKindInfo::find( RenderPassKind::DepthPrepass );
    const RenderPassKindInfo& shadow  = RenderPassKindInfo::find( RenderPassKind::Shadow );
    const vector<string>      deform{ string( kMaterialVertexDeformDefine ) };
    const vector<string>      deformNoShadow{ string( kMaterialVertexDeformDefine ), string( kMaterialShadowCastOffDefine ) };
    const vector<string>      deformDither{ string( kMaterialVertexDeformDefine ), string( kAppearanceDitherDefine ) };
    const vector<string>      plain{};
    SW_EXPECT_TRUE( prepass.usesMaterialShaderForDepth( &deform ) );
    SW_EXPECT_TRUE( shadow.usesMaterialShaderForDepth( &deform ) );
    SW_EXPECT_TRUE( prepass.usesMaterialShaderForDepth( &deformNoShadow ) );
    SW_EXPECT_FALSE( shadow.usesMaterialShaderForDepth( &deformNoShadow ) );
    SW_EXPECT_FALSE( prepass.usesMaterialShaderForDepth( &plain ) );
    SW_EXPECT_FALSE( prepass.hasMaterialDepthPixelStage( &deform ) );
    SW_EXPECT_TRUE( prepass.hasMaterialDepthPixelStage( &deformDither ) );
}
