#include "pch.h"

#include "Editor/Viewport/EditorViewportProjectionUtil.h"

#include "Core/Math/MatrixMath.h"
#include "Core/Math/Ray.h"
#include "Core/Math/VectorMath.h"

#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Viewport/Model/EditorViewportProjection.h"
#include "Editor/Viewport/Model/EditorViewportRayPick.h"

#include "Engine/Rendering/Graphics/View/SceneViewQuery.h"

#include <imgui.h>

namespace sw::editor
{
    bool EditorViewportProjectionUtil::tryMakeMouseRay( const float4x4& invViewProj, const float2& canvasPosition, const float2& canvasSize, Ray& outRay )
    {
        if ( canvasSize._x <= 1.0f || canvasSize._y <= 1.0f )
            return false;

        const ImVec2  mouse               = ImGui::GetMousePos();
        const float32 u                   = ( mouse.x - canvasPosition._x ) / canvasSize._x;
        const float32 v                   = ( mouse.y - canvasPosition._y ) / canvasSize._y;
        const bool    bMouseOutsideCanvas = u < 0.0f || 1.0f < u || v < 0.0f || 1.0f < v;
        if ( bMouseOutsideCanvas )
            return false;
        return EditorViewportRayPick::tryMakeRay( invViewProj, u, v, outRay );
    }

    bool EditorViewportProjectionUtil::projectPoint( const float4x4& viewProj, const float3& worldPt, const float2& canvasPosition, const float2& canvasSize, ImVec2& outScreenPt )
    {
        float2 screen{};
        if ( EditorViewportProjection::projectPoint( viewProj, worldPt, canvasPosition, canvasSize, screen ) == false )
            return false;
        outScreenPt = ImVec2{ screen._x, screen._y };
        return true;
    }

    bool EditorViewportProjectionUtil::projectHandle( const float4x4& viewProj, const float3& center, const float3& direction, const float3& position, const float2& canvasPosition,
                                                      const float2& canvasSize, ImVec2& outScreenPt )
    {
        float2 screen{};
        if ( EditorViewportProjection::projectHandle( viewProj, center, direction, position, canvasPosition, canvasSize, EditorPx{ kMinHandlePixels }.toScreen(), screen ) == false )
            return false;
        outScreenPt = ImVec2{ screen._x, screen._y };
        return true;
    }

    bool EditorViewportProjectionUtil::projectSegment( const float4x4& viewProj, const float3& worldA, const float3& worldB, const float2& canvasPosition, const float2& canvasSize,
                                                       ImVec2& outScreenA, ImVec2& outScreenB )
    {
        float2 screenA{};
        float2 screenB{};
        if ( SceneViewQuery::projectSegment( viewProj, worldA, worldB, canvasPosition, canvasSize, screenA, screenB ) == false )
            return false;
        outScreenA = ImVec2{ screenA._x, screenA._y };
        outScreenB = ImVec2{ screenB._x, screenB._y };
        return true;
    }

    bool EditorViewportProjectionUtil::drawSegment( ImDrawList* pDrawList, const float4x4& viewProj, const float3& worldA, const float3& worldB, const float2& canvasPosition,
                                                    const float2& canvasSize, uint32 color, float32 thickness )
    {
        float2 screenA{};
        float2 screenB{};
        if ( SceneViewQuery::projectSegment( viewProj, worldA, worldB, canvasPosition, canvasSize, screenA, screenB ) == false )
            return false;
        if ( EditorViewportProjection::isSegmentOffCanvas( screenA, screenB, canvasPosition, canvasSize, thickness ) == false )
            pDrawList->AddLine( ImVec2{ screenA._x, screenA._y }, ImVec2{ screenB._x, screenB._y }, color, thickness );
        return true;
    }
} // namespace sw::editor
