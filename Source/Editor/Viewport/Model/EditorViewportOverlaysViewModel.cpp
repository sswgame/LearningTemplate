#include "pch.h"

#include "Editor/Viewport/Model/EditorViewportOverlaysViewModel.h"

#include "Dev/Tools/Client/Render/RenderShowFlags.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Viewport/Model/SceneViewOverlayLayoutSubsystem.h"

namespace sw::editor
{
    void EditorViewportOverlaysViewModel::gather( vector<EditorOverlayBarState>& outListBar )
    {
        // 저장 파일에는 아직 등록하지 않은 바도 남는다(`loadFromFile`) — 씬 뷰 바만 넘긴다.
        // 지우고 다시 담지 않고 제자리 대입한다 — 프레임마다 두 번 불려 바마다 id 문자열을 새로 짓던 것을 없앤다(문자열 저장 공간을 다시 쓴다).
        size_t count = 0;
        for ( const EditorOverlayBarState& state : editor::EditorSubsystem::getSubsystem<SceneViewOverlayLayoutSubsystem>().getLayout()._listBar )
        {
            if ( SceneViewOverlayLayoutSubsystem::isKnownBarID( state._id ) == false )
                continue;
            if ( count < outListBar.size() )
                outListBar[count] = state;
            else
                outListBar.push_back( state );
            ++count;
        }
        outListBar.resize( count );
    }

    bool EditorViewportOverlaysViewModel::tryGetBar( string_view barID, EditorOverlayBarState& outState )
    {
        const SceneViewOverlayLayoutSubsystem* pStore = editor::EditorSubsystem::findSubsystem<SceneViewOverlayLayoutSubsystem>(); // 감시 값은 에디터 범위 없이도 불린다
        const EditorOverlayBarState*           pState = pStore != nullptr ? pStore->getLayout().findBar( barID ) : nullptr;
        if ( pState == nullptr )
            return false;
        outState = *pState;
        return true;
    }

    void EditorViewportOverlaysViewModel::resetToDefault()
    {
        editor::EditorSubsystem::getSubsystem<SceneViewOverlayLayoutSubsystem>().resetToDefault();
    }

    void EditorViewportOverlaysViewModel::setBarVisible( string_view barID, bool bVisible )
    {
        (void)editor::EditorSubsystem::getSubsystem<SceneViewOverlayLayoutSubsystem>().setBarVisible( barID, bVisible ); // View 는 모은 바의 id 만 넘긴다
    }

    void EditorViewportOverlaysViewModel::setBarCollapsed( string_view barID, bool bCollapsed )
    {
        (void)editor::EditorSubsystem::getSubsystem<SceneViewOverlayLayoutSubsystem>().setBarCollapsed( barID, bCollapsed ); // View 는 모은 바의 id 만 넘긴다
    }

    void EditorViewportOverlaysViewModel::dropBar( string_view barID, const float2& position, const float2& barSize, const float2& viewSize, float32 snapDistance )
    {
        (void)editor::EditorSubsystem::getSubsystem<SceneViewOverlayLayoutSubsystem>().dropBar( barID, position, barSize, viewSize, snapDistance ); // View 는 모은 바의 id 만 넘긴다
    }

    void EditorViewportOverlaysViewModel::setRenderFlagShown( uint32 flagIndex, bool bShown )
    {
        RenderShowFlags::setShown( flagIndex, bShown );
    }
} // namespace sw::editor
