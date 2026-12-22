#include "pch.h"

#include "Editor/Common/GUI/Panel/EditorGraphDocumentPanel.h"

#include "Editor/Common/Widgets/EditorNodeGraphID.h"
#include "Editor/Common/Workspace/Undo/DocumentEditRecorder.h"

#include <imgui.h>
#include <imgui-node-editor/imgui_node_editor.h>

namespace ed = ax::NodeEditor;

namespace sw::editor
{
    EditorGraphDocumentPanelBase::EditorGraphDocumentPanelBase( const EditorAssetType& kind, const utf8* pNodeMoveEditLabel, NodeEditorBindFunction bindModuleCopy,
                                                                EditorDocumentLoadPolicy loadPolicy, EditorPanelSize initialSize )
        : EditorDocumentPanel{ kind, loadPolicy, initialSize }
        , _nodeGraph{ bindModuleCopy }
        , _pNodeMoveEditLabel{ pNodeMoveEditLabel }
        , _mapPendingPlacement{}
        , _bGraphLayoutReady{ SW_FALSE }
        , _reservedGraph{ 0 }
    {
    }

    void EditorGraphDocumentPanelBase::shutdown()
    {
        _nodeGraph.shutdown();
        EditorDocumentPanel::shutdown();
    }

    void EditorGraphDocumentPanelBase::placeNodeOnNextDraw( uint32 nodeID, const float2& canvasPosition )
    {
        _mapPendingPlacement[nodeID] = canvasPosition; // 같은 노드를 다시 예약하면 자리만 바꾼다
    }

    void EditorGraphDocumentPanelBase::applyNodePlacement( uint32 nodeID )
    {
        const auto iter = _mapPendingPlacement.find( nodeID );
        if ( iter == _mapPendingPlacement.end() )
            return;
        ed::SetNodePosition( EditorNodeGraphID::toNodeID( nodeID ), ImVec2( iter->second._x, iter->second._y ) );
        ed::SelectNode( EditorNodeGraphID::toNodeID( nodeID ), true ); // 새로 넣거나 붙인 노드를 고른다(언리얼 붙여 넣기 · 유니티 복제처럼 바로 옮길 수 있게)
        _mapPendingPlacement.erase( iter );
    }

    void EditorGraphDocumentPanelBase::recordGraphEdit( string_view label ) const
    {
        getDocumentEditRecorder().notifyEdited( label );
    }
} // namespace sw::editor
