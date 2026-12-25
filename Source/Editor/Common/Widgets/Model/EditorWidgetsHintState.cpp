// EditorWidgets 의 Model 반쪽(ImGui 없음): 0건 안내 기록을 `EditorWidgetStateSubsystem` 에서 읽고 쓴다. 그리기는 `EditorWidgets.cpp`(View)다.
#include "pch.h"

#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Widgets/Model/EditorWidgetStateSubsystem.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

namespace sw::editor
{
    void EditorWidgets::recordNoSearchResultHint( uint32 filteredFrame )
    {
        getInEditorScope<EditorWidgetStateSubsystem>().getSearchHintRecord()._filteredHintFrame = filteredFrame;
    }

    uint32 EditorWidgets::getFilteredNoResultHintFrame()
    {
        return getInEditorScope<EditorWidgetStateSubsystem>().getSearchHintRecord()._filteredHintFrame;
    }

    void EditorWidgets::recordEmptyStateIcon( uint32 windowID, uint32 frame )
    {
        getInEditorScope<EditorWidgetStateSubsystem>().getSearchHintRecord()._mapEmptyStateIconFrame[windowID] = frame;
    }

    uint32 EditorWidgets::getEmptyStateIconFrame( uint32 windowID )
    {
        const unordered_map<uint32, uint32>& mapFrame = getInEditorScope<EditorWidgetStateSubsystem>().getSearchHintRecord()._mapEmptyStateIconFrame;
        const auto                           itFrame  = mapFrame.find( windowID );
        return itFrame != mapFrame.end() ? itFrame->second : 0;
    }

    void EditorWidgets::recordAssetKindIcon( uint32 frame )
    {
        getInEditorScope<EditorWidgetStateSubsystem>().getSearchHintRecord()._assetKindIconFrame = frame;
    }

    uint32 EditorWidgets::getAssetKindIconFrame()
    {
        return getInEditorScope<EditorWidgetStateSubsystem>().getSearchHintRecord()._assetKindIconFrame;
    }

    const string& EditorWidgets::findNoSearchResultText( string_view filter )
    {
        // 필터를 서식 인자로 넘긴다. 그래서 검색어에 '{' · '%' 가 들어와도 서식으로 해석되지 않는다.
        return getInEditorScope<EditorWidgetStateSubsystem>().getSearchHintRecord()._text.acquireByText( filter, [filter]
        { return SW_LOCKEYFORMAT( "EdCommon", "NoMatchesForFilter", TextArgumentList().addText( "filter", filter ) ); } );
    }
} // namespace sw::editor
