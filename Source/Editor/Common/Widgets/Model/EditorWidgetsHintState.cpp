// EditorWidgets 의 Model 반쪽(ImGui 없음): 0건 안내 기록을 에디터 범위 상태 저장소에 둔다. 그리기는 `EditorWidgets.cpp`(View)다.
#include "pch.h"

#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Workspace/Layout/EditorStateSubsystem.h"

namespace sw::editor
{
    namespace
    {
        struct EditorWidgetsHintStateInternal
        {
            /** @brief 0건 안내를 그린 기록입니다. 감시 값이 읽는다. 에디터 범위의 상태 저장소가 소유해 에디터마다(테스트마다) 따로 센다. */
            struct HintState
            {
                uint32 _noSearchResultHintCount{ 0 }; ///< 0건 안내를 그린 횟수(`getNoSearchResultHintCount`)
                uint32 _filteredHintFrame{ 0 };       ///< 검색어가 있는 0건 안내를 마지막으로 그린 ImGui 프레임(0 = 그린 적 없음)
            };
        };
    } // namespace

    void EditorWidgets::recordNoSearchResultHint( uint32 filteredFrame )
    {
        EditorWidgetsHintStateInternal::HintState& state = getEditorState<EditorWidgetsHintStateInternal::HintState>();
        ++state._noSearchResultHintCount;
        if ( filteredFrame != 0 )
            state._filteredHintFrame = filteredFrame;
    }

    uint32 EditorWidgets::getNoSearchResultHintCount()
    {
        return getEditorState<EditorWidgetsHintStateInternal::HintState>()._noSearchResultHintCount;
    }

    uint32 EditorWidgets::getFilteredNoResultHintFrame()
    {
        return getEditorState<EditorWidgetsHintStateInternal::HintState>()._filteredHintFrame;
    }
} // namespace sw::editor
