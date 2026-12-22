/**
 * sky_atmosphere_math.hlsli: 대기 산란의 기하 · LUT 좌표 · 위상 식 한 벌. 대기 LUT 패스(sky.hlsl)와 C++ SkyAtmosphere(SkyGradient.cpp)가 **같은 파일**을 컴파일한다.
 *
 * 반직선은 늘 반지름 · 천정 코사인으로 받는다(거리 km). 행성 반지름이 6360 km 라 좌표 제곱끼리 빼면 float 자리 수를 잃는다.
 * 매질 · 적분처럼 rgb 를 다루는 부분과 LUT 읽기는 두 쪽에 남는다(C++ 는 표를 ImageSample 로, 셰이더는 텍스처로 읽는다). 그 부분도 이 함수들만 부른다.
 * 두 언어가 함께 받는 모양만 쓴다(vfx_module_math.hlsli 와 같은 길): 스칼라 · 결과 구조체만, out 인자 · 스위즐 · 벡터 연산자 없음,
 * 내장 함수는 C++ 다리 `sw::shadermath`(ShadingMath.h)에 있는 것(`sqrt` · `max` · `saturate` · `clamp` · `pow`)만.
 * 구간 수 · LUT 크기 · 매질 상수는 sky_atmosphere.hlsli 가 정본이다.
 */

#ifndef SW_ENGINE_SKYATMOSPHEREMATH_HLSLI
#define SW_ENGINE_SKYATMOSPHEREMATH_HLSLI

#include "shader_shared.hlsli"
#include "sky_atmosphere.hlsli"

#if defined( __cplusplus )
    #include "Engine/Rendering/Graphics/Lighting/ShadingMath.h"
#endif

SW_SHADER_SHARED_BEGIN

// common.hlsli 의 kPi 와 같은 값. C++ 가 읽는 이 파일은 셰이더 공용 헤더를 include 할 수 없다.
static const float kSkyAtmospherePi = 3.14159265358979323846f;
// 미 위상 분모의 하한(뒤쪽 산란이 0 으로 나뉘지 않게).
static const float kSkyMiePhaseMinBase = 1.0e-4f;

/** @brief 전달률 LUT 의 텍셀 UV 입니다(Bruneton 매개화 — 가로 μ, 세로 r). */
struct SkyTransmittanceCoord
{
    float _u;
    float _v;
};

/** @brief 전달률 LUT 텍셀 하나가 맡은 반직선(반지름 · 천정 코사인)입니다. */
struct SkyRay
{
    float _radius;
    float _cosZenith;
};

struct SkyAtmosphereMath
{
    /// 반지름 @p radius · 천정 코사인 @p cosZenith 의 반직선과 반지름 @p sphereRadius 의 구의 판별식 r²(μ² − 1) + R².
    static float computeDiscriminant( float radius, float cosZenith, float sphereRadius );
    /// 대기 끝(반지름 @p topRadius)까지의 거리.
    static float computeDistanceToTop( float radius, float cosZenith, float topRadius );
    /// 반직선이 행성(반지름 @p planetRadius)에 닿는가.
    static bool hitsGround( float radius, float cosZenith, float planetRadius );
    /// 행성까지의 거리. 닿지 않는 반직선이면 뜻이 없다(`hitsGround` 를 함께 본다).
    static float computeDistanceToGround( float radius, float cosZenith, float planetRadius );
    /// 반직선 위 거리 @p distance 인 점의 높이(km). r_t² − R² 를 바로 세어 뺄셈의 자리 수를 지킨다.
    static float computeHeightAt( float radius, float cosZenith, float distance, float planetRadius );
    /// 0..1 값을 텍셀 가운데 사이로 옮긴다(첫 · 끝 텍셀 가운데가 0 · 1 — Bruneton 2017).
    static float toSubUV( float value, float size );
    static float fromSubUV( float uv, float size );
    /// 전달률 LUT 의 UV. 행성에 닿는 방향은 받지 않는다(부르는 쪽이 가린다).
    static SkyTransmittanceCoord computeTransmittanceCoord( float planetRadius, float topRadius, float radius, float cosZenith );
    /// `computeTransmittanceCoord` 의 역 — 텍셀 UV 에서 반지름 · 천정 코사인을 낸다.
    static SkyRay computeTransmittanceRay( float planetRadius, float topRadius, float u, float v );
    /// 구간 하나를 지나며 쌓이는 빛의 한 성분 — 구간 안의 감쇠까지 적분한 꼴(Hillaire 2015, (S − S·T) / σt). 소멸이 아주 작으면 S · 길이다.
    static float integrateStep( float source, float extinction, float stepTransmit, float stepLength );
    /// 레일리 위상 3(1 + cos²) / 16π.
    static float computeRayleighPhase( float cosine );
    /// 미 위상(Cornette-Shanks, 비대칭 @p anisotropy).
    static float computeMiePhase( float cosine, float anisotropy );
    /// 그러데이션 하늘(대기가 아닌 모드)에서 지평선 색의 몫. @p elevation 은 단위 방향의 y, 극 색(천정 · 땅)은 나머지 몫이다.
    static float computeGradientHorizonWeight( float elevation, float exponent );
};

SW_SHADER_SHARED_DEFINITION float SkyAtmosphereMath::computeDiscriminant( float radius, float cosZenith, float sphereRadius )
{
    return ( sphereRadius - radius ) * ( sphereRadius + radius ) + radius * radius * cosZenith * cosZenith;
}

SW_SHADER_SHARED_DEFINITION float SkyAtmosphereMath::computeDistanceToTop( float radius, float cosZenith, float topRadius )
{
    return max( 0.0f, -radius * cosZenith + sqrt( max( SkyAtmosphereMath::computeDiscriminant( radius, cosZenith, topRadius ), 0.0f ) ) );
}

