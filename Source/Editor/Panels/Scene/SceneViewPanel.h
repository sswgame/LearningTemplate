/**
 * @file SceneViewPanel.h
 * @brief 에디터 카메라로 씬을 보는 Scene 창입니다 — 카메라 비행 · 궤도, 격자, 기즈모, 피킹, 눈금자, 시각화 · 디버그 선, 보기 모드, 통계, 방향 큐브.
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Editor/Common/EditorExports.h"
#include "Editor/Common/GUI/Panel/EditorPanel.h"
#include "Editor/Common/Workspace/Layout/EditorPanelID.h"
#include "Editor/Panels/Scene/Model/SceneViewModel.h"
#include "Editor/Viewport/EditorViewportClient.h"

namespace sw::editor
{
    /**
     * @class SceneViewPanel
     * @brief 씬 뷰 RT(`EditorViewKind::Scene`)를 그리고 그 위에 편집 보조선 · 기즈모를 얹습니다(유니티 Scene 뷰 · 언리얼 레벨 뷰포트).
     * @details Play 중에도 에디터 카메라로 그립니다 — 게임 카메라 출력은 `GameViewPanel` 이 그립니다. 패널이 보이지 않으면 씬 뷰를 그리지 않습니다.
     */
    class SceneViewPanel : public EditorPanel
    {
    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회(`EditorPanelRegistrySubsystem::findPanel<…>` · `setPanelOpen<…>`)가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = editorpanel::kSceneView.c_str();
        /** @brief 창 제목입니다(ImGui 창 이름 — 자체 테스트가 창을 찾을 때 이 상수를 쓴다). */
        static constexpr const utf8* kPanelTitle = "Scene";

        /** @brief Scene 창을 만듭니다. */
        SceneViewPanel();

        // ------------------------------------------------------------------------------
        // 1) EditorPanel — 제목/그리기
        // ------------------------------------------------------------------------------
        /** @brief 창 제목을 반환합니다. */
        const utf8*    getPanelTitle() const override { return kPanelTitle; }
        EditorDockSlot getDefaultDockSlot() const override { return EditorDockSlot::CenterFront; }
        /** @brief 뷰포트 툴바 · 씬 뷰 캔버스 · 기즈모를 그립니다. */
        void drawContent() override;

        /** @brief 뷰포트 클라이언트입니다(에디터 자체 테스트가 기즈모 · 카메라 상태를 읽습니다). */
        const EditorViewportClient& getViewportClient() const { return _viewportClient; }
        /** @brief 뷰포트 클라이언트입니다(카메라를 옮기는 쪽 — `focusOn`). */
        EditorViewportClient& getViewportClient() { return _viewportClient; }

        /**
         * @brief 에디터 카메라가 @p target 을 반지름 @p radius 의 물체처럼 담게 옮깁니다. 씬 뷰 패널이 없으면 false 입니다.
         * @details 패널 클래스의 안쪽을 모르는 쪽(확장 모듈의 패널 · 커맨드, 다른 패널의 ViewModel)이 씬 뷰 카메라를 움직이는 진입점이다.
         */
        SW_EDITOR_API static bool focusOn( const float3& target, float32 radius );

    private:
        /** @brief 디버그 드로우 카테고리를 켜고 끄는 팝업을 그립니다. */
        void drawDebugCategoryPopup();
        /** @brief 개발 명령이 쌓은 요청(`SceneViewModel::takeRequest`)을 뷰포트 클라이언트에 적용합니다. */
        void applyRequests();

    private:
        EditorViewportClient              _viewportClient;
        vector<SceneViewDebugCategoryRow> _listDebugCategory; ///< 카테고리 팝업 재사용 버퍼
    };
} // namespace sw::editor
