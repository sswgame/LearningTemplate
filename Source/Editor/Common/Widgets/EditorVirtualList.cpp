#include "pch.h"

#include "Editor/Common/Widgets/EditorVirtualList.h"

#include <imgui.h>

namespace sw::editor
{
    EditorVirtualList::EditorVirtualList( int32 rowCount, const EditorHeight& rowHeight )
        : _pClipper{ nullptr }
        , _rowCount{ rowCount }
        , _begin{ 0 }
        , _end{ 0 }
        , _clipperStorage{}
    {
        static_assert( sizeof( ImGuiListClipper ) <= kClipperStorageSize && alignof( ImGuiListClipper ) <= 8, "EditorVirtualList::kClipperStorageSize 를 늘린다" );
        _pClipper                     = sw_placement_new( _clipperStorage ) ImGuiListClipper();
        const float32 screenRowHeight = rowHeight.toImGui();
        _pClipper->Begin( rowCount, screenRowHeight > 0.0f ? screenRowHeight : -1.0f );
    }

    EditorVirtualList::~EditorVirtualList()
    {
        _pClipper->~ImGuiListClipper(); // 소멸자가 End 를 부른다
    }

    void EditorVirtualList::includeItemByIndex( int32 rowIndex )
    {
        if ( 0 <= rowIndex && rowIndex < _rowCount )
            _pClipper->IncludeItemByIndex( rowIndex );
    }

    bool EditorVirtualList::step()
    {
        if ( _pClipper->Step() == false )
            return false;
        _begin = _pClipper->DisplayStart;
        _end   = _pClipper->DisplayEnd;
        return true;
    }
} // namespace sw::editor
