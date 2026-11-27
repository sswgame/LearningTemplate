/**
 * @file MeshModifiersCommands.cpp
 * @brief 메시 모디파이어 확장의 커맨드를 등록합니다. 메뉴(Panel)와 팔레트에서 Mesh Modifiers 패널을 엽니다.
 */
#include "pch.h"

#include "Editor/Common/Commands/EditorCommandSubsystem.h"
#include "Editor/Common/Config/EditorIconGlyphTable.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/Workspace/EditorContext.h"

#include "Engine/Localization/LocalizationSubsystem.h"

#include "GameFramework/Plugin/Editor/MeshModifiers/MeshModifiersPanel.h"

namespace sw
{
    // 에디터 확장 MeshModifiers 의 글(엔진 현지화 폴더의 `editorplugins/meshmodifiers/`) — 이 모듈이 올라온 동안만 조회 사슬에 든다. 배포 팩에 담지 않는다.
    SW_LOCALIZATION_PROJECT( EditorPluginMeshModifiersText, "engine/localization/editorplugins/meshmodifiers/meshmodifiers.locproject.xml" );
} // namespace sw

namespace sw::editor
{
    namespace
    {
        void openMeshModifiersPanel()
        {
            EditorContext& editorContext = editor::getSubsystem<EditorContext>();
            if ( editorContext.getSubsystem<EditorPanelRegistrySubsystem>().setPanelOpen<MeshModifiersPanel>( true ) )
                SW_LOG_INFO_ID( "MeshModifiersCommands.MeshModifiersPanelOpened", "Mesh Modifiers panel opened" );
        }
    } // namespace

    SW_EDITOR_COMMAND( MeshModifiersOpen, "meshmodifiers.openPanel", &openMeshModifiersPanel, nullptr, NoScene );

    SW_EDITOR_COMMAND_INFO( MeshModifiers, "meshmodifiers.commands", "editor/commands/meshmodifiers.commands.xml" ); // 이 모듈 명령의 표시 · 배치
} // namespace sw::editor
