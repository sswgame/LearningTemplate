#include "pch.h"

#include "Editor/Viewport/EditorProjectedLineRenderer.h"

#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Viewport/EditorViewportProjectionUtil.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        /** @brief 디버그 선의 굵기(픽셀)입니다. 선택 외곽선(2.0)보다 가늘어 겹쳐도 구분된다. */
        constexpr float32 kEditorProjectedLineRendererLineThickness = 1.5f;
    } // namespace

    EditorProjectedLineRenderer::EditorProjectedLineRenderer( ImDrawList* pDrawList, const float4x4& viewProjection, const float2& canvasPosition,
                                                              const float2& canvasSize )
        : _pDrawList{ pDrawList }
        , _viewProjection{ viewProjection }
        , _canvasPosition{ canvasPosition }
        , _canvasSize{ canvasSize }
        , _drawnSegmentCount{ 0 }
    {
    }

    void EditorProjectedLineRenderer::drawLine( const float3& from, const float3& to, const float4& color )
    {
        ImVec2 screenFrom;
        ImVec2 screenTo;
        if ( EditorViewportProjectionUtil::projectSegment( _viewProjection, from, to, _canvasPosition, _canvasSize, screenFrom, screenTo ) == false )
            return;
        _pDrawList->AddLine( screenFrom, screenTo, EditorColorUtil::toImU32( Color::fromFloat4( color ) ), kEditorProjectedLineRendererLineThickness );
        ++_drawnSegmentCount;
    }
} // namespace sw::editor
