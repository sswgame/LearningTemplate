/**
 * @file AdminToolCommands.cpp
 * @brief GM 도구 확장의 커맨드를 등록합니다. 메뉴(Panel)와 팔레트에서 GM Tool 패널을 엽니다.
 */
#include "pch.h"

#include "Editor/Base/Commands/EditorCommandInfo.h"
#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"

#include "Game/Framework/Kits/Feature/Online/Admin/Editor/AdminToolPanel.h"

namespace sw::editor
{
    namespace
    {
        void openAdminToolPanel()
        {
            if ( editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().setPanelOpen<AdminToolPanel>( true ) )
                SW_LOG_INFO_ID( "Admin.PanelOpened", "GM Tool panel opened" );
        }
    } // namespace

    SW_EDITOR_COMMAND( AdminToolOpen, "admin.openToolPanel", "GM Tool", "Opens the GM tool panel",
                       EditorCommandInfo( "Admin", SW_EDITOR_ICON_NAME( "Settings" ) ),
                       &openAdminToolPanel, nullptr, NoScene, nullptr );
} // namespace sw::editor
