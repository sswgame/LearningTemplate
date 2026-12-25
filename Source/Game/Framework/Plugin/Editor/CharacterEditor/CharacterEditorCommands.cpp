/**
 * @file CharacterEditorCommands.cpp
 * @brief 캐릭터 편집 확장의 커맨드를 등록합니다. 메뉴(Panel)와 팔레트에서 Character Editor 패널과 Paired Animation 창을 엽니다.
 */
#include "pch.h"

#include "Editor/Common/Commands/EditorCommandInfo.h"
#include "Editor/Common/Commands/EditorCommandSubsystem.h"
#include "Editor/Common/Config/EditorIconGlyphTable.h"
#include "Editor/Common/GUI/Panel/EditorPanelCollectionSubsystem.h"

#include "Engine/Text/Localization/LocalizationSubsystem.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/CharacterEditorPanel.h"
#include "Game/Framework/Plugin/Editor/CharacterEditor/PairedAnimationPanel.h"

namespace sw
{
    // 에디터 확장 CharacterEditor 의 글(엔진 현지화 폴더의 `editor_plugins/character_editor/`) — 이 모듈이 올라온 동안만 조회 사슬에 든다. 배포 팩에 담지 않는다.
    SW_LOCALIZATION_PROJECT( EditorPluginCharacterEditorText, "engine/localization/editor_plugins/character_editor/character_editor.locproject.xml" );
} // namespace sw

namespace sw::editor
{
    SW_EDITOR_PANEL_OPEN_COMMAND( CharacterEditorOpen, "charactereditor.openPanel", CharacterEditorPanel );

    SW_EDITOR_COMMAND_INFO( CharacterEditor, "charactereditor.commands", "editor/commands/character_editor.commands.xml" ); // 이 모듈 명령의 표시 · 배치
    SW_EDITOR_PANEL_OPEN_COMMAND( PairedAnimationOpen, "charactereditor.openPairedAnimation", PairedAnimationPanel );
} // namespace sw::editor
