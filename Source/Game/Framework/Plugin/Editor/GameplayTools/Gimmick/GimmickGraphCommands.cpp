/**
 * @file GimmickGraphCommands.cpp
 * @brief 기믹 그래프 확장의 커맨드를 등록합니다. 메뉴(Panel)와 팔레트에서 Gimmick Graph 창을 엽니다.
 */
#include "pch.h"

#include "Editor/Common/Commands/EditorCommandInfo.h"
#include "Editor/Common/Commands/EditorCommandSubsystem.h"
#include "Editor/Common/Config/EditorIconGlyphTable.h"
#include "Editor/Common/GUI/Panel/EditorPanelCollectionSubsystem.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Gimmick/GimmickGraphPanel.h"

namespace sw::editor
{
    SW_EDITOR_PANEL_OPEN_COMMAND( GimmickGraphOpen, "gimmick.openGraphPanel", GimmickGraphPanel );

    SW_EDITOR_COMMAND_INFO( GameplayTools, "gameplaytools.commands", "editor/commands/gameplay_tools.commands.xml" ); // 이 모듈 명령의 표시 · 배치
} // namespace sw::editor
