#include "pch.h"

#include "Editor/Panels/Config/Preferences/ShortcutsPanel.h"

#include "Editor/Shell/Backend/ImGuiKeyForward.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/Model/EditorShortcutMap.h"
#include "Editor/Shell/Widget/EditorVirtualList.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Platform/Input/RawInputEvent.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        constexpr float32 kShortcutColumnWeight = 1.5f;
    } // namespace

    ShortcutsPanel::ShortcutsPanel()
        : EditorPanel( EditorPanelOpenState::Closed )
        , _filter{}
        , _capture{}
        , _viewModel{}
    {
    }

    void ShortcutsPanel::drawContent()
    {
        const EditorShortcutMap& shortcuts = ShortcutsViewModel::getShortcuts();
        IShortcutBindings&       bindings  = _viewModel;

        pollShortcutCapture( bindings );

        // 단추를 먼저 둔다 — 검색 칸이 남은 폭을 다 쓰므로 뒤에 두면 창 밖으로 밀린다.
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "ResetAll" ) } ) )
            _capture.resetAllShortcuts( bindings );
        EditorAutomationTags::record( "shortcuts.resetAll" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSettings", "ResetAllShortcuts" ) );
        ImGui::SameLine();
        EditorWidgets::drawSearchField( "##ShortcutFilter", _filter, SW_LOCKEY( "EditorSettings", "SearchShortcutsHint" ), EditorWidth::fill(), false, "shortcuts.filter" );

        drawConflictPrompt( shortcuts, bindings );
        drawShortcutTable( shortcuts, bindings );
    }

    void ShortcutsPanel::pollShortcutCapture( IShortcutBindings& bindings )
    {
        // 수정 키만 누른 동안은 조합이 아니다 — 기다린다.
        if ( _capture.isWaitingForChord() == false )
            return;
        Key         pressedKey      = Key::Unknown;
        ModifierKey pressedModifier = ModifierKey::None;
        if ( ImGuiKeyForward::tryGetPressedChord( pressedKey, pressedModifier ) )
            _capture.submitChord( bindings, pressedKey, pressedModifier );
    }

    void ShortcutsPanel::drawConflictPrompt( const EditorShortcutMap& shortcuts, IShortcutBindings& bindings )
    {
        if ( _capture.hasConflict() == false )
            return;
        EditorThemeUtil::textError( SW_LOCKEY( "EditorSettings", "ShortcutInUse" ) );
        EditorWidgets::ButtonDesc replace = EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdText", "Replace" ), SW_LOCKEY( "EditorSettings", "ReplaceShortcut" ) );
        if ( shortcuts.hasShortcut( _capture.getCaptureAction() ) == false )
            replace._pDisabledReason = SW_LOCKEY( "EditorSettings", "ReplaceNeedsShortcut" ); // 바꾸기는 두 조합을 맞바꾼다 — 줄 조합이 없으면 상대가 키를 잃는다
        if ( EditorWidgets::drawButton( replace ) )
            _capture.confirmReplace( bindings );
        EditorAutomationTags::record( "shortcuts.replace" );
        if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdVerb", "Cancel" ) } ) )
            _capture.cancel( bindings );
        EditorAutomationTags::record( "shortcuts.cancel" );
    }

    void ShortcutsPanel::drawShortcutTable( const EditorShortcutMap& shortcuts, IShortcutBindings& bindings )
    {
        // 단추 칸은 Set + Reset 두 단추 폭만 잡는다 — 고정 160px 이 이름 칸을 눌러 "Compile Game (SWGa" 처럼 잘렸다(ui_audit).
        const float32           actionsWidth = EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "Set" ) ) + ImGui::GetStyle().ItemSpacing.x +
                                               EditorChrome::measureSmallButton( SW_LOCKEY( "EdVerb", "Reset" ) );
        const ScopedEditorTable table        = EditorWidgets::beginHeaderTable( "##Shortcuts",
                                                                                { EditorWidgets::TableColumn::stretch( "Command", 2.0f ),
                                                                                  EditorWidgets::TableColumn::stretch( "Category", 1.0f ),
                                                                                  EditorWidgets::TableColumn::stretch( "Shortcut", kShortcutColumnWeight ),
                                                                                  EditorWidgets::TableColumn::fixed( "##Actions", EditorWidth::measured( actionsWidth ) ) },
                                                                                ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollY );
        if ( table.isOpen() == false )
            return;
        // 명령은 수백 개다 — 걸러 낸 줄 가운데 보이는 것만 그리고 조합 글도 그 줄만 만든다.
        string                            label;
        const vector<ShortcutVisibleRow>& listRow = _viewModel.gatherVisibleRows( _filter.c_str() );
        EditorVirtualList                 virtualList( static_cast<int32>( listRow.size() ) );
        while ( virtualList.step() )
        {
            for ( int32 rowIndex = virtualList.getBegin(); rowIndex < virtualList.getEnd(); ++rowIndex )
            {
                const ShortcutVisibleRow& visibleRow = listRow[static_cast<size_t>( rowIndex )];
                if ( visibleRow._pRow == nullptr )
                {
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex( 0 );
                    EditorThemeUtil::textAccent( ShortcutsViewModel::makeScopeLabel( visibleRow._pGroup->_scope ).c_str() );
                    continue;
                }
                shortcuts.formatShortcutLabel( visibleRow._pRow->_action, label );
                drawShortcutRow( shortcuts, bindings, *visibleRow._pRow, label );
            }
        }
    }

    void ShortcutsPanel::drawShortcutRow( const EditorShortcutMap& shortcuts, IShortcutBindings& bindings, const ShortcutRow& row, const string& shortcutLabel )
    {
        const ScopedEditorID idScope( row._action.c_str() );
        ImGui::TableNextRow();
        if ( _capture.isConflictRow( row._action ) )
        {
            constexpr float32 kConflictRowAlpha = 0.35f;
            ImGui::TableSetBgColor( ImGuiTableBgTarget_RowBg0, ImGui::GetColorU32( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ).withAlpha( kConflictRowAlpha ) ) ) );
        }
        ImGui::TableSetColumnIndex( 0 );
        EditorWidgets::drawClampedLabel( row._label, EditorWidth::fill(), 1 ); // 좁으면 말줄임이고 창을 넓히면 다 보인다
        EditorWidgets::drawTooltip( row._tooltip.c_str() );
        ImGui::TableSetColumnIndex( 1 );
        ImGui::TextDisabled( "%s", row._pCategory );
        ImGui::TableSetColumnIndex( 2 );
        if ( _capture.isCapturing( row._action ) )
            EditorThemeUtil::textAccent( SW_LOCKEY( "EditorSettings", "PressKeyCombo" ) );
        else
            EditorWidgets::drawClampedLabel( shortcutLabel, EditorWidth::fill(), 1 );
        ImGui::TableSetColumnIndex( 3 );
        if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdText", "Set" ) } ) )
            _capture.beginCapture( bindings, row._action );
        EditorAutomationTags::recordFormat( "shortcuts.set.%#", row._action );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSettings", "SetShortcut" ) );
        if ( shortcuts.isShortcutModified( row._action ) )
        {
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::SmallText, SW_LOCKEY( "EdVerb", "Reset" ), SW_LOCKEY( "EditorSettings", "ResetShortcut" ) ) ) )
                _capture.resetShortcut( bindings, row._action );
        }
    }

    void ShortcutsPanel::shutdown()
    {
        _capture.cancel( _viewModel );
    }

    void ShortcutsPanel::onPanelCollapsed()
    {
        _capture.cancel( _viewModel );
    }

    void ShortcutsPanel::onPanelClosed()
    {
        _capture.cancel( _viewModel );
    }

    // F1 은 게임(공용 입력 맵의 현황 창)이 쓰고 에디터 전역 키는 게임 창이 포커스여도 돌아 겹친다. Ctrl+/ 는 웹 편집기들이 단축키 도움말에 쓰는 키다.
    SW_EDITOR_PANEL( ShortcutsPanel, "Keyboard Shortcuts", "Lists every shortcut by the window it works in, and lets you change it", EditorPanelCategory::Config, 420,
                     EditorCommandInfo( "Panel", SW_EDITOR_ICON_NAME( "Keyboard" ) ).inMenu( EditorMenuType::Help, 9100 ).withKey( Key::Slash, ModifierKey::Ctrl ) );
} // namespace sw::editor
