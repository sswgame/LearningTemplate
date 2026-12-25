#include "pch.h"

#include "Editor/Common/Widgets/EditorDebugHUDControls.h"

#include "Core/Log/Logger.h"

#include "Dev/Engine/System/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Tools/Client/DebugHUD/DebugHUDSubsystem.h"

#include "Editor/Common/Config/EditorIconGlyphTable.h"
#include "Editor/Common/Config/EditorPreferencesStore.h"
#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    SW_EDITOR_PREFERENCES_PAGE( DebugHUDSubsystem, "debug_hud", "Editor/Debug HUD", 360, &EditorDebugHUDControls::drawPreferencesPage );

    void EditorDebugHUDControls::drawMasterToggle( const utf8* pMark )
    {
        EditorDebugHUDControlsState state;
        gatherToggle( state );
        const bool bShown = state._bShown;
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( state._bAvailable == false );
            if ( EditorWidgets::drawButton( { EditorButtonKind::Icon, "##debugHUD", bShown, SW_EDITOR_ICON( "Chart" ),
                                              "Debug HUD in the game view (Ctrl+F3) - right click for sections. It shows while playing" } ) &&
                 state._bAvailable )
                setShown( bShown == false );
        }
        EditorAutomationTags::record( pMark );
        drawSectionPopupOnRightClick( "##debugHUDSections" );
    }

    void EditorDebugHUDControls::drawSectionChecklist()
    {
        EditorDebugHUDControlsState state;
        gather( state );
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
            if ( EditorWidgets::drawToggle( { EditorToggleKind::Checkbox, section._pTitle, &bShown } ) && setSectionShown( section._pName, bShown ) == false )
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
        gather( state );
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
                    setCorner( option );
            }
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTip", "DebugHUDCorner" ) );
        float32 opacity = state._opacity;
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "Opacity" ) );
        if ( EditorWidgets::sliderFloat( SW_WIDGET_ID( "##Opacity" ), &opacity, state._minOpacity, state._maxOpacity, "%.2f" ) )
            setOpacity( opacity );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTip", "DebugHUDOpacity" ) );
        if ( EditorWidgets::drawButton( { EditorButtonKind::Text, SW_LOCKEY( "EdText", "OpenInGameSettingsWindow" ) } ) && openWindow() == false )
            SW_LOG_WARNING_ID( "EditorDebugHUD.DebugHUDSettingsWindow", "The Debug HUD settings window could not be opened - the reason is logged above" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTip", "DebugHUDOpenWindow" ) );
    }

    void EditorDebugHUDControls::drawPreferencesPage()
    {
        EditorDebugHUDControlsState state;
        gather( state );
        if ( state._bAvailable == false )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdCommon", "DebugHUDNotRunningHost" ) );
            return;
        }
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EdCommon", "DebugHUDSavedIn" ) );
        bool bShown = state._bShown;
        if ( EditorWidgets::drawToggle( { EditorToggleKind::Checkbox, SW_LOCKEY( "EdLabel", "ShowDebugHUDCtrlF3" ), &bShown } ) )
            setShown( bShown );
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
            gather( state );
            ImGui::SeparatorText( SW_LOCKEY( "EdSection", "DebugHUDSections" ) );
            drawSectionChecklist( state );
            ImGui::Separator();
            drawLayoutParams( state );
        }
    }

    // HUD 서브시스템 읽기 · 고치기 — 그리기 함수는 `EditorDebugHUDControlsState` 만 읽는다
    void EditorDebugHUDControls::gather( EditorDebugHUDControlsState& outState )
    {
        outState._listSection.clear();
        outState._listCornerName.clear();
        gatherToggle( outState );
        if ( outState._bAvailable == false )
            return;
        outState._corner     = static_cast<int32>( DebugHUDSubsystem::getCorner() );
        outState._opacity    = DebugHUDSubsystem::getOpacity();
        outState._minOpacity = DebugHUDSubsystem::kMinOpacity;
        outState._maxOpacity = DebugHUDSubsystem::kMaxOpacity;
        for ( int32 corner = 0; corner < static_cast<int32>( UICorner::Count ); ++corner )
        {
            outState._listCornerName.push_back( DebugHUDSubsystem::getCornerName( static_cast<UICorner>( corner ) ) );
        }
        const DebugHUDRegistrySubsystem* pRegistry = editor::findSubsystem<DebugHUDRegistrySubsystem>();
        if ( pRegistry == nullptr )
            return;
        for ( const DebugHUDSectionRegistration* pSection : pRegistry->getSections() )
        {
            // 실행이 켜는 섹션은 `setSectionShown` 이 거절한다 — 체크 상자로 그리면 누를 때마다 "등록이 풀렸다" 경고만 남는다.
            if ( pSection->isUserSection() )
                outState._listSection.push_back( EditorDebugHUDSectionRow{ pSection->_pName, pSection->_pTitle, DebugHUDSubsystem::isSectionShown( *pSection ) } );
        }
    }

    void EditorDebugHUDControls::gatherToggle( EditorDebugHUDControlsState& outState )
    {
        const DebugHUDSubsystem* pHUD = editor::findSubsystem<DebugHUDSubsystem>();
        outState._bAvailable          = pHUD != nullptr;
        outState._bShown              = pHUD != nullptr && pHUD->isShown();
    }

    void EditorDebugHUDControls::setShown( bool bShown )
    {
        DebugHUDSubsystem* pHUD = editor::findSubsystem<DebugHUDSubsystem>();
        if ( pHUD != nullptr )
            pHUD->setShown( bShown );
    }

    bool EditorDebugHUDControls::setSectionShown( const utf8* pName, bool bShown )
    {
        DebugHUDSubsystem* pHUD = editor::findSubsystem<DebugHUDSubsystem>();
        return pHUD != nullptr && pHUD->setSectionShown( pName, bShown );
    }

    void EditorDebugHUDControls::setCorner( int32 corner )
    {
        DebugHUDSubsystem* pHUD = editor::findSubsystem<DebugHUDSubsystem>();
        if ( pHUD != nullptr )
            pHUD->setCorner( static_cast<UICorner>( corner ) ); // 범위 밖 값은 `getCornerName` 이 모서리 표 안으로 접는다
    }

    void EditorDebugHUDControls::setOpacity( float32 opacity )
    {
        DebugHUDSubsystem* pHUD = editor::findSubsystem<DebugHUDSubsystem>();
        if ( pHUD != nullptr )
            pHUD->setOpacity( opacity );
    }

    bool EditorDebugHUDControls::openWindow()
    {
        DebugHUDSubsystem* pHUD = editor::findSubsystem<DebugHUDSubsystem>();
        return pHUD != nullptr && pHUD->openWindow();
    }
} // namespace sw::editor
