#include "pch.h"

#include "Editor/Shell/GUI/Model/EditorMainFrameSubsystem.h"

namespace sw::editor
{
    void EditorMainFrameSubsystem::resetToFreshEditor()
    {
        _menuBarState = EditorMenuBarUIState{};
        _playToolbar  = EditorPlayToolbarViewModel{};
        _statusCache  = EditorStatusCache{};
    }
} // namespace sw::editor
