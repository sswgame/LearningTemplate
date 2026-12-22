// EditorWidgets 의 Model 반쪽(ImGui 없음): 0건 안내 기록을 에디터 범위 상태 저장소에 둔다. 그리기는 `EditorWidgets.cpp`(View)다.
#include "pch.h"

#include "Editor/Common/Localization/EditorDataLocalization.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Workspace/Layout/EditorStateSubsystem.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

namespace sw::editor
{
    namespace
    {
        struct EditorWidgetsHintStateInternal
        {
            /** @brief 0건 안내를 그린 기록입니다. 감시 값이 읽는다. 에디터 범위의 상태 저장소가 소유해 에디터마다(테스트마다) 따로 쥔다. */
            struct HintState
            {
                uint32                       _filteredHintFrame{ 0 }; ///< 검색어가 있는 0건 안내를 마지막으로 그린 ImGui 프레임(0 = 그린 적 없음)
                LocalizedFormatCache<string> _text{};                 ///< 0건 안내 글(검색어가 키)
            };
        };
    } // namespace

    void EditorWidgets::recordNoSearchResultHint( uint32 filteredFrame )
    {
        getEditorState<EditorWidgetsHintStateInternal::HintState>()._filteredHintFrame = filteredFrame;
    }

    uint32 EditorWidgets::getFilteredNoResultHintFrame()
    {
        return getEditorState<EditorWidgetsHintStateInternal::HintState>()._filteredHintFrame;
    }

    const string& EditorWidgets::findNoSearchResultText( string_view filter )
    {
        // 필터를 서식 인자로 넘긴다. 그래서 검색어에 '{' · '%' 가 들어와도 서식으로 해석되지 않는다.
        return getEditorState<EditorWidgetsHintStateInternal::HintState>()._text.acquireByText( filter, [filter]
        { return SW_LOCKEYFORMAT( "EdCommon", "NoMatchesForFilter", TextArgumentList().addText( "filter", filter ) ); } );
    }
} // namespace sw::editor
