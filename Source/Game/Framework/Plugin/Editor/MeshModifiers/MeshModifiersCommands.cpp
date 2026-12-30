/**
 * @file MeshModifiersCommands.cpp
 * @brief 메시 모디파이어 확장의 커맨드를 등록합니다. 메뉴(Panel)와 팔레트에서 Mesh Modifiers 패널을 엽니다.
 */
#include "pch.h"

#include "Editor/Base/Commands/EditorCommandInfo.h"
#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"

#include "Engine/Text/Localization/LocalizationSubsystem.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/MeshModifiersPanel.h"

namespace sw
{
    // 에디터 확장 MeshModifiers 의 글(에디터 현지화 폴더의 `plugins/mesh_modifiers/`) — 이 모듈이 올라온 동안만 조회 사슬에 든다. 배포 팩에 담지 않는다.
    SW_STATIC_REGISTRATION( LocalizationModuleProject, EditorPluginMeshModifiersText, "editor/localization/plugins/mesh_modifiers/mesh_modifiers.locproject.xml" );
} // namespace sw

namespace sw::editor
{
    SW_EDITOR_REGISTER( EditorCommandRegistration, MeshModifiersOpen,
                        EditorCommandRegistration::makeWindowCommand<&EditorPanelCollectionSubsystem::runOpenCommand<MeshModifiersPanel>>( "meshmodifiers.openPanel" ) );

    SW_EDITOR_REGISTER( EditorCommandInfoRegistration, MeshModifiers, { "meshmodifiers.commands", 0 }, "editor/commands/mesh_modifiers.commands.xml" ); // 이 모듈 명령의 표시 · 배치
} // namespace sw::editor
