#include "pch.h"

#include "Editor/Panels/Config/Preferences/Model/ShortcutsViewModel.h"

#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Shell/Input/EditorInputActionSubsystem.h"

namespace sw::editor
{
    EditorShortcutMap& ShortcutsViewModel::getShortcuts()
    {
        return editor::EditorSubsystem::getSubsystem<EditorInputActionSubsystem>().getShortcuts();
    }

    const EditorCommandSubsystem& ShortcutsViewModel::getCommandRegistry()
    {
        return editor::EditorSubsystem::getSubsystem<EditorCommandSubsystem>();
    }

    uint32 ShortcutsViewModel::countModifiedShortcuts()
    {
        return getShortcuts().countModifiedShortcuts();
    }

    bool ShortcutsViewModel::rebindShortcut( string_view action, Key key, ModifierKey modifierMask, hashed_string& outConflictAction )
    {
        return getShortcuts().rebindShortcut( action, key, modifierMask, outConflictAction );
    }

    bool ShortcutsViewModel::swapShortcut( string_view action, string_view otherAction, Key key, ModifierKey modifierMask )
    {
        return getShortcuts().swapShortcut( action, otherAction, key, modifierMask );
    }

    void ShortcutsViewModel::resetShortcut( string_view action )
    {
        getShortcuts().resetShortcut( action );
    }

    void ShortcutsViewModel::resetAllShortcuts()
    {
        getShortcuts().resetAllShortcuts();
    }

    void ShortcutsViewModel::setCommandsSuspended( bool bSuspended )
    {
        EditorInputActionSubsystem* const pInput = editor::EditorSubsystem::findSubsystem<EditorInputActionSubsystem>(); // 선택: 종료 경로에서 컨텍스트가 먼저 사라진다
        if ( pInput != nullptr )
            pInput->setCommandsSuspended( bSuspended );
    }
} // namespace sw::editor
