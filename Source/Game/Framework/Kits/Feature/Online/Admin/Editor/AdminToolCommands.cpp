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

    SW_EDITOR_COMMAND( AdminToolOpen, "admin.openToolPanel", &openAdminToolPanel, nullptr, NoScene, nullptr );

    SW_EDITOR_REGISTER( EditorCommandInfoRegistration, OnlineAdmin, { "onlineadmin.commands", 0 }, "editor/commands/online_admin.commands.xml" ); // 이 모듈 명령의 표시 · 배치
} // namespace sw::editor
