#include "pch.h"

#include "Editor/Common/Workspace/Play/EditorSceneGenerationReset.h"

#include "Editor/Common/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Common/Workspace/Undo/CommandStack.h"

namespace sw::editor
{
    bool EditorSceneGenerationReset::apply( EditorWorkspaceSubsystem& workspace, uint64 generation )
    {
        if ( generation == workspace.getObservedSceneGeneration() )
            return false;
        workspace.setObservedSceneGeneration( generation );
        workspace.clearSelection();
        workspace.getSceneDocument().getStack().clear(); // 플레이 중이면 맡긴 편집 씬의 내역 · 저장 지점은 그대로다(`CommandStack::isAtSavePoint`)
        return true;
    }
} // namespace sw::editor
