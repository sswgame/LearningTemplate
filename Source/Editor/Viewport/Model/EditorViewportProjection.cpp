#include "pch.h"

#include "Editor/Viewport/Model/EditorViewportProjection.h"

#include "Core/Math/MatrixMath.h"
#include "Core/Memory/Memory.h"

namespace sw::editor
{
    namespace
    {
        struct EditorViewportProjectionInternal
        {
            static constexpr float32 kNearW         = 0.001f; ///< 이보다 작은 클립 w 는 카메라 뒤(근평면 밖)다
            static constexpr float32 kMinAxisPixels = 0.01f;  ///< 월드 1 m 축이 화면에서 이보다 짧으면 축이 화면을 바로 본다고 본다

            /** @brief clip 좌표를 w 로 나눠 캔버스 좌표로 옮깁니다. */
            static float2 toScreen( const float4& clip, const float2& canvasPosition, const float2& canvasSize )
            {
                const float32 invW = 1.0f / clip._w;
                const float32 x    = clip._x * invW;
                const float32 y    = clip._y * invW;
                return float2{ canvasPosition._x + ( x * 0.5f + 0.5f ) * canvasSize._x, canvasPosition._y + ( 1.0f - ( y * 0.5f + 0.5f ) ) * canvasSize._y };
            }
        };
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
        const float4 clip = float4::transform( float4{ worldPt, 1.0f }, viewProj );
        if ( clip._w <= EditorViewportProjectionInternal::kNearW )
            return false;
        outScreenPt = EditorViewportProjectionInternal::toScreen( clip, canvasPosition, canvasSize );
        return true;
    }

    bool EditorViewportProjection::projectHandle( const float4x4& viewProj, const float3& center, const float3& direction, const float3& position, const float2& canvasPosition,
                                                  const float2& canvasSize, float32 minPixels, float2& outScreenPt )
    {
        if ( projectPoint( viewProj, position, canvasPosition, canvasSize, outScreenPt ) == false )
            return false;
        float2 screenCenter{};
        float2 screenAxisEnd{};
        if ( projectPoint( viewProj, center, canvasPosition, canvasSize, screenCenter ) == false || ( outScreenPt - screenCenter ).getLength() >= minPixels ||
             projectPoint( viewProj, center + direction, canvasPosition, canvasSize, screenAxisEnd ) == false )
            return true;
        const float2  screenAxis   = screenAxisEnd - screenCenter;
        const float32 screenLength = screenAxis.getLength();
        if ( screenLength <= EditorViewportProjectionInternal::kMinAxisPixels )
            return true; // 축이 화면을 바로 본다 — 밀 방향이 없다
        outScreenPt = screenCenter + screenAxis * ( minPixels / screenLength );
        return true;
    }

    bool EditorViewportProjection::isInsideCanvas( const float2& point, const float2& canvasPosition, const float2& canvasSize )
    {
        return point._x >= canvasPosition._x && point._y >= canvasPosition._y && point._x <= canvasPosition._x + canvasSize._x && point._y <= canvasPosition._y + canvasSize._y;
    }
} // namespace sw::editor
