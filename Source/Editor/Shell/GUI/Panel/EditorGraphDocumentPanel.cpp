#include "pch.h"

#include "Editor/Shell/GUI/Panel/EditorGraphDocumentPanel.h"

namespace sw::editor
{
    EditorGraphDocumentPanel::EditorGraphDocumentPanel( const EditorAssetType& type, EditorNodeGraph::ModuleBindFunction bindModuleCopy, EditorDocumentLoadPolicy loadPolicy, EditorTextExtent initialSize )
        : EditorDocumentPanel{ type, loadPolicy, initialSize }
        , _nodeGraph{ bindModuleCopy }
    {
    }

    void EditorGraphDocumentPanel::shutdown()
    {
        _nodeGraph.shutdown();
        EditorDocumentPanel::shutdown();
    }
} // namespace sw::editor
