// EditorNodeGraph 의 Model 반쪽(ImGui 없음): 복사 버퍼와 감시 값 기록을 에디터 범위 상태 저장소에 둔다. 그리기는 `EditorNodeGraph.cpp`(View)다.
#include "pch.h"

#include "Editor/Common/Widgets/EditorNodeGraph.h"
#include "Editor/Common/Workspace/Layout/EditorStateSubsystem.h"

namespace sw::editor
{
    namespace
    {
        struct EditorNodeGraphStateInternal
        {
            /** @brief 가장 최근에 그린 그래프의 노드 수 — 감시 값이 읽는다(그래프 패널은 RTTI 없이 찾을 수 없다). 에디터 범위의 상태 저장소가 소유한다. */
            struct DrawnState
            {
                uint32 _nodeCount{ 0 };
                uint32 _autoLinkCount{ 0 };    ///< 핀을 끌어 만든 노드에 이은 링크 수(누적)
                uint32 _alignedNodeCount{ 0 }; ///< 마지막 정렬이 옮긴 노드 수
                bool   _bMinimapShown{ false };
                uint32 _commentCount{ 0 }; ///< 가장 최근에 그린 캔버스의 주석 상자 수
            };

            /** @brief 그래프 복사 버퍼 — 마지막으로 복사한 노드 조각과 그 애셋 종류입니다(유니티처럼 편집기 프로세스 안에 둔다). */
            struct ClipboardState
            {
                string _kind;
                string _text;
            };

            static DrawnState& getDrawn() { return getEditorState<DrawnState>(); }
        };
    } // namespace

    void EditorNodeGraph::storeClipboard( string_view kind, string text )
    {
        EditorNodeGraphStateInternal::ClipboardState& state = getEditorState<EditorNodeGraphStateInternal::ClipboardState>();
        state._kind                                         = string{ kind };
        state._text                                         = std::move( text );
    }

    bool EditorNodeGraph::readClipboard( string_view kind, string& outText )
    {
        const EditorNodeGraphStateInternal::ClipboardState& state = getEditorState<EditorNodeGraphStateInternal::ClipboardState>();
        if ( state._text.empty() || string_view{ state._kind } != kind )
            return false;
        outText = state._text;
        return true;
    }

    void EditorNodeGraph::recordMinimapShown( bool bShown )
    {
        EditorNodeGraphStateInternal::getDrawn()._bMinimapShown = bShown;
    }

    void EditorNodeGraph::recordAlignedNodeCount( uint32 alignedCount )
    {
        EditorNodeGraphStateInternal::getDrawn()._alignedNodeCount = alignedCount;
    }

    void EditorNodeGraph::recordCommentCount( uint32 commentCount )
    {
        EditorNodeGraphStateInternal::getDrawn()._commentCount = commentCount;
    }

    void EditorNodeGraph::addAutoLinkCount()
    {
        ++EditorNodeGraphStateInternal::getDrawn()._autoLinkCount;
    }

    void EditorNodeGraph::recordDrawnNodeCount( uint32 nodeCount )
    {
        EditorNodeGraphStateInternal::getDrawn()._nodeCount = nodeCount;
    }

    uint32 EditorNodeGraph::getDrawnNodeCount()
    {
        return EditorNodeGraphStateInternal::getDrawn()._nodeCount;
    }

    uint32 EditorNodeGraph::getDrawnCommentCount()
    {
        return EditorNodeGraphStateInternal::getDrawn()._commentCount;
    }

    uint32 EditorNodeGraph::getAutoLinkCount()
    {
        return EditorNodeGraphStateInternal::getDrawn()._autoLinkCount;
    }

    uint32 EditorNodeGraph::getAlignedNodeCount()
    {
        return EditorNodeGraphStateInternal::getDrawn()._alignedNodeCount;
    }

    bool EditorNodeGraph::isMinimapShown()
    {
        return EditorNodeGraphStateInternal::getDrawn()._bMinimapShown;
    }
} // namespace sw::editor
