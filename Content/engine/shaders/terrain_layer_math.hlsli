/**
 * terrain_layer_math.hlsli: 지형 레이어 자동 규칙(경사 · 고도 띠)의 스칼라 식. 지형 셰이더(terrain.hlsl · material_functions.hlsli)와 C++ TerrainLayerRule 이 **같은 파일**을 컴파일한다.
 *
 * 덮는 정도 = 세기 × 경사 띠 × 고도 띠. 띠는 [low, high] 안이 1 이고 바깥으로 페이드 폭만큼 0 까지 내려가는 사다리꼴이다(페이드를 띠 바깥에 둬 경사 [0, 40°] 의 평지가 가득이다).
 * 두 언어가 함께 받는 모양만 쓴다(sky_atmosphere_math.hlsli 와 같은 길): 스칼라 인자, 내장 함수는 C++ 다리 `sw::shadermath`(ShadingMath.h)에 있는 것만.
 */

#ifndef SW_ENGINE_TERRAINLAYERMATH_HLSLI
#define SW_ENGINE_TERRAINLAYERMATH_HLSLI

#include "binding/binding_slots.hlsli"
#include "shader_shared.hlsli"

#if defined( __cplusplus )
    #include "Engine/Rendering/Graphics/Lighting/ShadingMath.h"
#endif

SW_SHADER_SHARED_BEGIN

// 페이드 폭의 아래 한계. 0 으로 나누지 않게 하고, 이 폭은 계단과 구별되지 않는다.
static const float kTerrainRuleMinFade = SW_TERRAIN_RULE_MIN_FADE;

struct TerrainLayerMath
{
    /// 값 @p value 의 띠 [@p low, @p high] 사다리꼴(끝값 포함 1, 바깥으로 폭 @p fade 만큼 0 까지 선형).
    static float computeBand( float value, float low, float high, float fade );
    /// 단위 노멀의 y 로 수평에서 잰 경사(라디안, 0..π/2).
    static float computeSlopeRadians( float normalY );
    /// 경사 @p slopeRadians · 높이 @p altitude 에서 레이어가 덮는 정도(0..1). 세기 0 이면 0 이다.
    static float computeCoverage( float strength, float slopeRadians, float slopeMin, float slopeMax, float slopeFade, float altitude, float altitudeMin, float altitudeMax, float altitudeFade );
};

SW_SHADER_SHARED_DEFINITION float TerrainLayerMath::computeBand( float value, float low, float high, float fade )
{
    const float width = max( fade, kTerrainRuleMinFade );
    return saturate( ( value - low ) / width + 1.0f ) * saturate( ( high - value ) / width + 1.0f );
}

SW_SHADER_SHARED_DEFINITION float TerrainLayerMath::computeSlopeRadians( float normalY )
{
    return acos( clamp( normalY, -1.0f, 1.0f ) );
}

SW_SHADER_SHARED_DEFINITION float TerrainLayerMath::computeCoverage( float strength, float slopeRadians, float slopeMin, float slopeMax, float slopeFade, float altitude, float altitudeMin, float altitudeMax,
                                                                     float altitudeFade )
{
    return saturate( strength ) * TerrainLayerMath::computeBand( slopeRadians, slopeMin, slopeMax, slopeFade ) * TerrainLayerMath::computeBand( altitude, altitudeMin, altitudeMax, altitudeFade );
}

SW_SHADER_SHARED_END

#endif // SW_ENGINE_TERRAINLAYERMATH_HLSLI
