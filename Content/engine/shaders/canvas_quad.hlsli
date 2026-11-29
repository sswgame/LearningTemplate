/**
 * canvas_quad.hlsli — 캔버스 사각형 원소 하나(CanvasQuad)의 정의. 그리기(canvas.hlsl)와 화면 마커 투영 컴퓨트(canvas_marker.hlsl)가 이 파일 하나를 쓴다.
 *
 * C++ 도 이 선언을 컴파일한다(`sw::shadermath::CanvasQuad`, C++ `sw::CanvasQuad` 가 물려받는다 — CanvasDrawList.h). 굽기 크기 표(shaderslot::kGPUStructSizes)는 이 sizeof 로 채운다.
 * 칸은 float4 여덟과 uint 넷(144 바이트)이다. 컴퓨트는 구조 버퍼의 같은 원소 중 맨 앞 앵커 원소의 `_rect` 만 쓴다. 두 언어 갈래는 shader_shared.hlsli 가 고른다.
 */

#ifndef SW_ENGINE_CANVASQUAD_HLSLI
#define SW_ENGINE_CANVASQUAD_HLSLI

#include "shader_shared.hlsli"

#if defined( __cplusplus )
    #include "Core/Foundation/Constants.h"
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

SW_SHADER_SHARED_END

#endif // SW_ENGINE_CANVASQUAD_HLSLI
