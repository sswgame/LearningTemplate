/**
 * @file ShortcutsViewModel.h
 * @brief 단축키 창의 ViewModel — 명령 등록부와 코드 액션(`EditorInputAction`)을 키 범위별 줄로 모으고, 조합 받기가 부르는 바꾸기를 입력 맵(`EditorShortcutMap`)으로 잇습니다. ImGui 를 모릅니다.
 * @details 패널(`ShortcutsPanel`)은 작업 공간 헤더(`EditorSubsystems.h` · `EditorService`)를 보지 않는다(`docs/agents/EditorUI.md` MVVM 계약). 조합 받기 상태는 `ShortcutCaptureViewModel` 이고,
 *          이 ViewModel 이 그 `IShortcutBindings` 다 — 단축키는 사용자 설정이라 되돌리기에 남지 않는다(언리얼 Keyboard Shortcuts 도 트랜잭션 밖이다).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Editor/Base/Commands/EditorKeyBinding.h"
#include "Editor/Panels/Config/Preferences/Model/ShortcutCaptureViewModel.h"

namespace sw::editor
{
    class EditorCommandSubsystem;
    class EditorShortcutMap;

    /** @brief 단축키 표의 한 줄 — 키를 지정할 수 있는 명령이나 코드 액션 하나입니다. */
    struct ShortcutRow
    {
        string      _action;          ///< 입력 맵의 액션 이름(명령이면 명령 id)
        string      _label;           ///< 이름(지금 언어)
        string      _tooltip;         ///< 무엇을 하는지(지금 언어)
        const utf8* _pCategory{ "" }; ///< 명령의 분류. 코드 액션은 빈 글이다
    };

    /** @brief 키 범위 하나와 그 범위의 줄입니다. */
    struct ShortcutScopeGroup
    {
        EditorKeyScope      _scope{};
        vector<ShortcutRow> _listRow{};
    };

    /** @brief 거르기를 지난 표의 한 줄입니다. `_pRow` 가 nullptr 이면 범위의 머리줄이다. 다음 `gatherVisibleRows` 까지 유효하다. */
    struct ShortcutVisibleRow
    {
        const ShortcutScopeGroup* _pGroup;
        const ShortcutRow*        _pRow;
    };

    /** @brief 단축키 창의 ViewModel 입니다. 파일 머리말 참고. 패널이 값으로 든다. */
    class ShortcutsViewModel final : public IShortcutBindings
    {
    public:
        ShortcutsViewModel();

        /** @brief 지금 에디터 범위의 단축키 Model 입니다. 에디터가 서 있을 때(그리기)만 부른다 — 없으면 멈춘다. */
        static EditorShortcutMap& getShortcuts();
        /** @brief 기본과 다른 단축키를 가진 명령 수입니다(감시 값 `Editor.ShortcutOverrideCount`). */
        static uint32 countModifiedShortcuts();

        /**
         * @brief @p filter(비면 모두)를 지난 줄을 범위별로 묶어 돌려줍니다. 줄이 하나도 남지 않은 범위는 머리줄도 없습니다.
         * @details 방금 쓰던 창의 범위가 맨 위(씬 뷰면 그 위에 활성 모드), 다음이 전역, 나머지는 등록 차례다.이름 · 설명 · 액션 이름 · 분류 · 지금 키를 견준다.
         */
        const vector<ShortcutVisibleRow>& gatherVisibleRows( string_view filter );
        /** @brief 범위의 보이는 이름입니다. 패널 범위면 그 창의 이름(탭과 같은 글), 모드 범위면 그 모드의 이름이다. */
        [[nodiscard]] static string makeScopeLabel( const EditorKeyScope& scope );

        // IShortcutBindings
        [[nodiscard]] bool rebindShortcut( string_view action, Key key, ModifierKey modifierMask, hashed_string& outConflictAction ) override;
        [[nodiscard]] bool swapShortcut( string_view action, string_view otherAction, Key key, ModifierKey modifierMask ) override;
        void               resetShortcut( string_view action ) override;
        void               resetAllShortcuts() override;
        /** @brief 에디터가 내려가는 중(패널 종료)이면 입력 서브시스템이 이미 없을 수 있어 아무 일도 하지 않는다. */
        void setCommandsSuspended( bool bSuspended ) override;

    private:
        /** @brief 명령 @p registry 와 코드 액션에서 `_listGroup` 을 다시 짓습니다. */
        void rebuildGroups( const EditorCommandSubsystem& registry );
        /** @brief 범위 @p scope 의 묶음에 줄을 더합니다. 묶음이 없으면 만듭니다. */
        void addRow( const EditorKeyScope& scope, ShortcutRow row );
        /** @brief 레이어 이름이 @p layerName 인 묶음입니다. 없으면(그 범위에 키를 지정할 명령이 없다) nullptr 입니다. */
        const ShortcutScopeGroup* findGroup( string_view layerName ) const;
        /** @brief 묶음 @p group 의 줄 가운데 거르기를 지난 것을 머리줄과 함께 `_listVisibleRow` 에 더합니다. */
        void appendVisibleRows( const ShortcutScopeGroup& group, string_view filter );

    private:
        vector<ShortcutScopeGroup> _listGroup;       ///< 전역이 맨 앞이다
        vector<ShortcutVisibleRow> _listVisibleRow;  ///< `gatherVisibleRows` 의 결과(저장 공간을 다시 쓴다)
        uint32                     _commandRevision; ///< `_listGroup` 을 지은 때의 명령 목록 판(언어를 바꿔도 오른다)
    };
} // namespace sw::editor
