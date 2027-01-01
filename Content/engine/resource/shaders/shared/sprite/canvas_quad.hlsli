/**
 * canvas_quad.hlsli — 화면 마커 투영 식(CanvasMarkerMath). CPU 투영(C++ WidgetComponent)과 GPU 투영(canvas_marker.hlsl)이 함께 쓴다. 사각형 원소의 선언은 canvas_quad.h 다.
 */

#ifndef SW_ENGINE_CANVASQUAD_HLSLI
#define SW_ENGINE_CANVASQUAD_HLSLI

#include "shared/sprite/canvas_quad.h"

SW_SHADER_SHARED_BEGIN

/** @brief 화면 마커 하나의 화면 위치 판정입니다(UI 단위, y 아래가 +). */
struct CanvasMarkerScreen
{
    float _x          SW_SHADER_SHARED_VALUE_INIT; // 화면 위치(보이지 않으면 뜻이 없다)
    float _y          SW_SHADER_SHARED_VALUE_INIT;
    float _directionX SW_SHADER_SHARED_VALUE_INIT; // 가장자리에 붙였을 때 화면 가운데에서 대상 쪽 방향
    float _directionY SW_SHADER_SHARED_VALUE_INIT;
    uint _bVisible    SW_SHADER_SHARED_VALUE_INIT;
    uint _bClamped    SW_SHADER_SHARED_VALUE_INIT;
};

/** @brief 화면 마커 투영 식. CPU 투영(`WidgetComponent::computeMarkerPlacement`)과 GPU 투영(canvas_marker.hlsl)이 함께 부른다. */
struct CanvasMarkerMath
{
    /** @brief 최대 거리(0 이하면 없음) 밖인지 봅니다. */
    static bool isTooFar( float distance, float maxDistance ) { return maxDistance > 0.0f && distance > maxDistance; }

    /** @brief 거리 배율. @p referenceDistance 가 0 이하면(거리 배율 끔) 1 입니다. */
    static float computeDistanceScale( float distance, float referenceDistance, float minScale, float maxScale )
    {
        if ( !( referenceDistance > 0.0f && distance > 0.0f ) )
            return 1.0f;
        float scale = referenceDistance / distance;
        scale       = scale < minScale ? minScale : scale;
        return scale > maxScale ? maxScale : scale;
    }

    /**
     * @brief 클립 좌표를 화면 위치로 옮기고, 화면 밖이면 @p bClampToEdge 에 따라 가장자리에 붙이거나 숨깁니다.
     * @details 가장자리는 화면 가운데에서 그 점 쪽으로 가다가 안쪽 사각형 변에 닿는 위치다. 카메라 뒤(@p clipW < @p minClipW)면 나누기 전 클립 좌표의
     *          방향을 쓴다(오른쪽 뒤면 오른쪽 변에 붙인다 — 그쪽으로 도는 것이 가깝다).
     */
    static CanvasMarkerScreen placeOnScreen( float clipX, float clipY, float clipW, float viewWidth, float viewHeight, float offsetX, float offsetY, float edgeMargin,
                                             float minClipW, bool bClampToEdge )
    {
        CanvasMarkerScreen result;
        result._directionX = 0.0f;
        result._directionY = 0.0f;
        result._bClamped   = 0u;

        const bool bBehind = clipW < minClipW;
        float      screenX = 0.0f;
        float      screenY = 0.0f;
        if ( !bBehind )
        {
            // NDC(y 위가 +) → UI 단위(y 아래가 +).
            const float invW = 1.0f / clipW;
            screenX          = ( clipX * invW * 0.5f + 0.5f ) * viewWidth;
            screenY          = ( 0.5f - clipY * invW * 0.5f ) * viewHeight;
        }
        screenX += offsetX;
        screenY += offsetY;
        const bool bOnScreen = !bBehind && 0.0f <= screenX && screenX <= viewWidth && 0.0f <= screenY && screenY <= viewHeight;
        result._x            = screenX;
        result._y            = screenY;
        result._bVisible     = bOnScreen ? 1u : 0u;
        if ( bOnScreen || !bClampToEdge )
            return result;

        const float centerX    = viewWidth * 0.5f;
        const float centerY    = viewHeight * 0.5f;
        float       directionX = bBehind ? clipX : screenX - centerX;
        float       directionY = bBehind ? -clipY : screenY - centerY;
        if ( directionX == 0.0f && directionY == 0.0f )
            directionY = 1.0f;
        const float halfWidth  = centerX - edgeMargin > 0.0f ? centerX - edgeMargin : 0.0f;
        const float halfHeight = centerY - edgeMargin > 0.0f ? centerY - edgeMargin : 0.0f;
        const float kBigReach  = 3.402823e38f;
        const float scaleX     = directionX != 0.0f ? halfWidth / ( directionX < 0.0f ? -directionX : directionX ) : kBigReach;
        const float scaleY     = directionY != 0.0f ? halfHeight / ( directionY < 0.0f ? -directionY : directionY ) : kBigReach;
        const float reach      = scaleX < scaleY ? scaleX : scaleY;
        result._x              = centerX + directionX * reach;
        result._y              = centerY + directionY * reach;
        result._directionX     = directionX;
        result._directionY     = directionY;
        result._bVisible       = 1u;
        result._bClamped       = 1u;
        return result;
    }
};

SW_SHADER_SHARED_END

#endif // SW_ENGINE_CANVASQUAD_HLSLI
