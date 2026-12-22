/**
 * @file ModulesPanel.h
 * @brief 모듈 창(언리얼 Plugins 창 · 유니티 Package Manager) — 모듈을 종류별로 보이고(검색 · 종류 · 켜짐 필터), 고른 모듈의 상세(의존 · 역의존 · 덮어쓰기)를 보이며,
 *        켜고 끄거나 기본값으로 되돌리면 함께 바뀌는 모듈을 미리 보인 뒤 프로젝트 매니페스트를 고쳐 씁니다. 설치 · 제거(파일 복사 · 삭제)는 하지 않습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/String/fixed_string.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanel.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Panels/Modules/Model/ModulesViewModel.h"

namespace sw::editor
{
    /**
     * @class ModulesPanel
     * @brief `Bin/Modules` 의 매니페스트(빌드가 복사한 카탈로그)을 읽어 종류별 테이블을 그립니다. 체크를 바꾸면 미리보기를 묻고, 확인하면
     *        `Source/Game/Samples/<활성 게임>/SWGame.module.json` 의 `_listModuleOverride` 를 고칩니다. 적용은 Build(매니페스트가 구성 의존이라 ninja 가 다시 구성한다) 뒤 다시 시작입니다.
     *        상태와 명령은 `ModulesViewModel`(Model/, ImGui 없음)이 들고, 이 패널은 그리기와 검색 글 · 팝업 열기만 든다.
     */
    class ModulesPanel final : public EditorPanel
    {
    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회(`EditorPanelRegistrySubsystem::findPanel<…>` · `setPanelOpen<…>`)가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "modules";

        ModulesPanel();

        const utf8* getPanelTitle() const override { return "Modules"; }

        /** @brief 지금 묻고 있는 미리보기에서 새로 꺼지는 모듈 수입니다(감시 값 `Editor.ModulePreviewNewlyInactive`). 묻지 않으면 0 입니다. */
        static uint32 getPreviewNewlyInactiveCount();

    protected:
        void drawContent() override;
        void onPanelOpened() override;

    private:
        void drawFilters();
        void drawDetail();
        void drawPreview();
        /** @brief 의존 · 역의존 링크 목록 하나를 그립니다. 누른 모듈 이름은 @p outJumpTo 에 씁니다. */
        void drawModuleLinks( const utf8* pTitle, const utf8* pTreeID, const vector<string>& listName, string& outJumpTo );
        void requestToggle( const string& moduleName, bool bEnabled );

    private:
        ModulesViewModel                       _model;
        EditorDeferredPopup                    _openPreview; ///< 이번 프레임에 확인 창을 연다(테이블 밖 ID 로 열려고 미룬다)
        fixed_string<constant::buffer::kMax64> _filter;      ///< 이름 · 설명 검색
        vector<const ModuleRow*>               _listShown;   ///< 이번 프레임 종류 하나의 거른 줄(프레임마다 할당하지 않게 저장 공간을 다시 쓴다)
    };
} // namespace sw::editor
