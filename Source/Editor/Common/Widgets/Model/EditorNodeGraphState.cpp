// EditorNodeGraph 의 Model 반쪽(ImGui 없음): 복사 버퍼를 `EditorWidgetStateSubsystem` 에서 읽고 쓴다. 그리기는 `EditorNodeGraph.cpp`(View)다.
#include "pch.h"

#include "Editor/Common/Widgets/EditorNodeGraph.h"
#include "Editor/Common/Widgets/Model/EditorWidgetStateSubsystem.h"

namespace sw::editor
{
    void EditorNodeGraph::storeClipboard( string_view kind, string text )
    {
        EditorGraphClipboard& clipboard = getInEditorScope<EditorWidgetStateSubsystem>().getGraphClipboard();
        clipboard._kind                 = string{ kind };
        clipboard._text                 = std::move( text );
    }

    bool EditorNodeGraph::tryGetClipboard( string_view kind, string& outText )
    {
        const EditorGraphClipboard& clipboard = getInEditorScope<EditorWidgetStateSubsystem>().getGraphClipboard();
        if ( clipboard._text.empty() || string_view{ clipboard._kind } != kind )
            return false;
        outText = clipboard._text;
        return true;
    }
} // namespace sw::editor
