#include "pch.h"

#include "Editor/Viewport/EditorPreviewGizmo.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/Ray.h"

#include "Editor/Shell/GUI/Panel/EditorPreviewPanel.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Viewport/EditorViewportProjectionUtil.h"
#include "Editor/Viewport/Model/EditorViewportProjection.h"

#include "Engine/Platform/Input/RawInputEvent.h"
#include "Engine/UI/WidgetTree/WidgetGeometry.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        constexpr int32 kPreviewGizmoMatrixSize = 16; ///< ImGuizmo 가 받는 4×4 행렬의 실수 수
    } // namespace

    EditorPreviewGizmo::EditorPreviewGizmo()
        : _gizmo{}
        , _edit{}
        , _state{}
        , _overlayBars{}
    {
    }

    EditorPreviewGizmo::~EditorPreviewGizmo() = default;

    void EditorPreviewGizmo::draw( EditorPreviewPanel& panel )
    {
        const EditorPreviewViewport& viewport  = panel.getPreviewViewport();
        const float2&                imageSize = viewport.getImageSize();
        if ( imageSize._x <= 1.0f || EditorGizmoViewModel::gatherPreview( panel.getPreviewSelection(), viewport.getScene(), _state ) == false )
            return;

        float4x4 view{};
        float4x4 projection{};
        float3   eye{};
        viewport.computeViewAndProjection( imageSize._x / MathUtil::max( 1.0f, imageSize._y ), view, projection, eye );
        float32 arrView[kPreviewGizmoMatrixSize];
        float32 arrProj[kPreviewGizmoMatrixSize];
        EditorViewportProjection::storeGizmoMatrix( arrView, view );
        EditorViewportProjection::storeGizmoMatrix( arrProj, projection );
        _gizmo.draw( _state, arrView, arrProj, viewport.getImagePosition(), imageSize, _overlayBars, nullptr ); // 미리보기 창은 여럿이라 마크 이름이 겹친다 — 가운데 마크는 씬 뷰만
        _edit.apply( panel.getPreviewSelection(), _gizmo.getCommands() );                                       // 되돌리기는 창의 스택에 남는다

        // 클릭 피킹 — 왼쪽 끌기는 오빗이라 끌지 않고 놓은 클릭만 집는다. 기즈모 위의 클릭은 기즈모의 것이다.
        const EditorPointerState pointer        = EditorInputGUI::getPointerState();
        const float2&            imagePosition  = viewport.getImagePosition();
        const float2&            mouse          = pointer._position;
        const bool               bInsideImage   = UIRect::makeFromPositionSize( imagePosition, imageSize ).contains( mouse );
        const bool               bClickToPick   = pointer.wasClickedWithoutDrag( EditorMouseButton::Left ) && hasMouse() == false; // 끌었으면 오빗이었다(입력 맵의 끌기 문턱)
        const bool               bPickThisClick = bClickToPick && bInsideImage && ImGui::IsWindowHovered( ImGuiHoveredFlags_RootAndChildWindows );
        if ( bPickThisClick == false )
            return;
        const float4x4 invViewProj = ( view * projection ).inverse();
        Ray            ray{};
        if ( EditorViewportProjectionUtil::tryMakeMouseRay( invViewProj, imagePosition, imageSize, ray ) )
            EditorGizmoViewModel::pickIntoPreviewSelection( panel.getPreviewSelection(), ray, SelectionModeInfo::fromModifiers( pointer._modifierMask ) ); // 빈 곳이면 비운다 — 결과는 선택에 남는다
    }
} // namespace sw::editor
