/**
 * @file EditorMainFrameSubsystem.h
 * @brief 메인 창 틀(메뉴 막대 · 상단 툴바 · 상태줄)이 프레임 사이에 기억하는 값의 주인입니다. ImGui 를 모릅니다(언리얼 MainFrame 모듈 자리).
 * @details 틀은 패널처럼 인스턴스가 없는 그리기 함수라 셸(`ImGuiEditor::openFrame`)이 이 값을 참조로 넘긴다. 명령(`editor.themeSettings`)과 상태 항목은 서명에 인자가 없어 에디터 범위에서 찾는다.
 */
#pragma once
#include "Editor/Common/EditorSubsystem.h"
#include "Editor/Common/GUI/Model/EditorMenuBarViewModel.h"
#include "Editor/Common/GUI/Model/EditorPlayToolbarViewModel.h"
#include "Editor/Common/GUI/Status/Model/EditorStatusViewModel.h"

namespace sw::editor
{
    /** @class EditorMainFrameSubsystem @brief 에디터 범위 서브시스템입니다. UI 스레드에서만 쓴다. */
    class EditorMainFrameSubsystem final : public EditorSubsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "EditorMainFrameSubsystem", MemoryTag::Editor );
        void resetToFreshEditor() override;

        EditorMenuBarUIState&       getMenuBarState() { return _menuBarState; }
        EditorPlayToolbarViewModel& getPlayToolbar() { return _playToolbar; }
        EditorStatusCache&          getStatusCache() { return _statusCache; }

    private:
        EditorMenuBarUIState       _menuBarState{};
        EditorPlayToolbarViewModel _playToolbar{};
        EditorStatusCache          _statusCache{};
    };
} // namespace sw::editor
