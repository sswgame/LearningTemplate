/**
 * @file UserSettingsPanel.h
 * @brief 플레이어 옵션(사용자 설정)을 메뉴 UI 없이 바꿔 보는 개발용 창입니다. 값과 명령은 `UserSettingsViewModel` 이 게임 메뉴가 쓰는 바인딩 API 로 읽고 씁니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Editor/Base/Workspace/Selection/ListSelection.h"
#include "Editor/Panels/Config/UserSettings/Model/UserSettingsViewModel.h"
#include "Editor/Shell/GUI/Panel/EditorPanel.h"

namespace sw::editor
{
    /**
     * @brief 카테고리 탭 · 설정 줄(종류별 위젯) · 적용 / 되돌리기 / 기본값 · 확인 카운트다운을 그립니다.
     * @details 게임 메뉴 UI 가 할 일의 견본이기도 합니다. 값은 보류 우선, 바꾸기는 보류 명령, 회색은 의존 조건(`UserSettingsRow::_bEnabled`)입니다.
     */
    class UserSettingsPanel : public EditorPanel
    {
    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회(`EditorPanelCollectionSubsystem::findPanel<…>` · `setPanelOpen<…>`)가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "user_settings";

        UserSettingsPanel();
        ~UserSettingsPanel() override = default;

        const utf8* getPanelTitle() const override { return "User Settings"; }

    protected:
        void drawContent() override;

    private:
        void drawToolbar();
        void drawUserSettingsRow( const UserSettingsRow& row );

    private:
        UserSettingsViewModel         _viewModel;
        UserSettingsViewState         _viewState;        ///< 프레임마다 `gather` 가 채운다
        vector<UserSettingsRow>       _listRow;          ///< 열린 탭의 설정 줄 — 그 탭을 그릴 때 채운다
        vector<UserSettingsChoiceRow> _listChoice;       ///< 열거형 콤보의 선택지 — 콤보가 열리는 프레임에만 채운다
        ListSelection                 _selectedCategory; ///< 열린 탭(범주 순번). "기본값" 단추가 이 범주를 되돌린다
    };
} // namespace sw::editor
