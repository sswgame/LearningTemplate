#include "pch.h"

#include "Editor/Common/Widgets/Model/EditorWidgetStateSubsystem.h"

namespace sw::editor
{
    void EditorWidgetStateSubsystem::resetToFreshEditor()
    {
        _graphClipboard     = EditorGraphClipboard{};
        _graphDrawnRecord   = EditorGraphDrawnRecord{};
        _searchHintRecord   = EditorSearchHintRecord{};
        _componentIconCache = EditorComponentIconCache{};
        _componentTypeMenu  = EditorComponentTypeMenu{};
    }

    const EditorComponentTypeMenu& EditorWidgetStateSubsystem::acquireComponentTypeMenu()
    {
        _componentTypeMenu.refresh();
        return _componentTypeMenu;
    }
} // namespace sw::editor
