#include "pch.h"

#include "Editor/Common/Widgets/EditorDebugHUDControls.h"

#include "Core/Log/Logger.h"

#include "Editor/Common/Config/EditorIconGlyphTable.h"
#include "Editor/Common/Config/EditorPreferencesStore.h"
#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Widgets/Model/EditorDebugHUDControlsViewModel.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    SW_EDITOR_PREFERENCES_PAGE( DebugHUDSubsystem, "debug_hud", "Editor/Debug HUD", 360, &EditorDebugHUDControls::drawPreferencesPage );

    void EditorDebugHUDControls::drawMasterToggle( const utf8* pMark )
    {
        EditorDebugHUDControlsState state;
        EditorDebugHUDControlsViewModel::gatherToggle( state );
        const bool bShown = state._bShown;
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( state._bAvailable == false );
            if ( EditorWidgets::drawButton( { EditorButtonKind::Icon, "##debugHUD", bShown, SW_EDITOR_ICON( "Chart" ),
                                              "Debug HUD in the game view (Ctrl+F3) - right click for sections. It shows while playing" } ) &&
                 state._bAvailable )
                EditorDebugHUDControlsViewModel::setShown( bShown == false );
        }
        EditorAutomationTags::record( pMark );
        drawSectionPopupOnRightClick( "##debugHUDSections" );
    }

    void EditorDebugHUDControls::drawSectionChecklist()
    {
        EditorDebugHUDControlsState state;
        EditorDebugHUDControlsViewModel::gather( state );
        drawSectionChecklist( state );
    }

    void EditorDebugHUDControls::drawSectionChecklist( const EditorDebugHUDControlsState& state )
    {
        if ( state._bAvailable == false )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdCommon", "DebugHUDNotRunning" ) );
            return;
        }
        for ( const EditorDebugHUDSectionRow& section : state._listSection )
        {
            bool                 bShown = section._bShown;
            const ScopedEditorID idScope( section._pName );
            if ( EditorWidgets::drawToggle( { EditorToggleKind::Checkbox, section._pTitle, &bShown } ) && EditorDebugHUDControlsViewModel::setSectionShown( section._pName, bShown ) == false )
                SW_LOG_WARNING_ID( "EditorDebugHUD.DebugHUDSectionNot", "Debug HUD section '%#' is not registered any more", section._pName );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTip", "DebugHUDSection" ) );
            EditorAutomationTags::recordFormat( "debugHUD.section.%#", section._pName );
            ImGui::SameLine();
            ImGui::TextDisabled( "%s", section._pName );
        }
    }

    void EditorDebugHUDControls::drawLayoutParams()
    {
        EditorDebugHUDControlsState state;
        EditorDebugHUDControlsViewModel::gather( state );
        drawLayoutParams( state );
    }

    void EditorDebugHUDControls::drawLayoutParams( const EditorDebugHUDControlsState& state )
    {
        if ( state._bAvailable == false )
            return;
        const int32 cornerCount = static_cast<int32>( state._listCornerName.size() );
        const utf8* pCornerName = 0 <= state._corner && state._corner < cornerCount ? state._listCornerName[static_cast<size_t>( state._corner )] : "";
        if ( const ScopedEditorMenu combo = EditorWidgets::beginCombo( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdWidget", "Corner" ), "Corner" ), pCornerName ) )
        {
            for ( int32 option = 0; option < cornerCount; ++option )
            {
                if ( EditorWidgets::drawSelectable( { state._listCornerName[static_cast<size_t>( option )], option == state._corner } ) )
                    EditorDebugHUDControlsViewModel::setCorner( option );
            }
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTip", "DebugHUDCorner" ) );
        float32 opacity = state._opacity;
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "Opacity" ) );
        if ( EditorWidgets::sliderFloat( SW_WIDGET_ID( "##Opacity" ), &opacity, state._minOpacity, state._maxOpacity, "%.2f" ) )
            EditorDebugHUDControlsViewModel::setOpacity( opacity );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTip", "DebugHUDOpacity" ) );
        if ( EditorWidgets::drawButton( { EditorButtonKind::Text, SW_LOCKEY( "EdText", "OpenInGameSettingsWindow" ) } ) && EditorDebugHUDControlsViewModel::openWindow() == false )
            SW_LOG_WARNING_ID( "EditorDebugHUD.DebugHUDSettingsWindow", "The Debug HUD settings window could not be opened - the reason is logged above" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTip", "DebugHUDOpenWindow" ) );
    }

    void EditorDebugHUDControls::drawPreferencesPage()
    {
        EditorDebugHUDControlsState state;
        EditorDebugHUDControlsViewModel::gather( state );
        if ( state._bAvailable == false )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdCommon", "DebugHUDNotRunningHost" ) );
            return;
        }
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EdCommon", "DebugHUDSavedIn" ) );
        bool bShown = state._bShown;
        if ( EditorWidgets::drawToggle( { EditorToggleKind::Checkbox, SW_LOCKEY( "EdLabel", "ShowDebugHUDCtrlF3" ), &bShown } ) )
            EditorDebugHUDControlsViewModel::setShown( bShown );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "DebugHUDShow" ) );
        EditorAutomationTags::record( "preferences.debugHUD.shown" );
        ImGui::SeparatorText( SW_LOCKEY( "EdSection", "Sections" ) );
        drawSectionChecklist( state );
        ImGui::SeparatorText( SW_LOCKEY( "EdSection", "Layout" ) );
        drawLayoutParams( state );
    }

    void EditorDebugHUDControls::drawSectionPopupOnRightClick( const utf8* pPopupID )
    {
        if ( const ScopedEditorPopup popupScope = EditorInputGUI::beginItemContextMenu( pPopupID ) )
        {
            EditorDebugHUDControlsState state;
            EditorDebugHUDControlsViewModel::gather( state );
            ImGui::SeparatorText( SW_LOCKEY( "EdSection", "DebugHUDSections" ) );
            drawSectionChecklist( state );
            ImGui::Separator();
            drawLayoutParams( state );
        }
    }
} // namespace sw::editor
