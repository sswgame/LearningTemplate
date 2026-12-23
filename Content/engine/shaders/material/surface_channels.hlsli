// shader-syntax-check: not-standalone — 머티리얼 셰이더가 material_shader.hlsli 뒤에 include 하는 조각이다
/**
 * surface_channels.hlsli — 표면 상태 채널(`CharacterSurfaceState`)을 그리는 셰이더(surface_lit · appearance_lit)가 함께 쓰는 값과 식.
 *
 * 마스크 `_surfaceMask<n>` 은 채널 표(`default.surfacechannels.xml`)의 maskSlot 을 4 개씩 RGBA 로 묶은 텍스처다:
 * 0 = 흙 · 피 · 상처 · 찢김, 1 = 눈물 · 침 · 마른 소금. 마스크를 올리지 않은 인스턴스는 흰색으로 읽히므로 채널 스칼라가 0 이면 효과가 없게 문을 건다.
 */

#ifndef SW_ENGINE_SURFACECHANNELS_HLSLI
#define SW_ENGINE_SURFACECHANNELS_HLSLI

// 젖음 · 흙 · 눈의 값은 환경 · 지형 셰이더와 한 벌이다(SurfaceFunction · kDirtColor · kDirtRoughness)
#include "material/material_functions.hlsli"

static const float3 kBloodColor     = float3( 0.30f, 0.01f, 0.01f );
static const float  kBloodRoughness = 0.25f;
static const float3 kWoundColor     = float3( 0.18f, 0.02f, 0.04f );
static const float  kWoundRoughness = 0.45f;

struct SurfaceChannelFunction
{
    static float computeCoverage( float channelValue, float maskValue );
    static void  applyStains( inout float3 inoutAlbedo, inout float inoutRoughness, float dirt, float blood, float wound );
};

/** @brief 마스크 채널의 덮임 — 스칼라가 0 이면 0, 아니면 마스크 값이다. */
static float SurfaceChannelFunction::computeCoverage( float channelValue, float maskValue )
{
    return ( channelValue > 0.0f ) ? saturate( maskValue ) : 0.0f;
}

/** @brief 흙 · 피 · 상처 덮개 — 나중 것이 위에 덮인다. */
static void SurfaceChannelFunction::applyStains( inout float3 inoutAlbedo, inout float inoutRoughness, float dirt, float blood, float wound )
{
    inoutAlbedo    = lerp( inoutAlbedo, kDirtColor, dirt );
    inoutRoughness = lerp( inoutRoughness, kDirtRoughness, dirt );
    inoutAlbedo    = lerp( inoutAlbedo, kBloodColor, blood );
    inoutRoughness = lerp( inoutRoughness, kBloodRoughness, blood );
    inoutAlbedo    = lerp( inoutAlbedo, kWoundColor, wound );
    inoutRoughness = lerp( inoutRoughness, kWoundRoughness, wound );
}

#endif // SW_ENGINE_SURFACECHANNELS_HLSLI
