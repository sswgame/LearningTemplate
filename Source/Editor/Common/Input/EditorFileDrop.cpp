#include "pch.h"

#include "Editor/Common/Input/EditorFileDrop.h"

#include "Core/Log/Logger.h"

#include "Editor/Common/Workspace/Layout/EditorStateSubsystem.h"
#include "Editor/Common/Workspace/View/EditorFrameStepRegistration.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct EditorFileDropInternal
        {
            /** @brief 끌어 놓기 상태입니다(에디터 범위 상태 저장소가 소유). */
            /** @brief 놓은 것을 받는 창이 꺼낼 수 있는 프레임 끝 수입니다. 놓기는 프레임 사이(창 메시지)나 프레임 안(자체 시험 입력)에 들어오므로 다음 프레임의 그리기까지 둔다. */
            static constexpr uint32 kFramesToTake = 2;
            /** @brief 프레임 단계 순서입니다 — 패널(받는 창)을 그린 뒤, 자체 테스트 앞이다. */
            static constexpr int32 kFrameStepOrder = EditorFrameStepOrder::kPanels + 50;

            /** @brief 끌어 놓기 상태입니다(에디터 범위 상태 저장소가 소유). */
            struct State
            {
                vector<string> _listDroppedPath{};
                float2         _hoverPosition{};
                float2         _dropPosition{};
                uint32         _pendingFrameCount; ///< 놓은 뒤 지난 프레임 끝 수(`endFrame`)
                uint8          _bHovering    : 1;
                uint8          _bDropPending : 1;

                State()
                    : _listDroppedPath{}
                    , _hoverPosition{}
                    , _dropPosition{}
                    , _pendingFrameCount{ 0 }
                    , _bHovering{ SW_FALSE }
                    , _bDropPending{ SW_FALSE }
                {
                }
            };

            /** @brief UI 프레임 단계 — 패널을 다 그린 뒤 `EditorFileDrop::endFrame` 을 부른다. */
            static void runFrame() { EditorFileDrop::endFrame(); }
        };
    } // namespace

    SW_EDITOR_FRAME_STEP( FileDropExpiry, "fileDropExpiry", EditorFileDropInternal::kFrameStepOrder, &EditorFileDropInternal::runFrame );

    void EditorFileDrop::post( const WindowFileDropEvent& event )
    {
        // 창 좌표 → ImGui 화면 좌표. 여러 뷰포트를 켜면 ImGui 좌표는 바탕 화면 기준이라 주 뷰포트 자리를 더한다(끌어 놓기는 주 창만 받는다).
        const ImVec2 origin = ImGui::GetMainViewport()->Pos;
        postAtScreenPosition( event._phase, event._listPath, float2{ origin.x + static_cast<float32>( event._x ), origin.y + static_cast<float32>( event._y ) } );
    }

    void EditorFileDrop::postAtScreenPosition( WindowFileDropPhase phase, const vector<string>& listPath, const float2& screenPosition )
    {
        EditorFileDropInternal::State& state = getEditorState<EditorFileDropInternal::State>();
        switch ( phase )
        {
            case WindowFileDropPhase::Enter:
            case WindowFileDropPhase::Over:
            {
                state._bHovering     = SW_TRUE;
                state._hoverPosition = screenPosition;
                break;
            }
            case WindowFileDropPhase::Leave:
            {
                state._bHovering = SW_FALSE;
                break;
            }
            case WindowFileDropPhase::Drop:
            {
                if ( state._bDropPending != SW_FALSE )
                {
                    SW_LOG_WARNING_ID( "EditorFileDrop.UntakenDropReplaced", "A file drop was not taken by any panel (the Content Browser was closed or the drop missed it) - %# file(s) ignored",
                                       static_cast<uint64>( state._listDroppedPath.size() ) );
                }
                state._bHovering         = SW_FALSE;
                state._bDropPending      = SW_TRUE;
                state._listDroppedPath   = listPath;
                state._dropPosition      = screenPosition;
                state._pendingFrameCount = 0;
                break;
            }
        }
    }

    bool EditorFileDrop::findHover( float2& outPosition )
    {
        const EditorFileDropInternal::State& state = getEditorState<EditorFileDropInternal::State>();
        outPosition                                = state._hoverPosition;
        return state._bHovering != SW_FALSE;
    }

    bool EditorFileDrop::peekDrop( float2& outPosition )
    {
        const EditorFileDropInternal::State& state = getEditorState<EditorFileDropInternal::State>();
        outPosition                                = state._dropPosition;
        return state._bDropPending != SW_FALSE;
    }

    bool EditorFileDrop::takeDrop( vector<string>& outListPath, float2& outPosition )
    {
        EditorFileDropInternal::State& state = getEditorState<EditorFileDropInternal::State>();
        outListPath.clear();
        if ( state._bDropPending == SW_FALSE )
            return false;
        state._bDropPending = SW_FALSE;
        outListPath.swap( state._listDroppedPath );
        outPosition = state._dropPosition;
        return true;
    }

    void EditorFileDrop::endFrame()
    {
        EditorFileDropInternal::State& state = getEditorState<EditorFileDropInternal::State>();
        if ( state._bDropPending == SW_FALSE )
            return;
        ++state._pendingFrameCount;
        if ( state._pendingFrameCount < EditorFileDropInternal::kFramesToTake )
            return;
        // 받는 창이 없거나 놓은 자리가 그 창 밖이었다 — 남기면 나중에 콘텐츠 브라우저를 열 때 기억에 없는 파일을 임포트한다.
        SW_LOG_WARNING_ID( "EditorFileDrop.DropNotTaken", "놓은 파일 %#개를 받을 창이 없어 버렸습니다(콘텐츠 브라우저가 닫혔거나 그 밖에 놓았다)", static_cast<uint64>( state._listDroppedPath.size() ) );
        state._bDropPending = SW_FALSE;
        state._listDroppedPath.clear();
    }
} // namespace sw::editor
