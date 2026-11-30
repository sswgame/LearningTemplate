#include "pch.h"

#include "Editor/Common/Widgets/EditorDebugHUDControls.h"

#include "Core/Log/Logger.h"

#include "DevTools/Client/DebugHUD/DebugHUDSubsystem.h"

#include "Editor/Common/Config/EditorIconGlyphTable.h"
#include "Editor/Common/Config/EditorPreferencesStore.h"
#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/SelfTest/EditorSelfTestInput.h"

#include "Engine/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        /** @brief 게임 디버그 HUD 입니다(개발 도구의 기동 단계 서브시스템). 없으면(UI 없는 실행 · 테스트 호스트) nullptr 입니다. */
        DebugHUDSubsystem* findEditorDebugHUDControlsTarget()
        {
            return editor::findSubsystem<DebugHUDSubsystem>();
        }
    } // namespace

    SW_EDITOR_PREFERENCES_PAGE( DebugHUDSubsystem, "debug_hud", "Editor/Debug HUD", 360, &EditorDebugHUDControls::drawPreferencesPage );

    void EditorDebugHUDControls::drawMasterToggle( const utf8* pMark )
    {
        DebugHUDSubsystem* pHUD   = findEditorDebugHUDControlsTarget();
        const bool         bShown = pHUD != nullptr && pHUD->isShown();
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( pHUD == nullptr );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Icon, "##debugHUD", bShown, SW_EDITOR_ICON( "Chart" ),
                                              "Debug HUD in the game view (Ctrl+F3) - right click for sections. It shows while playing" } ) &&
                 pHUD != nullptr )
                pHUD->setShown( bShown == false );
        }
        EditorSelfTestMarks::record( pMark );
        drawSectionPopupOnRightClick( "##debugHUDSections" );
    }

    void EditorDebugHUDControls::drawSectionChecklist()
    {
        DebugHUDSubsystem* pHUD = findEditorDebugHUDControlsTarget();
        if ( pHUD == nullptr )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdCommon", "DebugHUDNotRunning" ) );
            return;
        }
        for ( const DebugHUDSectionRegistration* pSection : editor::getSubsystem<DebugHUDRegistrySubsystem>().getSections() )
        {
            bool                bShown = DebugHUDSubsystem::isSectionShown( *pSection );
            const EditorIDScope idScope( pSection->_pName );
            if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, pSection->_pTitle, &bShown } ) && pHUD->setSectionShown( pSection->_pName, bShown ) == false )
                SW_LOG_WARNING_ID( "EditorDebugHUD.DebugHUDSectionNot", "Debug HUD section '%#' is not registered any more", pSection->_pName );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTip", "DebugHUDSection" ) );
            EditorSelfTestMarks::recordFormat( "debugHUD.section.%#", pSection->_pName );
            ImGui::SameLine();
            ImGui::TextDisabled( "%s", pSection->_pName );
        }
    }

    void EditorDebugHUDControls::drawLayoutOptions()
    {
        DebugHUDSubsystem* pHUD = findEditorDebugHUDControlsTarget();
        if ( pHUD == nullptr )
            return;
        int32 corner = static_cast<int32>( DebugHUDSubsystem::getCorner() );
        if ( EditorWidgets::beginCombo( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdWidget", "Corner" ), "Corner" ), DebugHUDSubsystem::getCornerName( DebugHUDSubsystem::getCorner() ) ) )
        {
            for ( int32 option = 0; option < static_cast<int32>( DebugHUDCorner::Count ); ++option )
            {
                if ( EditorWidgets::drawSelectable( { DebugHUDSubsystem::getCornerName( static_cast<DebugHUDCorner>( option ) ), option == corner } ) )
                    pHUD->setCorner( static_cast<DebugHUDCorner>( option ) );
            }
            ImGui::EndCombo();
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTip", "DebugHUDCorner" ) );
        float32 opacity = DebugHUDSubsystem::getOpacity();
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdField", "Opacity" ) );
        if ( EditorWidgets::sliderFloat( SW_WIDGET_ID( "##Opacity" ), &opacity, DebugHUDSubsystem::kMinOpacity, DebugHUDSubsystem::kMaxOpacity, "%.2f" ) )
            pHUD->setOpacity( opacity );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTip", "DebugHUDOpacity" ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "OpenInGameSettingsWindow" ) } ) && pHUD->openWindow() == false )
            SW_LOG_WARNING_ID( "EditorDebugHUD.DebugHUDSettingsWindow", "The Debug HUD settings window could not be opened - the reason is logged above" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorTip", "DebugHUDOpenWindow" ) );
    }

    void EditorDebugHUDControls::drawPreferencesPage()
    {
        DebugHUDSubsystem* pHUD = findEditorDebugHUDControlsTarget();
        if ( pHUD == nullptr )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdCommon", "DebugHUDNotRunningHost" ) );
            return;
        }
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EdCommon", "DebugHUDSavedIn" ) );
        bool bShown = pHUD->isShown();
        if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdLabel", "ShowDebugHUDCtrlF3" ), &bShown } ) )
            pHUD->setShown( bShown );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "DebugHUDShow" ) );
        EditorSelfTestMarks::record( "preferences.debugHUD.shown" );
        ImGui::SeparatorText( SW_LOCKEY( "EdSection", "Sections" ) );
        drawSectionChecklist();
        ImGui::SeparatorText( SW_LOCKEY( "EdSection", "Layout" ) );
        drawLayoutOptions();
    }

    void EditorDebugHUDControls::drawSectionPopupOnRightClick( const utf8* pPopupID )
    {
        if ( const EditorPopupScope popupScope = EditorInputGUI::beginItemContextMenu( pPopupID ) )
        {
            ImGui::SeparatorText( SW_LOCKEY( "EdSection", "DebugHUDSections" ) );
            drawSectionChecklist();
            ImGui::Separator();
            drawLayoutOptions();
        }
    }
} // namespace sw::editor
