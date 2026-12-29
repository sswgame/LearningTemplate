#include "pch.h"

#include "Editor/Panels/Config/Preferences/ShortcutsPanel.h"

#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Shell/Backend/ImGuiKeyForward.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/Model/EditorShortcutMap.h"
#include "Editor/Shell/Widget/EditorVirtualList.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Shell/Widget/Model/EditorListFilter.h"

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

        drawConflictPrompt( bindings );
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

    void ShortcutsPanel::drawConflictPrompt( IShortcutBindings& bindings )
    {
        if ( _capture.hasConflict() == false )
            return;
        EditorThemeUtil::textError( SW_LOCKEY( "EditorSettings", "ShortcutInUse" ) );
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "Replace" ) } ) )
            _capture.confirmReplace( bindings );
        EditorAutomationTags::record( "shortcuts.replace" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSettings", "ReplaceShortcut" ) );
        if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdVerb", "Cancel" ) } ) )
            _capture.cancel( bindings );
        EditorAutomationTags::record( "shortcuts.cancel" );
    }

    void ShortcutsPanel::drawShortcutTable( const EditorShortcutMap& shortcuts, IShortcutBindings& bindings )
    {
        const EditorCommandSubsystem& registry = ShortcutsViewModel::getCommandRegistry();
        const EditorListFilter        filter{ _filter.c_str() };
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
        // 명령은 수백 개다 — 걸러 낸 줄 가운데 보이는 것만 그리고 조합 글도 그 줄만 만든다(걸러내지 않을 때는 모든 줄이 든다).
        string label;
        _listRow.clear();
        for ( const EditorCommandDesc& desc : registry.getCommands() )
        {
            if ( desc._inputAction.empty() )
                continue;
            if ( filter.isActive() )
            {
                shortcuts.formatShortcutLabel( desc._inputAction, label );
                if ( filter.matchesAny( { desc._label, desc._id, desc._category, label } ) == false )
                    continue;
            }
            _listRow.push_back( &desc );
        }
        EditorVirtualList virtualList( static_cast<int32>( _listRow.size() ) );
        while ( virtualList.step() )
        {
            for ( int32 row = virtualList.getBegin(); row < virtualList.getEnd(); ++row )
            {
                const EditorCommandDesc& desc = *_listRow[static_cast<size_t>( row )];
                shortcuts.formatShortcutLabel( desc._inputAction, label );
                drawShortcutRow( shortcuts, bindings, desc, label );
            }
        }
    }

    void ShortcutsPanel::drawShortcutRow( const EditorShortcutMap& shortcuts, IShortcutBindings& bindings, const EditorCommandDesc& desc, const string& shortcutLabel )
    {
        const ScopedEditorID idScope( desc._id.c_str() );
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
        if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdText", "Set" ) } ) )
            _capture.beginCapture( bindings, desc._inputAction );
        EditorAutomationTags::recordFormat( "shortcuts.set.%#", desc._id );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorSettings", "SetShortcut" ) );
        if ( shortcuts.isShortcutModified( desc._inputAction ) )
        {
            if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::SmallText, SW_LOCKEY( "EdVerb", "Reset" ), SW_LOCKEY( "EditorSettings", "ResetShortcut" ) ) ) )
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
