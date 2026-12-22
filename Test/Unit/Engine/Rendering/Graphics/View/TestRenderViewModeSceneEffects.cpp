// RenderViewModeSceneEffectsTest: 장면 효과(하늘 · 안개 · 외곽선 · 강조 · 렌즈 플레어)를 그리는지는 보기 모드 표의 판정 하나(`usesSceneEffects`)가 정한다(nogpu).
#include "pch.h"

#include "Engine/Rendering/Graphics/View/RenderViewMode.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestRenderViewModeSceneEffects )

using namespace sw;

/**
 * @brief [RenderViewModeSceneEffectsTest] Lit · 겹침(ShadedWireframe)은 그리고, 선만 보이는 와이어프레임과 표면 값 보기는 뺀다
 * @details 변이: 판정이 겹침 모드를 보지 않으면(옛 렌즈 플레어 식 `showsBuffer == false && wireframe == false`) ShadedWireframe 줄이 진다.
 */
SW_TEST_CASE( RenderViewModeSceneEffectsTest, OverlayKeepsEffectsWireframeAndBufferViewsDropThem )
{
    SW_EXPECT_TRUE( RenderViewModeInfo::find( RenderViewMode::Lit ).usesSceneEffects() );
    SW_EXPECT_TRUE( RenderViewModeInfo::find( RenderViewMode::ShadedWireframe ).usesSceneEffects() );
    SW_EXPECT_TRUE( RenderViewModeInfo::find( RenderViewMode::AmbientOcclusion ).usesSceneEffects() );
    SW_EXPECT_FALSE( RenderViewModeInfo::find( RenderViewMode::Wireframe ).usesSceneEffects() );
    SW_EXPECT_FALSE( RenderViewModeInfo::find( RenderViewMode::Normals ).usesSceneEffects() );
    SW_EXPECT_FALSE( RenderViewModeInfo::find( RenderViewMode::Overdraw ).usesSceneEffects() );
}

SW_TEST_FILE_END()
