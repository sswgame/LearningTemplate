/**
 * reflection_filter_math.hlsli: 옥타헤드럴 하늘 · 반사 프로브를 거칠기 단계마다 거르는 GGX 중요도 표본의 식. 거르기 컴퓨트(lighting/reflection_filter.hlsl)와
 * 에디터 베이크(C++ ReflectionProbeAsset::filterRoughnessLevels)가 **같은 파일**을 컴파일한다.
 *
 * filtered importance sampling(Colbert-Krivanek, GPU Gems 3 20 장 · Karis 2013 의 N = V = R)이다. 표본마다 pdf 가 덮는 입체각과 원본 텍셀의 입체각의 비로 원본 밉을 고른다.
 */

#ifndef SW_ENGINE_REFLECTIONFILTERMATH_HLSLI
#define SW_ENGINE_REFLECTIONFILTERMATH_HLSLI

#include "shared/binding/binding_slots.hlsli"
#include "shared/common/shader_shared.hlsli"

SW_SHADER_SHARED_BEGIN

// 2^-32. 뒤집은 32 비트를 [0, 1) 로 옮긴다.
SW_SHADER_SHARED_CONSTANT float kReflectionFilterInverseTwoPow32 = 2.3283064365386963e-10f;
// 밉 치우침. 쌍선형 샘플은 밉 텍셀 둘 너비를 덮으므로 텍셀 너비가 표본 간격의 반인 밉(-1)이면 표본 사이가 메워진다. GPU Gems 3 20.4 는 큐브맵 하드웨어 필터에 +1 을 쓰지만
// 옥타헤드럴 밉에서는 거친 단계를 너무 흐린다(64 텍셀 원본 · 표본 32 · 거칠기 1/3 ~ 1 의 평균 오차: +1 은 10 ~ 35 %, -1 은 1 ~ 5 %).
SW_SHADER_SHARED_CONSTANT float kReflectionFilterLODBias = -1.0f;

struct ReflectionFilterMath
{
    /// 거칠기의 GGX 알파 제곱. 거칠기는 표면 셰이더와 같은 하한으로 자른다.
    static float computeAlphaSquared( float roughness );
    /// 32 비트를 뒤집은 수(Van der Corput). 해머슬리 점의 둘째 좌표다.
    static float computeRadicalInverse( uint bits );
    /// 고른 난수 @p unit([0, 1))이 뽑는 하프 벡터의 노멀 쪽 코사인.
    static float computeCosTheta( float alphaSquared, float unit );
    /// 하프 벡터 코사인이 @p cosTheta 인 표본이 읽을 원본 밉(소수). 원본은 한 변 @p sourceResolution 의 옥타헤드럴이다.
    static float computeSampleLOD( float cosTheta, float alphaSquared, float sampleCount, float sourceResolution );
    /// 원본 밉 사슬(밉 0 부터 이어 붙임)에서 한 변 @p mipResolution 인 밉의 첫 텍셀. 한 변이 반씩 정확히 주는 사슬의 등비 합이다.
    static uint computeMipFirstTexel( uint sourceResolution, uint mipResolution );
};

SW_SHADER_SHARED_DEFINITION float ReflectionFilterMath::computeAlphaSquared( float roughness )
{
    const float clampedRoughness = max( roughness, SW_SURFACE_MIN_ROUGHNESS );
    const float alpha            = clampedRoughness * clampedRoughness;
    return alpha * alpha;
}

SW_SHADER_SHARED_DEFINITION float ReflectionFilterMath::computeRadicalInverse( uint bits )
{
    uint reversed = ( bits << 16u ) | ( bits >> 16u );
    reversed      = ( ( reversed & 0x55555555u ) << 1u ) | ( ( reversed >> 1u ) & 0x55555555u );
    reversed      = ( ( reversed & 0x33333333u ) << 2u ) | ( ( reversed >> 2u ) & 0x33333333u );
    reversed      = ( ( reversed & 0x0F0F0F0Fu ) << 4u ) | ( ( reversed >> 4u ) & 0x0F0F0F0Fu );
    reversed      = ( ( reversed & 0x00FF00FFu ) << 8u ) | ( ( reversed >> 8u ) & 0x00FF00FFu );
    return float( reversed ) * kReflectionFilterInverseTwoPow32;
}

SW_SHADER_SHARED_DEFINITION float ReflectionFilterMath::computeCosTheta( float alphaSquared, float unit )
{
    return sqrt( ( 1.0f - unit ) / ( 1.0f + ( alphaSquared - 1.0f ) * unit ) );
}

SW_SHADER_SHARED_DEFINITION float ReflectionFilterMath::computeSampleLOD( float cosTheta, float alphaSquared, float sampleCount, float sourceResolution )
{
    // N = V 라 pdf(L) = D(H) · N·H / (4 · V·H) = D(H) / 4 이다. 원본 텍셀의 입체각은 평균(4 파이 / 텍셀 수)으로 본다.
    const float denominator      = cosTheta * cosTheta * ( alphaSquared - 1.0f ) + 1.0f;
    const float distribution     = alphaSquared / ( kPi * denominator * denominator );
    const float sampleSolidAngle = 1.0f / ( sampleCount * distribution * 0.25f );
    const float texelSolidAngle  = 4.0f * kPi / ( sourceResolution * sourceResolution );
    return max( log2( sqrt( sampleSolidAngle / texelSolidAngle ) ) + kReflectionFilterLODBias, 0.0f );
}

SW_SHADER_SHARED_DEFINITION uint ReflectionFilterMath::computeMipFirstTexel( uint sourceResolution, uint mipResolution )
{
    return ( sourceResolution * sourceResolution - mipResolution * mipResolution ) / 3u * 4u;
}

SW_SHADER_SHARED_END

#endif // SW_ENGINE_REFLECTIONFILTERMATH_HLSLI
