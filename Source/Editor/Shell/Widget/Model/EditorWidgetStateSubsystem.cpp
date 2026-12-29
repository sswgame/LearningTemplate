#include "pch.h"

#include "Editor/Shell/Widget/Model/EditorWidgetStateSubsystem.h"

namespace sw::editor
{
    void EditorWidgetStateSubsystem::resetToFreshEditor()
    {
        _graphClipboard     = GraphClipboard{};
        _graphDrawnRecord   = GraphDrawnRecord{};
        _searchHintRecord   = SearchHintRecord{};
        _componentIconCache = ComponentIconCache{};
        _componentTypeMenu  = EditorComponentTypeMenu{};
    }

    const EditorComponentTypeMenu& EditorWidgetStateSubsystem::refreshComponentTypeMenu()
    {
        _componentTypeMenu.refresh();
        return _componentTypeMenu;
    }
} // namespace sw::editor
