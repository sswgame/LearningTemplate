/**
 * impostor_packing.h: 팔면체 임포스터의 방향 사상과 깊이 칸. 임포스터 셰이더(impostor.hlsl)와 에디터 굽기(MeshImpostorBaker)가 **같은 파일**을 컴파일한다. 프레임 축 · 고르기 식은 impostor_math.hlsli 다.
 * 방향은 y 가 위인 메시 공간이다. 프레임 격자 칸은 uv = 번호 / (프레임 수 - 1) 이다.
 */

#ifndef SW_ENGINE_IMPOSTOR_PACKING_H
#define SW_ENGINE_IMPOSTOR_PACKING_H

#include "shared/common/shader_shared.h"

SW_SHADER_SHARED_BEGIN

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

/** @brief 아틀라스에 싣는 값의 담기 · 풀기입니다 — 방향 ↔ 팔면체 좌표, 표면 높이 ↔ 깊이 칸. */
struct ImpostorPacking
{
    /// 방향(y 가 위)을 위쪽 반구 팔면체 사상으로 [0, 1]² 에 편다. 아래 반구는 수평으로 누른다(나무는 아래에서 보지 않는다).
    static ImpostorUV encodeHemisphereOctahedral( float x, float y, float z );
    /// `encodeHemisphereOctahedral` 의 역(단위 벡터).
    static ImpostorDirection decodeHemisphereOctahedral( float u, float v );
    /// 프레임 그림 면에서 카메라 쪽으로 잰 표면 높이 ÷ 반지름(+1 카메라 쪽 구 끝 ~ -1 먼 끝)을 노멀 · 깊이 아틀라스의 a 칸 값([0, 1], 0 이 카메라 쪽)으로 싣는다. 빈 텍셀은 높이 0 이다.
    static float encodeDepth( float heightOverRadius );
    /// `encodeDepth` 의 역. 굽기가 싣고 셰이더가 푼다(판의 픽셀 깊이 오프셋).
    static float decodeDepth( float encodedDepth );
};

SW_SHADER_SHARED_DEFINITION ImpostorUV ImpostorPacking::encodeHemisphereOctahedral( float x, float y, float z )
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

SW_SHADER_SHARED_DEFINITION ImpostorDirection ImpostorPacking::decodeHemisphereOctahedral( float u, float v )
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

SW_SHADER_SHARED_DEFINITION float ImpostorPacking::encodeDepth( float heightOverRadius )
{
    return 0.5f - heightOverRadius * 0.5f;
}

SW_SHADER_SHARED_DEFINITION float ImpostorPacking::decodeDepth( float encodedDepth )
{
    return 1.0f - encodedDepth * 2.0f;
}

SW_SHADER_SHARED_END

#endif // SW_ENGINE_IMPOSTOR_PACKING_H
