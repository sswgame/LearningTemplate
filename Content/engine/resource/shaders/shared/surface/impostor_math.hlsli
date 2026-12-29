/**
 * impostor_math.hlsli: 팔면체 임포스터의 방향 사상 · 프레임 축 · 프레임 고르기 · 깊이 칸의 스칼라 식. 임포스터 셰이더(impostor.hlsl)와 C++ MeshImpostor(굽기 · 테스트)가 **같은 파일**을 컴파일한다.
 *
 * 두 언어가 함께 받는 모양만 쓴다(terrain_layer_math.hlsli 와 같은 길): 스칼라 인자, 값은 작은 구조체로 돌려주고, 내장 함수는 C++ 다리 `sw::shadermath`(ShaderInterop.h)에 있는 것만.
 * 방향은 y 가 위인 메시 공간이다. 프레임 격자 칸은 uv = 번호 / (프레임 수 - 1) 이다.
 */

#ifndef SW_ENGINE_IMPOSTORMATH_HLSLI
#define SW_ENGINE_IMPOSTORMATH_HLSLI

#include "shared/binding/binding_slots.hlsli"
#include "shared/common/shader_shared.hlsli"

SW_SHADER_SHARED_BEGIN

// 이보다 짧은 오른쪽 축은 방향이 거의 수직이라 +X 로 둔다.
static const float kImpostorVerticalAxisEpsilon = SW_IMPOSTOR_VERTICAL_AXIS_EPSILON;

/// 팔면체 사상의 [0, 1]² 좌표입니다.
struct ImpostorUV
{
    float _u SW_SHADER_SHARED_VALUE_INIT;
    float _v SW_SHADER_SHARED_VALUE_INIT;
};

/// 방향 벡터입니다.
struct ImpostorDirection
{
    float _x SW_SHADER_SHARED_VALUE_INIT;
    float _y SW_SHADER_SHARED_VALUE_INIT;
    float _z SW_SHADER_SHARED_VALUE_INIT;
};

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
    /// 방향(y 가 위)을 위쪽 반구 팔면체 사상으로 [0, 1]² 에 편다. 아래 반구는 수평으로 누른다(나무는 아래에서 보지 않는다).
    static ImpostorUV encodeHemisphereOctahedral( float x, float y, float z );
    /// `encodeHemisphereOctahedral` 의 역(단위 벡터).
    static ImpostorDirection decodeHemisphereOctahedral( float u, float v );
    /// 프레임 방향(물체에서 카메라 쪽)의 그림 축. 오른쪽 = normalize( (0, 1, 0) × 방향 ) = (z, 0, -x) / 길이, 위 = 방향 × 오른쪽. 방향이 거의 수직이면 오른쪽은 +X 다.
    static ImpostorBasis makeFrameBasis( float x, float y, float z );
    /// 시선이 든 격자 칸을 (1, 0)-(0, 1) 대각선으로 나눈 삼각형의 꼭짓점 셋과 무게 중심 좌표.
    static ImpostorBlend selectFrames( float x, float y, float z, float framesPerAxis );
    /// 프레임 그림 면에서 카메라 쪽으로 잰 표면 높이 ÷ 반지름(+1 카메라 쪽 구 끝 ~ -1 먼 끝)을 노멀 · 깊이 아틀라스의 a 칸 값([0, 1], 0 이 카메라 쪽)으로 싣는다. 빈 텍셀은 높이 0 이다.
    static float encodeDepth( float heightOverRadius );
    /// `encodeDepth` 의 역. 굽기가 싣고 셰이더가 푼다(판의 픽셀 깊이 오프셋).
    static float decodeDepth( float encodedDepth );
};

SW_SHADER_SHARED_DEFINITION ImpostorUV ImpostorMath::encodeHemisphereOctahedral( float x, float y, float z )
{
    const float up     = max( y, 0.0f );
    const float sum    = abs( x ) + up + abs( z );
    const float planeX = sum > 0.0f ? x / sum : 0.0f;
    const float planeZ = sum > 0.0f ? z / sum : 0.0f;
    // 마름모 |x| + |z| <= 1 을 45° 돌려 정사각형 [-1, 1]² 에 편다.
    ImpostorUV result;
    result._u = ( planeX + planeZ ) * 0.5f + 0.5f;
    result._v = ( planeZ - planeX ) * 0.5f + 0.5f;
    return result;
}

SW_SHADER_SHARED_DEFINITION ImpostorDirection ImpostorMath::decodeHemisphereOctahedral( float u, float v )
{
    const float squareU = u * 2.0f - 1.0f;
    const float squareV = v * 2.0f - 1.0f;
    const float x       = ( squareU - squareV ) * 0.5f;
    const float z       = ( squareU + squareV ) * 0.5f;
    const float y       = 1.0f - abs( x ) - abs( z );
    // 유효한 [0, 1]² 에서 |x| + y + |z| = 1 이라 길이는 0 이 아니다.
    const float       inverseLength = 1.0f / sqrt( x * x + y * y + z * z );
    ImpostorDirection result;
    result._x = x * inverseLength;
    result._y = y * inverseLength;
    result._z = z * inverseLength;
    return result;
}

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
    const ImpostorUV uv         = ImpostorMath::encodeHemisphereOctahedral( x, y, z );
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

SW_SHADER_SHARED_DEFINITION float ImpostorMath::encodeDepth( float heightOverRadius )
{
    return 0.5f - heightOverRadius * 0.5f;
}

SW_SHADER_SHARED_DEFINITION float ImpostorMath::decodeDepth( float encodedDepth )
{
    return 1.0f - encodedDepth * 2.0f;
}

SW_SHADER_SHARED_END

#endif // SW_ENGINE_IMPOSTORMATH_HLSLI
