/**
 * impostor_math.hlsli: 팔면체 임포스터의 프레임 축 · 프레임 고르기의 스칼라 식(방향 사상 · 깊이 칸은 impostor_packing.h). 임포스터 셰이더(impostor.hlsl)와 에디터 굽기(MeshImpostorBaker)가 **같은 파일**을 컴파일한다.
 *
 * 두 언어가 함께 받는 모양만 쓴다(terrain_layer_math.hlsli 와 같은 길): 스칼라 인자, 값은 작은 구조체로 돌려주고, 내장 함수는 C++ 다리 `sw::shadermath`(ShaderInterop.h)에 있는 것만.
 * 방향은 y 가 위인 메시 공간이다. 프레임 격자 칸은 uv = 번호 / (프레임 수 - 1) 이다.
 */

#ifndef SW_ENGINE_IMPOSTORMATH_HLSLI
#define SW_ENGINE_IMPOSTORMATH_HLSLI

#include "shared/binding/binding_slots.h"
#include "shared/surface/impostor_packing.h"

SW_SHADER_SHARED_BEGIN

// 이보다 짧은 오른쪽 축은 방향이 거의 수직이라 +X 로 둔다.
static const float kImpostorVerticalAxisEpsilon = SW_IMPOSTOR_VERTICAL_AXIS_EPSILON;

/// 프레임 그림 축입니다. 오른쪽은 수평이라 (_rightX, 0, _rightZ) 다.
struct ImpostorBasis
{
    float _rightX SW_SHADER_SHARED_VALUE_INIT;
    float _rightZ SW_SHADER_SHARED_VALUE_INIT;
    float _upX    SW_SHADER_SHARED_VALUE_INIT;
    float _upY    SW_SHADER_SHARED_VALUE_INIT;
    float _upZ    SW_SHADER_SHARED_VALUE_INIT;
};

/// 시선에 가까운 세 프레임(격자 번호 x · y)과 무게입니다(무게 합 1).
struct ImpostorBlend
{
    uint _x0  SW_SHADER_SHARED_VALUE_INIT;
    uint _x1  SW_SHADER_SHARED_VALUE_INIT;
    uint _x2  SW_SHADER_SHARED_VALUE_INIT;
    uint _y0  SW_SHADER_SHARED_VALUE_INIT;
    uint _y1  SW_SHADER_SHARED_VALUE_INIT;
    uint _y2  SW_SHADER_SHARED_VALUE_INIT;
    float _w0 SW_SHADER_SHARED_VALUE_INIT;
    float _w1 SW_SHADER_SHARED_VALUE_INIT;
    float _w2 SW_SHADER_SHARED_VALUE_INIT;
};

struct ImpostorMath
{
    /// 프레임 방향(물체에서 카메라 쪽)의 그림 축. 오른쪽 = normalize( (0, 1, 0) × 방향 ) = (z, 0, -x) / 길이, 위 = 방향 × 오른쪽. 방향이 거의 수직이면 오른쪽은 +X 다.
    static ImpostorBasis makeFrameBasis( float x, float y, float z );
    /// 시선이 든 격자 칸을 (1, 0)-(0, 1) 대각선으로 나눈 삼각형의 꼭짓점 셋과 무게 중심 좌표.
    static ImpostorBlend selectFrames( float x, float y, float z, float framesPerAxis );
};

SW_SHADER_SHARED_DEFINITION ImpostorBasis ImpostorMath::makeFrameBasis( float x, float y, float z )
{
    const float horizontal = sqrt( z * z + x * x );
    const bool  bVertical  = horizontal <= kImpostorVerticalAxisEpsilon;
    const float rightX     = bVertical ? 1.0f : z / horizontal;
    const float rightZ     = bVertical ? 0.0f : -x / horizontal;
    // 위 = 방향 × 오른쪽, 오른쪽 = (rightX, 0, rightZ).
    ImpostorBasis result;
    result._rightX = rightX;
    result._rightZ = rightZ;
    result._upX    = y * rightZ;
    result._upY    = z * rightX - x * rightZ;
    result._upZ    = -y * rightX;
    return result;
}

SW_SHADER_SHARED_DEFINITION ImpostorBlend ImpostorMath::selectFrames( float x, float y, float z, float framesPerAxis )
{
    const float      last       = framesPerAxis - 1.0f;
    const ImpostorUV uv         = ImpostorPacking::encodeHemisphereOctahedral( x, y, z );
    const float      gridX      = uv._u * last;
    const float      gridY      = uv._v * last;
    const float      cellFloorX = clamp( floor( gridX ), 0.0f, last - 1.0f );
    const float      cellFloorY = clamp( floor( gridY ), 0.0f, last - 1.0f );
    const float      fractionX  = saturate( gridX - cellFloorX );
    const float      fractionY  = saturate( gridY - cellFloorY );
    const uint       cellX      = uint( cellFloorX );
    const uint       cellY      = uint( cellFloorY );
    const bool       bLow       = fractionX + fractionY <= 1.0f;
    ImpostorBlend    result;
    result._x0 = bLow ? cellX : cellX + 1u;
    result._y0 = bLow ? cellY : cellY + 1u;
    result._x1 = cellX + 1u;
    result._y1 = cellY;
    result._x2 = cellX;
    result._y2 = cellY + 1u;
    result._w0 = bLow ? 1.0f - fractionX - fractionY : fractionX + fractionY - 1.0f;
    result._w1 = bLow ? fractionX : 1.0f - fractionY;
    result._w2 = bLow ? fractionY : 1.0f - fractionX;
    return result;
}

SW_SHADER_SHARED_END

#endif // SW_ENGINE_IMPOSTORMATH_HLSLI
