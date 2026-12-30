/**
 * @file GimmickGraphCommands.cpp
 * @brief 기믹 그래프 확장의 커맨드를 등록합니다. 메뉴(Panel)와 팔레트에서 Gimmick Graph 창을 엽니다.
 */
#include "pch.h"

#include "Editor/Base/Commands/EditorCommandInfo.h"
#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Gimmick/GimmickGraphPanel.h"

namespace sw::editor
{
    SW_EDITOR_REGISTER( EditorCommandRegistration, GimmickGraphOpen,
                        EditorCommandRegistration::makeWindowCommand<&EditorPanelCollectionSubsystem::runOpenCommand<GimmickGraphPanel>>( "gimmick.openGraphPanel" ) );

    SW_EDITOR_REGISTER( EditorCommandInfoRegistration, GameplayTools, { "gameplaytools.commands", 0 }, "editor/commands/gameplay_tools.commands.xml" ); // 이 모듈 명령의 표시 · 배치
} // namespace sw::editor
