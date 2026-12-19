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
            /** @brief 그래프 복사 버퍼 — 마지막으로 복사한 노드 조각과 그 애셋 종류입니다(유니티처럼 편집기 프로세스 안에 둔다). */
            struct ClipboardState
            {
                string _kind;
                string _text;
            };
        };
    } // namespace

    void EditorNodeGraph::storeClipboard( string_view kind, string text )
    {
        EditorNodeGraphStateInternal::ClipboardState& state = getEditorState<EditorNodeGraphStateInternal::ClipboardState>();
        state._kind                                         = string{ kind };
        state._text                                         = std::move( text );
    }

    bool EditorNodeGraph::tryGetClipboard( string_view kind, string& outText )
    {
        const EditorNodeGraphStateInternal::ClipboardState& state = getEditorState<EditorNodeGraphStateInternal::ClipboardState>();
        if ( state._text.empty() || string_view{ state._kind } != kind )
            return false;
        outText = state._text;
        return true;
    }

    EditorNodeGraph::DrawnState& EditorNodeGraph::getDrawnState()
    {
        return getEditorState<DrawnState>();
    }
} // namespace sw::editor
