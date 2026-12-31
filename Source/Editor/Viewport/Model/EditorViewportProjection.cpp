#include "pch.h"

#include "Editor/Viewport/Model/EditorViewportProjection.h"

#include "Core/Math/MatrixMath.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/View/SceneViewQuery.h"

namespace sw::editor
{
    namespace
    {
        constexpr float32 kMinAxisPixels = 0.01f; ///< 월드 1 m 축이 화면에서 이보다 짧으면 축이 화면을 바로 본다고 본다
    } // namespace

    // ImGuizmo 배열 float[16] 과 엔진 행렬은 메모리 모양이 같다(헤더의 storeGizmoMatrix 설명).
    static_assert( sizeof( float4x4 ) == sizeof( float32[4][4] ), "float4x4 must be 16 packed floats" );

    void EditorViewportProjection::storeGizmoMatrix( float32* pOutMatrix, const float4x4& matrix )
    {
        Memory::copy( pOutMatrix, &matrix, sizeof( float4x4 ) );
    }

    void EditorViewportProjection::loadGizmoMatrix( float4x4& outMatrix, const float32* pMatrix )
    {
        Memory::copy( &outMatrix, pMatrix, sizeof( float4x4 ) );
    }

    void EditorViewportProjection::loadViewProjection( const float32* pView, const float32* pProj, float4x4& outViewProjection )
    {
        float4x4 viewMat{};
        float4x4 projMat{};
        loadGizmoMatrix( viewMat, pView );
        loadGizmoMatrix( projMat, pProj );
        outViewProjection = viewMat * projMat;
    }

    bool EditorViewportProjection::projectPoint( const float4x4& viewProj, const float3& worldPt, const float2& canvasPosition, const float2& canvasSize, float2& outScreenPt )
    {
        return SceneViewQuery::projectWorldToScreen( viewProj, worldPt, canvasPosition, canvasSize, outScreenPt );
    }

    bool EditorViewportProjection::projectHandle( const float4x4& viewProj, const float3& center, const float3& direction, const float3& position, const float2& canvasPosition,
                                                  const float2& canvasSize, float32 minPixels, float2& outScreenPt )
    {
        if ( projectPoint( viewProj, position, canvasPosition, canvasSize, outScreenPt ) == false )
            return false;
        float2 screenCenter{};
        float2 screenAxisEnd{};
        if ( projectPoint( viewProj, center, canvasPosition, canvasSize, screenCenter ) == false )
            return true;
        const bool bFarEnough = ( outScreenPt - screenCenter ).getLength() >= minPixels;
        if ( bFarEnough || projectPoint( viewProj, center + direction, canvasPosition, canvasSize, screenAxisEnd ) == false )
            return true;
        const float2  screenAxis   = screenAxisEnd - screenCenter;
        const float32 screenLength = screenAxis.getLength();
        if ( screenLength <= kMinAxisPixels )
            return true; // 축이 화면을 바로 본다 — 밀 방향이 없다
        outScreenPt = screenCenter + screenAxis * ( minPixels / screenLength );
        return true;
    }

    bool EditorViewportProjection::isInsideCanvas( const float2& point, const float2& canvasPosition, const float2& canvasSize )
    {
        return point._x >= canvasPosition._x && point._y >= canvasPosition._y && point._x <= canvasPosition._x + canvasSize._x && point._y <= canvasPosition._y + canvasSize._y;
    }

    bool EditorViewportProjection::isSegmentOffCanvas( const float2& screenA, const float2& screenB, const float2& canvasPosition, const float2& canvasSize, float32 thickness )
    {
        const float2 canvasMin{ canvasPosition._x - thickness, canvasPosition._y - thickness };
        const float2 canvasMax{ canvasPosition._x + canvasSize._x + thickness, canvasPosition._y + canvasSize._y + thickness };
        const bool   bOffX = ( screenA._x < canvasMin._x && screenB._x < canvasMin._x ) || ( screenA._x > canvasMax._x && screenB._x > canvasMax._x );
        const bool   bOffY = ( screenA._y < canvasMin._y && screenB._y < canvasMin._y ) || ( screenA._y > canvasMax._y && screenB._y > canvasMax._y );
        return bOffX || bOffY;
    }
} // namespace sw::editor
