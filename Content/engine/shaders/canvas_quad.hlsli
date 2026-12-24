/**
 * canvas_quad.hlsli — 캔버스 사각형 원소 하나(CanvasQuad)의 정의와 화면 마커 투영 식(CanvasMarkerMath). 그리기(canvas.hlsl)와 화면 마커 투영 컴퓨트(canvas_marker.hlsl)가 이 파일 하나를 쓴다.
 *
 * C++ 도 이 선언을 컴파일한다(`sw::shadermath::CanvasQuad`, C++ `sw::CanvasQuad` 가 물려받는다 — CanvasDrawList.h). 굽기 크기 표(shaderslot::kGPUStructSizes)는 이 sizeof 로 채운다.
 * 칸은 float4 여덟과 uint 넷(144 바이트)이다. 컴퓨트는 구조 버퍼의 같은 원소 중 맨 앞 앵커 원소의 `_rect` 만 쓴다. 두 언어 갈래는 shader_shared.hlsli 가 고른다.
 */

#ifndef SW_ENGINE_CANVASQUAD_HLSLI
#define SW_ENGINE_CANVASQUAD_HLSLI

#include "shader_shared.hlsli"

#if defined( __cplusplus )
    #include "Core/Base/Constants.h"
    #include "Core/Math/VectorMath.h"
#endif

SW_SHADER_SHARED_BEGIN

struct CanvasQuad
{
    float4 _rect         SW_SHADER_SHARED_VALUE_INIT; // x, y(변환 전 왼쪽 위의 화면 위치) · 너비, 높이(픽셀). 앵커 원소는 (x, y, 배율, -) — C++ CanvasAnchor
    float4 _uvRect       SW_SHADER_SHARED_VALUE_INIT; // u0, v0, u1, v1
    float4 _color        SW_SHADER_SHARED_VALUE_INIT; // 곧은 RGBA(셰이더가 프리멀티플라이한다)
    float4 _borderColor  SW_SHADER_SHARED_VALUE_INIT; // Rect: 테두리 색 · Glyph: 외곽선 색
    float4 _cornerRadius SW_SHADER_SHARED_VALUE_INIT; // 왼위 · 오위 · 오아 · 왼아(픽셀)
    float4 _clipRect     SW_SHADER_SHARED_VALUE_INIT; // 둥근 자르기 x0, y0, x1, y1(픽셀). C++ CanvasQuadFlag::kRoundedClip 일 때만 읽는다
    // 2×2 변환 — 축 X = xy · 축 Y = zw. 사각형 왼쪽 위 기준이며 회전 · 기울임 · 크기를 나타낸다
    float4 _axis   SW_SHADER_SHARED_DEFAULT( float4( 1.0f, 0.0f, 0.0f, 1.0f ) );
    float4 _params SW_SHADER_SHARED_VALUE_INIT; // Rect: x 테두리 · Glyph: x 거리 배율 · y 외곽선 · z 굵게 · Shadow: y 흐림 · w 둥근 자르기 반지름
    uint _kind     SW_SHADER_SHARED_VALUE_INIT; // C++ CanvasQuadKind
    // 일괄 텍스처 번호(0..3), 없음 = kInvalidIndex(C++ CanvasQuad::kNoTextureSlot)
    uint _textureSlot SW_SHADER_SHARED_DEFAULT( constant::invalid_index::kUint32 );
    uint _flags       SW_SHADER_SHARED_VALUE_INIT; // C++ CanvasQuadFlag
    // 화면 앵커 번호(C++ CanvasFrameData::_listAnchor), 없음 = kInvalidIndex — 앵커는 버퍼 맨 앞 원소들이고 rect 가 (x, y, 배율, -) 다(C++ CanvasAnchor)
    uint _anchor SW_SHADER_SHARED_DEFAULT( constant::invalid_index::kUint32 );
};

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
