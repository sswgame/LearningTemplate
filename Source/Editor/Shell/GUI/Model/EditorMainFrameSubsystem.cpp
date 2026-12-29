#include "pch.h"

#include "Editor/Shell/GUI/Model/EditorMainFrameSubsystem.h"

#include "Editor/Base/EditorSubsystemRegistration.h"

namespace sw::editor
{
    void EditorMainFrameSubsystem::resetToFreshEditor()
    {
        _menuBarState = EditorMenuBarUIState{};
        _playToolbar  = EditorPlayToolbarViewModel{};
        _statusCache  = EditorStatusCache{};
    }

    SW_EDITOR_SUBSYSTEM( EditorMainFrameSubsystem );
} // namespace sw::editor
