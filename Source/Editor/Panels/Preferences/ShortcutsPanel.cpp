#include "pch.h"

#include "Editor/Panels/Preferences/ShortcutsPanel.h"

#include "Editor/Common/Backend/ImGuiKeyForward.h"
#include "Editor/Common/Commands/EditorCommandSubsystem.h"
#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Input/Model/EditorShortcutMap.h"
#include "Editor/Common/Widgets/EditorVirtualList.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Widgets/Model/EditorListFilter.h"

#include "Engine/Input/RawInputEvent.h"
#include "Engine/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    ShortcutsPanel::ShortcutsPanel()
        : EditorPanel( EditorPanelOpenState::Closed )
        , _filter{}
        , _label{}
        , _listRow{}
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
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "ResetAll" ) } ) )
            _capture.resetAllShortcuts( bindings );
        EditorAutomationMarks::record( "shortcuts.resetAll" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSettings", "ResetAllShortcuts" ) );
        ImGui::SameLine();
        EditorWidgets::drawSearchField( "##ShortcutFilter", _filter, SW_LOCKEY( "EditorSettings", "SearchShortcutsHint" ), EditorWidth::fill(), false );

        drawConflictPrompt( bindings );
        drawShortcutTable( shortcuts, bindings );
    }

    void ShortcutsPanel::pollShortcutCapture( IShortcutBindings& bindings )
    {
        // 수정 키만 누른 동안은 조합이 아니다 — 기다린다.
        if ( _capture.isWaitingForChord() == false )
            return;
        Key   pressedKey      = Key::Unknown;
        uint8 pressedModifier = ModifierKey::None;
        if ( ImGuiKeyForward::findPressedChord( pressedKey, pressedModifier ) )
            _capture.submitChord( bindings, pressedKey, pressedModifier );
    }

    void ShortcutsPanel::drawConflictPrompt( IShortcutBindings& bindings )
    {
        if ( _capture.hasConflict() == false )
            return;
        EditorThemeUtil::textError( SW_LOCKEY( "EditorSettings", "ShortcutInUse" ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "Replace" ) } ) )
            _capture.confirmReplace( bindings );
        EditorAutomationMarks::record( "shortcuts.replace" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSettings", "ReplaceShortcut" ) );
        if ( EditorWidgets::drawInlineButton( { EditorButtonShape::Text, SW_LOCKEY( "EdVerb", "Cancel" ) } ) )
            _capture.cancel( bindings );
        EditorAutomationMarks::record( "shortcuts.cancel" );
    }

    void ShortcutsPanel::drawShortcutTable( const EditorShortcutMap& shortcuts, IShortcutBindings& bindings )
    {
        const EditorCommandSubsystem& registry = ShortcutsViewModel::getCommandRegistry();
        const EditorListFilter        filter{ _filter.c_str() };
        // 단추 칸은 Set + Reset 두 단추 폭만 잡는다 — 고정 160px 이 이름 칸을 눌러 "Compile Game (SWGa" 처럼 잘렸다(uiaudit).
        const float32 actionsWidth = EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "Set" ) ) + ImGui::GetStyle().ItemSpacing.x +
                                     EditorChrome::measureSmallButton( SW_LOCKEY( "EdVerb", "Reset" ) );
        const EditorTableScope table = EditorWidgets::beginHeaderTable( "##Shortcuts",
                                                                        { EditorTableColumn::stretch( "Command", 2.0f ),
                                                                          EditorTableColumn::stretch( "Category", 1.0f ),
                                                                          EditorTableColumn::stretch( "Shortcut", 1.5f ),
                                                                          EditorTableColumn::fixed( "##Actions", EditorWidth::measured( actionsWidth ) ) },
                                                                        ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollY );
        if ( table.isOpen() == false )
            return;
        // 거르기는 모든 명령을 훑지만 조합 글(`formatShortcutLabel`)은 필터가 걸렸을 때만 모두 만든다. 줄은 보이는 구간만 그리고 글을 만든다(`EditorVirtualList`).
        _listRow.clear();
        for ( const EditorCommandDesc& desc : registry.getCommands() )
        {
            if ( desc._inputAction.empty() )
                continue;
            if ( filter.isActive() )
            {
                shortcuts.formatShortcutLabel( desc._inputAction, _label );
                if ( filter.matchesAny( { desc._label, desc._id, desc._category, _label } ) == false )
                    continue;
            }
            _listRow.push_back( &desc );
        }
        EditorVirtualList list( static_cast<int32>( _listRow.size() ) );
        while ( list.step() )
        {
            for ( int32 row = list.getBegin(); row < list.getEnd(); ++row )
            {
                const EditorCommandDesc& desc = *_listRow[static_cast<size_t>( row )];
                shortcuts.formatShortcutLabel( desc._inputAction, _label );
                drawShortcutRow( shortcuts, bindings, desc, _label );
            }
        }
    }

    void ShortcutsPanel::drawShortcutRow( const EditorShortcutMap& shortcuts, IShortcutBindings& bindings, const EditorCommandDesc& desc, const string& shortcutLabel )
    {
        const EditorIDScope idScope( desc._id.c_str() );
        ImGui::TableNextRow();
        if ( _capture.isConflictRow( desc._inputAction ) )
        {
            constexpr float32 kConflictRowAlpha = 0.35f;
            ImGui::TableSetBgColor( ImGuiTableBgTarget_RowBg0, ImGui::GetColorU32( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ).withAlpha( kConflictRowAlpha ) ) ) );
        }
        ImGui::TableSetColumnIndex( 0 );
        EditorWidgets::drawClampedLabel( desc._label, EditorWidth::fill(), 1 ); // 좁으면 말줄임 + 호버에 전체
        ImGui::TableSetColumnIndex( 1 );
        ImGui::TextDisabled( "%s", desc._category.c_str() );
        ImGui::TableSetColumnIndex( 2 );
        if ( _capture.isCapturing( desc._inputAction ) )
            EditorThemeUtil::textAccent( SW_LOCKEY( "EditorSettings", "PressKeyCombo" ) );
        else
            EditorWidgets::drawClampedLabel( shortcutLabel, EditorWidth::fill(), 1 );
        ImGui::TableSetColumnIndex( 3 );
        if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdText", "Set" ) } ) )
            _capture.beginCapture( bindings, desc._inputAction );
        EditorAutomationMarks::recordFormat( "shortcuts.set.%#", desc._id );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSettings", "SetShortcut" ) );
        if ( shortcuts.isShortcutModified( desc._inputAction ) )
        {
            if ( EditorWidgets::drawInlineButton( EditorButtonDesc::labeled( EditorButtonShape::SmallText, SW_LOCKEY( "EdVerb", "Reset" ), SW_LOCKEY( "EditorSettings", "ResetShortcut" ) ) ) )
                _capture.resetShortcut( bindings, desc._inputAction );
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

    SW_EDITOR_PANEL( ShortcutsPanel, ShortcutsPanel::kPanelID, EditorPanelCategory::Tool, Shortcuts );
} // namespace sw::editor
