/**
 * foliage_common.hlsli — 식생 메시(foliage.hlsl)와 그 먼 LOD 인 임포스터(impostor.hlsl)가 함께 쓰는 표면 값과 뿌리 그늘 식.
 * 두 셰이더가 같은 값을 써야 LOD 가 바뀌는 거리에서 밝기가 맞는다.
 */

#ifndef SW_ENGINE_FOLIAGECOMMON_HLSLI
#define SW_ENGINE_FOLIAGECOMMON_HLSLI

// 잎은 거친 유전체다(PBR 칸이 없다). 보기 모드 Roughness · Metallic 에도 이 값이 보인다.
static const float kSurfaceRoughness = 1.0f;
static const float kSurfaceMetallic  = 0.0f;
// 뿌리(높이 0)의 밝기 배율. 흔들림이 다 차는 높이에서 1 이 된다. 알베도에 곱하는 선형 값이고, 감마 화면에서 맞춘 0.55 를 sRGB 로 푼 값이다(선형 0.55 는 화면에서 24% 만 어둡다).
static const float kFoliageRootShade = 0.26f;

/** @brief 뿌리 그늘입니다. @p heightFraction 은 메시 공간 높이 / 흔들림이 다 차는 높이다(0 아래 · 1 위는 자른다). */
float computeFoliageRootShade( float heightFraction )
{
    return lerp( kFoliageRootShade, 1.0f, saturate( heightFraction ) );
}

#endif
