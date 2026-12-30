// 포커스 창의 되돌리기 스택을 움직이는 입구 하나(편집 잠금 판정)입니다.
#include "pch.h"

#include "Editor/Base/Workspace/Undo/EditorUndoCommands.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 편집 잠금이 풀려 있으면 포커스 창의 스택, 아니면 nullptr 입니다. */
        CommandStack* findUnlockedStack()
        {
            if ( EditorPlaySessionSubsystem::getLiveState().allowsSceneEdits() == false )
                return nullptr;
            return EditorFocusUtil::getFocusedCommandStack();
        }
    } // namespace

    bool EditorUndoCommands::undo()
    {
        CommandStack* const pStack = findUnlockedStack();
        return pStack != nullptr && pStack->undo();
    }

    bool EditorUndoCommands::redo()
    {
        CommandStack* const pStack = findUnlockedStack();
        return pStack != nullptr && pStack->redo();
    }

    bool EditorUndoCommands::undo( CommandStack& stack )
    {
        return EditorPlaySessionSubsystem::getLiveState().allowsSceneEdits() && stack.undo();
    }

    bool EditorUndoCommands::redo( CommandStack& stack )
    {
        return EditorPlaySessionSubsystem::getLiveState().allowsSceneEdits() && stack.redo();
    }

    bool EditorUndoCommands::canUndo( const CommandStack& stack )
    {
        return EditorPlaySessionSubsystem::getLiveState().allowsSceneEdits() && stack.canUndo();
    }

    bool EditorUndoCommands::canRedo( const CommandStack& stack )
    {
        return EditorPlaySessionSubsystem::getLiveState().allowsSceneEdits() && stack.canRedo();
    }

    bool EditorUndoCommands::jumpTo( size_t stepIndex )
    {
        CommandStack* const pStack = findUnlockedStack();
        if ( pStack == nullptr || pStack->isEditOpen() )
            return false;
        pStack->jumpTo( stepIndex );
        return true;
    }

    bool EditorUndoCommands::clear()
    {
        CommandStack* const pStack = findUnlockedStack();
        if ( pStack == nullptr || pStack->isEditOpen() )
            return false;
        pStack->clear();
        return true;
    }
} // namespace sw::editor
