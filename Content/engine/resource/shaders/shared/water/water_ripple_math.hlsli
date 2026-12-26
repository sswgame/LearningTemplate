/**
 * water_ripple_math.hlsli: 물 잔물결 층(항적 · 물거품)의 스칼라 식. 시뮬레이션 컴퓨트(water/water_ripple_simulate.hlsl)와 C++ WaterRippleRenderer · 단위 테스트가 **같은 파일**을 컴파일한다.
 *
 * 높이장은 2 차원 파동 방정식을 높이(m)와 속도(m/s)로 푸는 양해법 한 걸음이다: 속도 = ( 속도 + c² / 걸음·( 이웃 넷의 합 - 4·높이 ) )·유지 비율, 높이 = ( 높이 + 속도·걸음 )·유지 비율.
 * c² 는 ( 파속 · 걸음 / 텍셀 )² 이고 격자가 터지지 않게 kWaterRippleMaxPropagation 으로 자른다(2 차원 CFL 한계 0.5 아래). 원천(배 · 헤엄치는 몸)은 반지름 안의 물을 눌러 내리고 거품을 남긴다.
 * 상태를 지난 높이로 두면 누른 만큼이 걸음마다 속도로 더해져 걸음이 짧을수록 물이 깊게 패인다. 그래서 속도를 따로 들고, 누르기는 되올라오는 속도만 없앤다(pressVelocity).
 * 두 언어가 함께 받는 모양만 쓴다(fog_height_math.hlsli 와 같은 길): 스칼라 인자, 내장 함수는 C++ 다리 `sw::shadermath`(ShaderInterop.h)에 있는 것만.
 */

#ifndef SW_ENGINE_WATERRIPPLEMATH_HLSLI
#define SW_ENGINE_WATERRIPPLEMATH_HLSLI

#include "shared/common/shader_shared.hlsli"

// 격자 한 변의 텍셀 수(상태 버퍼 · 출력 텍스처). 컴퓨트의 스레드 그룹(8 x 8)의 배수다.
#define SW_WATER_RIPPLE_SIZE 256u
// 한 걸음에 받는 원천의 상한(원천 버퍼는 원천마다 원소 둘).
#define SW_WATER_RIPPLE_SOURCE_CAPACITY 16u

SW_SHADER_SHARED_BEGIN

// 전파 계수 c² 의 상한 — 2 차원 양해법은 0.5 에서 터진다.
static const float kWaterRippleMaxPropagation = 0.45f;
// 창 가장자리에서 높이를 0 으로 줄이는 폭(텍셀). 파가 가장자리에서 되튀지 않고 사라진다.
static const float kWaterRippleEdgeTexels = 12.0f;
// 가장자리 감쇠(computeEdgeFade)가 한 번 곱해지는 걸음의 기준(1/s). 셰이더가 걸음 길이에 맞춰 pow( 감쇠, 걸음 · 이 값 ) 으로 곱한다.
static const float kWaterRippleEdgeReferenceRate = 60.0f;

struct WaterRippleMath
{
    /// 전파 계수 c² = ( 파속 · 걸음 / 텍셀 )², 상한으로 자른다.
    static float computePropagation( float waveSpeed, float deltaTime, float texelSize );
    /// 파동 방정식 한 걸음 뒤의 수직 속도(m/s). @p neighborSum 은 이웃 넷의 지금 높이 합, @p keep 은 걸음마다 남는 비율(감쇠).
    static float stepVelocity( float velocity, float height, float neighborSum, float propagation, float deltaTime, float keep );
    /// 새 속도 @p velocity 로 한 걸음 간 높이(m).
    static float stepHeight( float height, float velocity, float deltaTime, float keep );
    /// 원천 중심에서 @p distance 떨어진 자리의 세기(1 중심 → 0 반지름). 가장자리 기울기가 0 이라 눌린 테두리에 모서리가 서지 않는다.
    static float computeFalloff( float distance, float radius );
    /// 원천이 누른 높이 — 원천 아래의 물을 @p depth × @p falloff 만큼 아래로 당긴다(이미 더 낮으면 그대로).
    static float pressHeight( float height, float depth, float falloff );
    /// @p height 를 @p pressedHeight 로 누른 자리의 속도 — 눌린 물은 되올라오지 못한다. 누르지 않은 자리는 그대로다.
    static float pressVelocity( float velocity, float height, float pressedHeight );
    /// 텍셀 (@p texelX, @p texelZ) 의 가장자리 감쇠(1 안쪽 → 0 가장자리). @p size 는 격자 한 변.
    static float computeEdgeFade( float texelX, float texelZ, float size );
};

SW_SHADER_SHARED_DEFINITION float WaterRippleMath::computePropagation( float waveSpeed, float deltaTime, float texelSize )
{
    const float ratio = waveSpeed * deltaTime / max( texelSize, 1.0e-4f );
    return min( ratio * ratio, kWaterRippleMaxPropagation );
}

SW_SHADER_SHARED_DEFINITION float WaterRippleMath::stepVelocity( float velocity, float height, float neighborSum, float propagation, float deltaTime, float keep )
{
    return ( velocity + propagation / max( deltaTime, 1.0e-6f ) * ( neighborSum - 4.0f * height ) ) * keep;
}

SW_SHADER_SHARED_DEFINITION float WaterRippleMath::stepHeight( float height, float velocity, float deltaTime, float keep )
{
    return ( height + velocity * deltaTime ) * keep;
}

SW_SHADER_SHARED_DEFINITION float WaterRippleMath::computeFalloff( float distance, float radius )
{
    const float ratio = saturate( 1.0f - distance / max( radius, 1.0e-4f ) );
    return ratio * ratio * ( 3.0f - 2.0f * ratio );
}

SW_SHADER_SHARED_DEFINITION float WaterRippleMath::pressHeight( float height, float depth, float falloff )
{
    return min( height, -depth * falloff );
}

SW_SHADER_SHARED_DEFINITION float WaterRippleMath::pressVelocity( float velocity, float height, float pressedHeight )
{
    return pressedHeight < height ? min( velocity, 0.0f ) : velocity;
}

SW_SHADER_SHARED_DEFINITION float WaterRippleMath::computeEdgeFade( float texelX, float texelZ, float size )
{
    const float edgeX = min( texelX + 0.5f, size - texelX - 0.5f );
    const float edgeZ = min( texelZ + 0.5f, size - texelZ - 0.5f );
    return saturate( min( edgeX, edgeZ ) / kWaterRippleEdgeTexels );
}

SW_SHADER_SHARED_END

#endif // SW_ENGINE_WATERRIPPLEMATH_HLSLI