SW_SHADER_SHARED_DEFINITION bool SkyAtmosphereMath::hitsGround( float radius, float cosZenith, float planetRadius )
{
    return cosZenith < 0.0f && SkyAtmosphereMath::computeDiscriminant( radius, cosZenith, planetRadius ) >= 0.0f;
}

SW_SHADER_SHARED_DEFINITION float SkyAtmosphereMath::computeDistanceToGround( float radius, float cosZenith, float planetRadius )
{
    return max( 0.0f, -radius * cosZenith - sqrt( max( SkyAtmosphereMath::computeDiscriminant( radius, cosZenith, planetRadius ), 0.0f ) ) );
}

SW_SHADER_SHARED_DEFINITION float SkyAtmosphereMath::computeHeightAt( float radius, float cosZenith, float distance, float planetRadius )
{
    const float squaredOverPlanet = distance * distance + 2.0f * radius * cosZenith * distance + ( radius - planetRadius ) * ( radius + planetRadius );
    const float pointRadius       = sqrt( max( planetRadius * planetRadius + squaredOverPlanet, 0.0f ) );
    return squaredOverPlanet / ( pointRadius + planetRadius );
}

SW_SHADER_SHARED_DEFINITION float SkyAtmosphereMath::toSubUV( float value, float size )
{
    return 0.5f / size + value * ( 1.0f - 1.0f / size );
}

SW_SHADER_SHARED_DEFINITION float SkyAtmosphereMath::fromSubUV( float uv, float size )
{
    return ( uv - 0.5f / size ) / ( 1.0f - 1.0f / size );
}

SW_SHADER_SHARED_DEFINITION SkyTransmittanceCoord SkyAtmosphereMath::computeTransmittanceCoord( float planetRadius, float topRadius, float radius, float cosZenith )
{
    const float           topHorizonDistance = sqrt( ( topRadius - planetRadius ) * ( topRadius + planetRadius ) );
    const float           horizonDistance    = sqrt( max( ( radius - planetRadius ) * ( radius + planetRadius ), 0.0f ) );
    const float           distance           = SkyAtmosphereMath::computeDistanceToTop( radius, cosZenith, topRadius );
    const float           minimum            = topRadius - radius;
    const float           maximum            = horizonDistance + topHorizonDistance;
    const float           distanceRatio      = maximum > minimum ? ( distance - minimum ) / ( maximum - minimum ) : 0.0f;
    SkyTransmittanceCoord coord;
    coord._u = SkyAtmosphereMath::toSubUV( saturate( distanceRatio ), (float)SW_SKY_TRANSMITTANCE_LUT_WIDTH );
    coord._v = SkyAtmosphereMath::toSubUV( saturate( horizonDistance / topHorizonDistance ), (float)SW_SKY_TRANSMITTANCE_LUT_HEIGHT );
    return coord;
}

SW_SHADER_SHARED_DEFINITION SkyRay SkyAtmosphereMath::computeTransmittanceRay( float planetRadius, float topRadius, float u, float v )
{
    const float distanceRatio      = saturate( SkyAtmosphereMath::fromSubUV( u, (float)SW_SKY_TRANSMITTANCE_LUT_WIDTH ) );
    const float radiusRatio        = saturate( SkyAtmosphereMath::fromSubUV( v, (float)SW_SKY_TRANSMITTANCE_LUT_HEIGHT ) );
    const float topHorizonDistance = sqrt( ( topRadius - planetRadius ) * ( topRadius + planetRadius ) );
    const float horizonDistance    = topHorizonDistance * radiusRatio;
    const float radius             = sqrt( horizonDistance * horizonDistance + planetRadius * planetRadius );
    const float minimum            = topRadius - radius;
    const float maximum            = horizonDistance + topHorizonDistance;
    const float distance           = minimum + distanceRatio * ( maximum - minimum );
    SkyRay      ray;
    ray._radius    = radius;
    ray._cosZenith = distance <= 0.0f ? 1.0f : clamp( ( ( topRadius - radius ) * ( topRadius + radius ) - distance * distance ) / ( 2.0f * radius * distance ), -1.0f, 1.0f );
    return ray;
}

SW_SHADER_SHARED_DEFINITION float SkyAtmosphereMath::integrateStep( float source, float extinction, float stepTransmit, float stepLength )
{
    return extinction >= SW_SKY_MIN_EXTINCTION_PER_KM ? ( source - source * stepTransmit ) / extinction : source * stepLength;
}

SW_SHADER_SHARED_DEFINITION float SkyAtmosphereMath::computeRayleighPhase( float cosine )
{
    return 3.0f / ( 16.0f * kSkyAtmospherePi ) * ( 1.0f + cosine * cosine );
}

SW_SHADER_SHARED_DEFINITION float SkyAtmosphereMath::computeMiePhase( float cosine, float anisotropy )
{
    const float squaredG = anisotropy * anisotropy;
    return 3.0f / ( 8.0f * kSkyAtmospherePi ) * ( ( 1.0f - squaredG ) * ( 1.0f + cosine * cosine ) ) /
           ( ( 2.0f + squaredG ) * pow( max( 1.0f + squaredG - 2.0f * anisotropy * cosine, kSkyMiePhaseMinBase ), 1.5f ) );
}

SW_SHADER_SHARED_DEFINITION float SkyAtmosphereMath::computeGradientHorizonWeight( float elevation, float exponent )
{
    return pow( max( 1.0f - abs( clamp( elevation, -1.0f, 1.0f ) ), 0.0f ), exponent );
}

SW_SHADER_SHARED_END

#endif // SW_ENGINE_SKYATMOSPHEREMATH_HLSLI
