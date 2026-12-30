#include "pch.h"

#include "Editor/Shell/Widget/Model/EditorGraphEditModel.h"

#include "Editor/Base/Workspace/Play/EditorSessionPolicy.h"
#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"

namespace sw::editor
{
    EditorGraphEditState::EditorGraphEditState()
        : _nodeIDs{}
        , _uniquePendingNode{}
        , _uniquePlacingNode{}
        , _pPendingEditLabel{ nullptr }
        , _selectedNodeID{ kNoNode }
        , _selectedLinkID{ 0 }
    {
    }

    void EditorGraphEditState::reset()
    {
        clearSelection();
        clearPlacement();
        _pPendingEditLabel = nullptr;
        _nodeIDs.reset();
    }

    void EditorGraphEditState::clearPlacement()
    {
        _uniquePendingNode.clear();
        _uniquePlacingNode.clear();
    }

    void EditorGraphEditState::placeOnNextFrame( const uint32 nodeID )
    {
        if ( _uniquePendingNode.empty() )
            selectNode( nodeID ); // 캔버스가 다음 프레임에 놓은 노드들을 고르고 첫 노드를 고른 노드로 답한다 — 그 사이에도 같은 노드다
        _uniquePendingNode.insert( nodeID );
    }

    void EditorGraphEditState::selectOnNextFrame( const uint32 nodeID )
    {
        clearPlacement();
        placeOnNextFrame( nodeID );
    }

    void EditorGraphEditState::beginCanvasFrame()
    {
        _uniquePlacingNode = std::move( _uniquePendingNode );
        _uniquePendingNode.clear();
    }

    bool EditorGraphEditState::isPlacing( const uint32 nodeID ) const
    {
        return ContainerUtil::contains( _uniquePlacingNode, nodeID );
    }

    void EditorGraphEditState::selectNode( const uint32 nodeID )
    {
        _selectedNodeID = nodeID;
        _selectedLinkID = 0;
    }

    void EditorGraphEditState::selectLink( const uint32 linkID )
    {
        _selectedNodeID = kNoNode;
        _selectedLinkID = linkID;
    }

    const utf8* EditorGraphEditState::takePendingEdit()
    {
        const utf8* const pLabel = _pPendingEditLabel;
        _pPendingEditLabel       = nullptr;
        return pLabel;
    }

    void EditorGraphEditState::notifyEdited( const DocumentEditRecorder& recorder, const utf8* pLabel )
    {
        recorder.notifyEdited( pLabel );
    }

    bool EditorGraphEditState::hasMoved( const float2& stored, const float2& canvasPosition )
    {
        return EditorSessionPolicy::hasNodeMoved( stored._x, stored._y, canvasPosition._x, canvasPosition._y );
    }
} // namespace sw::editor
