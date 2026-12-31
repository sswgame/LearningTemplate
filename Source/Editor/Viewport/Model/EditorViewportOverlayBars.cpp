// 씬 뷰 오버레이 바의 Model 쪽(ImGui 없음) — 바가 보일 편집 상태 값을 모으고, 바가 적은 보기 모드 요청을 렌더러에 쓴다. 그리기는 `EditorViewportOverlays.cpp`(View)다.
#include "pch.h"

#include "Editor/Viewport/Model/EditorViewportOverlayBars.h"

#include "Core/Container/EnumArray.h"

#include "Dev/Tools/Client/Render/RenderShowFlags.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Base/Workspace/Undo/EditorUICommandQueueSubsystem.h"
#include "Editor/Base/Workspace/View/EditorRenderViewSubsystem.h"
#include "Editor/Base/Workspace/View/EditorViewStateSubsystem.h"
#include "Editor/Shell/GUI/Panel/EditorViewSurface.h"

#include "Engine/Rendering/Renderer/Frame/FrameRenderer.h"

namespace sw::editor
{
    void EditorViewportOverlayViewState::gather( EditorViewportOverlayViewState& outState )
    {
        const EditorViewStateSubsystem& viewState = editor::EditorSubsystem::getSubsystem<EditorViewStateSubsystem>();
        for ( uint32 slot = 0; slot < kBookmarkSlotCount; ++slot )
        {
            BookmarkRow&          row       = outState._arrBookmark[slot];
            const CameraBookmark* pBookmark = viewState.getCameraBookmark( slot );
            row._bValid                     = pBookmark != nullptr;
            // 삼항으로 string 임시값을 만들지 않는다 — 이름 칸의 저장 공간을 다시 쓴다
            if ( pBookmark != nullptr )
            {
                row._name     = pBookmark->_name;
                row._position = pBookmark->_position;
            }
            else
            {
                row._name.clear();
                row._position = float3{};
            }
        }
        // 렌더러는 호스트 서브시스템다(선택 서브시스템 칸) — 테스트 하네스처럼 렌더러가 없는 호스트에서는 비워 콤보를 막는다.
        const FrameRenderer* pRenderer = editor::EditorSubsystem::findSubsystem<FrameRenderer>();
        outState._sceneViewMode.reset();
        outState._supportedViewModeMask = 0u;
        if ( pRenderer != nullptr )
        {
            outState._sceneViewMode = pRenderer->getSceneViewMode();
            for ( uint32 modeIndex = 0; modeIndex < kEnumCount<RenderViewMode>; ++modeIndex )
            {
                if ( pRenderer->supportsViewMode( static_cast<RenderViewMode>( modeIndex ) ) )
                    outState._supportedViewModeMask |= 1u << modeIndex;
            }
        }
        outState._selectedObjectCount = static_cast<uint32>( editor::EditorFocusUtil::getMainSceneSelection().getSelectedObjectCount() );
        outState._gizmoTool           = viewState.getGizmoTool();
        const uint32 hiddenFlagMask   = RenderShowFlags::parseHiddenMask();
        outState._listShowFlag.resize( RenderShowFlags::getCount() );
        for ( uint32 flagIndex = 0; flagIndex < RenderShowFlags::getCount(); ++flagIndex )
        {
            outState._listShowFlag[flagIndex] = ShowFlagRow{ RenderShowFlags::getName( flagIndex ), ( hiddenFlagMask & ( 1u << flagIndex ) ) == 0u };
        }
    }

    void EditorViewportOverlayBars::applyGizmoToolRequest()
    {
        if ( _requestedGizmoTool.has_value() == false )
            return;
        editor::EditorSubsystem::getSubsystem<EditorViewStateSubsystem>().setGizmoTool( *_requestedGizmoTool );
        _requestedGizmoTool.reset();
    }

    void EditorViewportOverlayBars::applyViewModeRequest()
    {
        if ( _requestedViewMode.has_value() == false )
            return;
        FrameRenderer* pRenderer = editor::EditorSubsystem::findSubsystem<FrameRenderer>();
        if ( pRenderer != nullptr )
            pRenderer->setSceneViewMode( *_requestedViewMode );
        _requestedViewMode.reset();
    }

    void* EditorViewportOverlayBars::updateComparison( const float2& canvasSize )
    {
        if ( _comparisonViewMode.has_value() == false )
        {
            if ( _comparisonTargetID != 0 )
                EditorUICommandQueueSubsystem::postToEditor( EditorUICommand::makeFreePreviewTarget( _comparisonTargetID ) );
            _comparisonTargetID = 0;
            return nullptr;
        }
        if ( canvasSize._x <= 1.0f || canvasSize._y <= 1.0f )
            return nullptr;
        EditorRenderViewSubsystem& views = editor::EditorSubsystem::getSubsystem<EditorRenderViewSubsystem>();
        if ( _comparisonTargetID == 0 )
            _comparisonTargetID = views.allocatePreviewTarget();
        EditorRenderViewSubsystem::UIFrameOutput::PreviewRequest request; // 씬 키의 기본값이 활성 씬이다 — 눈은 엔진이 씬 뷰 카메라에서 받는다
        request._id       = _comparisonTargetID;
        request._viewMode = *_comparisonViewMode;
        views.submitPreviewView( request );
        return EditorViewSurface::fitPreviewTarget( _comparisonTargetID, static_cast<uint32>( canvasSize._x ), static_cast<uint32>( canvasSize._y ) );
    }
} // namespace sw::editor
