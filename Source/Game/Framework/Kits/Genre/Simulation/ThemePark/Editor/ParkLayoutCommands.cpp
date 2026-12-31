/**
 * @file ParkLayoutCommands.cpp
 * @brief ThemePark 확장의 커맨드를 등록합니다. 메뉴(Panel)와 팔레트에서 Park Layout 패널을 엽니다.
 */
#include "pch.h"

#include "Editor/Base/Commands/EditorCommandInfo.h"
#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"

#include "Game/Framework/Kits/Genre/Simulation/ThemePark/Editor/ParkLayoutPanel.h"

namespace sw::editor
{
    namespace
    {
        // [doc:command-open]
        void openParkLayoutPanel()
        {
            if ( editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().setPanelOpen<ParkLayoutPanel>( true ) )
                SW_LOG_INFO_ID( "ParkLayoutCommands.ParkLayoutPanelOpened", "Park Layout panel opened" );
        }
        // [/doc:command-open]
    } // namespace

    // [doc:command-register]
    SW_EDITOR_COMMAND( ParkLayoutOpen, "themepark.openLayoutPanel", "Park Layout", "Opens the ride layout panel",
                       EditorCommandInfo( "ThemePark", SW_EDITOR_ICON_NAME( "Map" ) ),
                       &openParkLayoutPanel, nullptr, NoScene, nullptr );
    // [/doc:command-register]
} // namespace sw::editor
