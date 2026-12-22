/**
 * fog_height_math.hlsli: 높이 지수 안개의 스칼라 식. 안개 셰이더(fog_common.hlsli 의 FogMath)와 C++ FogSettings 가 **같은 파일**을 컴파일한다.
 *
 * 밀도(h) = 밀도 · exp( -높이 감쇠 · ( h - 기준 높이 ) ), 시선 위 광학 두께 = 밀도의 선적분(시작 거리 안쪽은 뺀다), 방향광 산란 가중치 = pow( saturate( cos ), 지수 ).
 * 두 언어가 함께 받는 모양만 쓴다(sky_atmosphere_math.hlsli 와 같은 길): 스칼라 인자, 내장 함수는 C++ 다리 `sw::shadermath`(ShadingMath.h)에 있는 것만.
 */

#ifndef SW_ENGINE_FOGHEIGHTMATH_HLSLI
#define SW_ENGINE_FOGHEIGHTMATH_HLSLI

#include "binding/binding_slots.hlsli"
#include "shader_shared.hlsli"

#if defined( __cplusplus )
    #include "Engine/Rendering/Graphics/Lighting/ShadingMath.h"
#endif

SW_SHADER_SHARED_BEGIN

// exp 의 인자 상한. 기준 높이보다 아주 아래의 점이 넘치지 않게 한다.
static const float kFogMaxExponent = SW_FOG_MAX_EXPONENT;
// 이보다 작은 지수는 (1 - exp(-x)) / x 를 테일러 두 항으로 쓴다.
static const float kFogSmallExponent = SW_FOG_SMALL_EXPONENT;
// 나눗셈 보호.
static const float kFogTinyRate = 1.0e-8f;

struct FogHeightMath
{
    /// 월드 높이 @p height 의 안개 밀도(1/m).
    static float computeDensityAt( float density, float heightFalloff, float baseHeight, float height );
    /// 시선(원점 높이 @p originY, 단위 방향의 y @p directionY) 구간 [@p startDistance, @p endDistance] 위 광학 두께. early-return 이 없다(GL 드라이버가 그 꼴을 잘못 컴파일한 적이 있다).
    static float computeOpticalDepth( float density, float heightFalloff, float baseHeight, float originY, float directionY, float startDistance, float endDistance );
    /// 방향광 산란 항의 가중치. @p cosine 은 시선 방향과 해 쪽 방향의 내적이다.
    static float computeInscatterWeight( float cosine, float exponent );
};

SW_SHADER_SHARED_DEFINITION float FogHeightMath::computeDensityAt( float density, float heightFalloff, float baseHeight, float height )
{
    return density * exp( min( -heightFalloff * ( height - baseHeight ), kFogMaxExponent ) );
}

SW_SHADER_SHARED_DEFINITION float FogHeightMath::computeOpticalDepth( float density, float heightFalloff, float baseHeight, float originY, float directionY, float startDistance, float endDistance )
{
    const float clearedLength = max( endDistance - startDistance, 0.0f );
    const float baseDensity   = FogHeightMath::computeDensityAt( density, heightFalloff, baseHeight, originY + directionY * startDistance );
    const float rate          = heightFalloff * directionY;
    const float exponent      = rate * clearedLength;
    const float divisor       = abs( rate ) > kFogTinyRate ? rate : kFogTinyRate;
    const float integral      = abs( exponent ) < kFogSmallExponent ? clearedLength * ( 1.0f - 0.5f * exponent ) : ( 1.0f - exp( -max( exponent, -kFogMaxExponent ) ) ) / divisor;
    return max( baseDensity * integral, 0.0f );
}

SW_SHADER_SHARED_DEFINITION float FogHeightMath::computeInscatterWeight( float cosine, float exponent )
{
    return pow( saturate( cosine ), exponent );
}

SW_SHADER_SHARED_END

#endif // SW_ENGINE_FOGHEIGHTMATH_HLSLI
