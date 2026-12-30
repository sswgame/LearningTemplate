/**
 * @file normal_map.hlsli
 * @brief 탄젠트 공간 노멀 맵을 월드 노멀로 옮기는 공용 함수입니다(툰 · PBR 머티리얼과 머티리얼 그래프가 함께 쓴다).
 * @details 탄젠트 틀은 탄젠트를 노멀에 다시 직교화하고 바이탄젠트를 cross( N, T ) × w 로 둔다(glTF · MikkTSpace — C++ `MeshTangentBuilder::computeTangents`). 맵은 OpenGL 방향(+Y 위, glTF 규약)이다.
 *          디테일 노멀 섞기(SurfaceFunction::blendNormalRNM)와 시차 오클루전(SurfaceFunction::computeParallaxOcclusionUV)이 같은 틀을 읽는다.
 */
#ifndef SW_NORMAL_MAP_HLSLI
#define SW_NORMAL_MAP_HLSLI

#include "binding/binding.hlsli"

/** @brief 탄젠트 틀(단위 탄젠트 · 바이탄젠트)입니다. 탄젠트가 노멀과 겹치거나 0 이면 false 다(그 자리는 노멀 맵을 읽지 않는다). */
bool computeTangentFrame( float3 normal, float4 tangent, out float3 outTangent, out float3 outBitangent )
{
    const float3 orthogonalTangent = tangent.xyz - normal * dot( normal, tangent.xyz );
    const float  tangentLength     = length( orthogonalTangent );
    outTangent                     = tangentLength < 1e-5f ? float3( 1.0f, 0.0f, 0.0f ) : orthogonalTangent / tangentLength;
    outBitangent                   = cross( normal, outTangent ) * CommonMath::computeBitangentSign( tangent.w );
    return tangentLength >= 1e-5f;
}

/**
 * @brief 노멀 맵 텍셀 @p texel 을 탄젠트 공간 노멀로 풉니다(xy 에 @p normalScale 을 곱한다 — 단위 길이가 아니다).
 * @details Z 는 XY 에서 다시 만든다 — BC5 로 압축한 노멀 맵(텍스처 임포트 규칙 Base_NormalMap)은 RG 만 있어 B 가 0 이다(-1 로 읽으면 노멀이 뒤집힌다).
 */
float3 decodeTangentNormal( float4 texel, float normalScale )
{
    float3 tangentNormal = float3( texel.xy * 2.0f - 1.0f, 0.0f );
    tangentNormal.z      = sqrt( saturate( 1.0f - dot( tangentNormal.xy, tangentNormal.xy ) ) );
    tangentNormal.xy *= normalScale;
    return tangentNormal;
}

/** @brief 탄젠트 공간 노멀을 월드 노멀로 옮깁니다. 탄젠트 틀이 없으면 @p normal 그대로입니다. */
float3 transformTangentNormal( float3 tangentNormal, float3 normal, float4 tangent )
{
    float3 unitTangent;
    float3 bitangent;
    if ( computeTangentFrame( normal, tangent, unitTangent, bitangent ) == false )
        return normal;
    return normalize( unitTangent * tangentNormal.x + bitangent * tangentNormal.y + normal * tangentNormal.z );
}

/** @brief 월드 시선 @p toView(표면 → 카메라, 단위)를 탄젠트 공간으로 옮깁니다. 탄젠트 틀이 없으면 정면(0, 0, 1)이라 시차가 0 이다. */
float3 computeTangentView( float3 toView, float3 normal, float4 tangent )
{
    float3     unitTangent;
    float3     bitangent;
    const bool bFrame = computeTangentFrame( normal, tangent, unitTangent, bitangent );
    return bFrame ? float3( dot( toView, unitTangent ), dot( toView, bitangent ), dot( toView, normal ) ) : float3( 0.0f, 0.0f, 1.0f );
}

/** @brief 노멀 맵을 적용한 월드 노멀입니다. 맵이 없으면 @p normal 그대로입니다. */
float3 applyNormalMap( uint normalMap, float normalScale, float2 uv, float3 normal, float4 tangent )
{
    if ( normalMap == kInvalidIndex )
        return normal;
    return transformTangentNormal( decodeTangentNormal( MaterialTexture::sampleIndex( normalMap, uv ), normalScale ), normal, tangent );
}

#endif
