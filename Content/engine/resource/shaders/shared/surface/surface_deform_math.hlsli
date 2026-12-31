/**
 * surface_deform_math.hlsli: 표면 변형 층(발자국 · 바퀴 자국 · 젖은 자국 · 수면 물결)의 스칼라 식. 시뮬레이션 컴퓨트(surface/surface_deform_simulate.hlsl)와 C++ SurfaceDeformLayer · 단위 테스트가 **같은 파일**을 컴파일한다.
 *
 * 칸 하나는 (높이 m, 메워지는 속도 m/s, 젖음 0..1, 마르는 속도 1/s)이다. 도장이 꺼뜨리는 칸은 더 깊은 쪽, 솟는 칸은 꺼지지 않은 칸에서만 더 높은 쪽을 남긴다(발자국 위의 다른 발자국 테두리가 자국을 메우지 않는다).
 * 물결은 점성을 둔 2 차원 파동 방정식의 양해법 한 걸음이다(Lengyel, Mathematics for 3D Game Programming and Computer Graphics 3 판 15.1 절):
 *   다음 = (4 - 8e) / (μt + 2) × 이번 + (μt - 2) / (μt + 2) × 지난 + 2e / (μt + 2) × 이웃 넷의 합, e = (c t / d)² (c 속도 · t 걸음 · d 칸 크기 · μ 잦아듦). e 가 1/2 를 넘으면 발산한다.
 *   누르는 모양은 가운데가 꺼지고 둘레가 그만큼 솟아 부피가 0 이다 — 한쪽으로만 누르면 남는 부피가 파도가 아니라 확산으로 퍼져 수면이 오래 꺼진 채 남는다.
 * 텍스처 인코딩(RGBA8)은 surface/surface_deform_layer.hlsli 머리말에 있다.
 * 두 언어가 함께 받는 모양만 쓴다(water_ripple_math.hlsli 와 같은 길): 스칼라 인자, 내장 함수는 C++ 다리 `sw::shadermath`(ShaderInterop.h)에 있는 것만.
 */

#ifndef SW_ENGINE_SURFACEDEFORMMATH_HLSLI
#define SW_ENGINE_SURFACEDEFORMMATH_HLSLI

#include "shared/common/shader_shared.hlsli"

// 타일 한 변의 칸 수. 컴퓨트의 스레드 그룹(8 x 8)의 배수다.
#define SW_SURFACE_TILE_SIZE 32u
// 상태 버퍼에서 칸 하나가 차지하는 float 수(높이 · 메워지는 속도 · 젖음 · 마르는 속도).
#define SW_SURFACE_TEXEL_FLOATS 4u
// 작업 버퍼(float4)에서 타일 하나 · 자국 하나가 차지하는 원소 수.
#define SW_SURFACE_JOB_TILE_ELEMENTS 2u
#define SW_SURFACE_JOB_MARK_ELEMENTS 4u

// 자국의 모양. 앞 셋은 C++ SurfaceStampShape 와 같은 번호다(SurfaceDeformLayer.cpp 의 static_assert).
#define SW_SURFACE_MARK_PRINT  0u
#define SW_SURFACE_MARK_TRAIL  1u
#define SW_SURFACE_MARK_FUNNEL 2u
#define SW_SURFACE_MARK_WET    3u

// 디스패치 하나가 하는 일(SurfaceDeformRootConstants::_mode).
#define SW_SURFACE_DEFORM_MODE_RIPPLE_PREPARE 0u // 옮긴 창 밖 · 가장자리의 물결을 지우고 이번에 받은 물결을 누른다
#define SW_SURFACE_DEFORM_MODE_RIPPLE_STEP    1u // 물결 한 걸음
#define SW_SURFACE_DEFORM_MODE_TILES          2u // 타일마다 메우기 · 도장 · 젖은 자국을 풀고 텍스처에 쓴다

SW_SHADER_SHARED_BEGIN

// 바닥이 평평한 안쪽의 비율 — 이 반경 비율까지는 가장 깊고, 바깥 가장자리까지 부드럽게 올라온다(발바닥 · 바퀴 자국의 평평한 바닥).
SW_SHADER_SHARED_CONSTANT float kSurfaceMarkFlatBottomRatio = 0.55f;
// 깔때기 홈이 바깥으로 갈수록 감기는 정도(라디안) — 홈이 곧은 바큇살이 아니라 나선이 된다.
SW_SHADER_SHARED_CONSTANT float kSurfaceMarkFunnelTwist = 6.0f;
// 깔때기 홈의 깊이 비율 — 홈 사이 둔덕은 이만큼 덜 꺼진다.
SW_SHADER_SHARED_CONSTANT float kSurfaceMarkFunnelGrooveShare = 0.3f;
// 젖은 자국이 가장자리에서 옅어지는 폭(타원 안쪽 비율).
SW_SHADER_SHARED_CONSTANT float kSurfaceWetPrintFadeRatio = 0.3f;
// 창 가장자리에서 물결을 줄이는 폭(칸). 가장자리에서 되튀는 고리를 약하게 한다.
SW_SHADER_SHARED_CONSTANT float kSurfaceRippleEdgeCells = 8.0f;
// 걸음마다 전파 계수 e 의 상한 — 1/2 에서 발산하므로 여유를 둔다.
SW_SHADER_SHARED_CONSTANT float kSurfaceRippleMaxPropagation = 0.45f;
// 고정 시간 하나를 나누는 걸음 수의 상한. 이보다 많이 나눠야 하는 속도는 풀지 않는다(computeRippleStepCount 가 상한 + 1 을 돌려준다).
SW_SHADER_SHARED_CONSTANT float kSurfaceRippleMaxStepCount = 8.0f;
// 이보다 낮은 물결(m)은 0 으로 본다.
SW_SHADER_SHARED_CONSTANT float kSurfaceRippleFlushHeight = 1.0e-6f;

struct SurfaceDeformMath
{
    /// @p seconds 동안 @p fillSpeed(m/s)로 0 을 향해 메운 높이.
    static float recoverHeight( float height, float fillSpeed, float seconds );
    /// @p seconds 동안 @p drySpeed(1/s)로 마른 젖음.
    static float dryWetness( float wetness, float drySpeed, float seconds );
    /// 도장 높이 @p marked 가 칸의 높이 @p current 를 대신하는지(더 깊은 꺼짐, 또는 꺼지지 않은 칸의 더 높은 솟음).
    static bool isHeightReplaced( float current, float marked );
    /// 정규 반경 @p radius01(0 중심 → 1 가장자리)의 꺼짐 비율(0..1).
    static float computeBowl( float radius01 );
    /// 가장자리 바깥 @p outside(m)의 테두리 높이 — 폭 안에서 0 → 높이 → 0 으로 솟는다.
    static float computeRim( float outside, float rimHeight, float rimWidth );
    static float computePrintHeight( float right, float forward, float sizeX, float sizeY, float depth, float rimHeight, float rimWidth );
    static float computeTrailHeight( float right, float forward, float sizeX, float sizeY, float depth, float rimHeight, float rimWidth );
    static float computeFunnelHeight( float right, float forward, float sizeX, float depth, float rimHeight, float rimWidth, float armCount, float phase );
    /// 도장 @p shape(SW_SURFACE_MARK_PRINT · TRAIL · FUNNEL)의 중심 기준 자리(@p right 오른쪽 · @p forward 앞, m)의 높이(m, 음수 = 꺼짐). 도장 밖은 0. Trail 의 @p sizeY 는 이번에 찍은 길이다.
    static float computeMarkHeight( uint shape, float right, float forward, float sizeX, float sizeY, float depth, float rimHeight, float rimWidth, float armCount, float phase );
    /// 타원(너비 @p sizeX × 길이 @p sizeY) 젖은 자국의 젖음. 가운데가 @p strength 이고 가장자리로 갈수록 옅다.
    static float computeWetPrint( float right, float forward, float sizeX, float sizeY, float strength );

    /// 속도 @p speed(m/s)의 물결을 칸 @p texelSize(m)에서 @p tickSeconds 마다 몇 걸음으로 나눠 풀지. 0 은 물결 끔, kSurfaceRippleMaxStepCount 를 넘으면 풀 수 없다.
    static float computeRippleStepCount( float texelSize, float speed, float tickSeconds );
    static float computeRippleNeighborScale( float texelSize, float speed, float damping, float stepSeconds );
    static float computeRipplePreviousScale( float damping, float stepSeconds );
    static float computeRippleKeepScale( float neighborScale, float damping, float stepSeconds );
    /// 물결 한 걸음 뒤의 높이. @p edge 는 창 가장자리까지의 칸 수(가장자리 줄은 0)다.
    static float stepRipple( float current, float previous, float neighborSum, float keepScale, float previousScale, float neighborScale, float edge );
    /// 누른 자리 중심에서 (@p offsetX, @p offsetZ) 떨어진 칸의 눌린 깊이(음수 = 솟음). 거리와 @p radius 는 같은 단위다.
    static float computeRippleDent( float offsetX, float offsetZ, float radius, float depth );

    /// 0..1 값을 8 비트 단계에 맞춘다 — 백엔드마다 다른 반올림이 텍스처에 남지 않는다.
    static float quantize( float value );
    static float encodeSink( float height, float depthRange );
    static float encodeRise( float height, float depthRange );
    static float encodeWetness( float wetness );
    static float encodeRipple( float ripple, float depthRange );
};

SW_SHADER_SHARED_DEFINITION float SurfaceDeformMath::recoverHeight( float height, float fillSpeed, float seconds )
{
    const float amount = fillSpeed * seconds;
    return height < 0.0f ? min( height + amount, 0.0f ) : max( height - amount, 0.0f );
}

SW_SHADER_SHARED_DEFINITION float SurfaceDeformMath::dryWetness( float wetness, float drySpeed, float seconds )
{
    return max( wetness - drySpeed * seconds, 0.0f );
}

SW_SHADER_SHARED_DEFINITION bool SurfaceDeformMath::isHeightReplaced( float current, float marked )
{
    const bool bSinks  = marked < 0.0f && marked < current;
    const bool bRaises = marked > 0.0f && current >= 0.0f && marked > current;
    return bSinks || bRaises;
}

SW_SHADER_SHARED_DEFINITION float SurfaceDeformMath::computeBowl( float radius01 )
{
    const float ratio = saturate( ( radius01 - kSurfaceMarkFlatBottomRatio ) / ( 1.0f - kSurfaceMarkFlatBottomRatio ) );
    return 1.0f - ratio * ratio * ( 3.0f - 2.0f * ratio );
}

SW_SHADER_SHARED_DEFINITION float SurfaceDeformMath::computeRim( float outside, float rimHeight, float rimWidth )
{
    float height = 0.0f;
    if ( rimWidth > 0.0f && outside >= 0.0f && outside < rimWidth )
    {
        const float ratio = outside / rimWidth;
        height            = max( rimHeight, 0.0f ) * 4.0f * ratio * ( 1.0f - ratio );
    }
    return height;
}

SW_SHADER_SHARED_DEFINITION float SurfaceDeformMath::computePrintHeight( float right, float forward, float sizeX, float sizeY, float depth, float rimHeight, float rimWidth )
{
    const float halfWidth  = sizeX * 0.5f;
    const float halfLength = sizeY * 0.5f;
    const float scaledX    = right / halfWidth;
    const float scaledZ    = forward / halfLength;
    const float radius01   = sqrt( scaledX * scaledX + scaledZ * scaledZ );
    // 타원 바깥 거리는 짧은 반지름으로 어림한다 — 테두리 폭이 반지름보다 훨씬 작아 모양 차이가 보이지 않는다.
    float height = SurfaceDeformMath::computeRim( ( radius01 - 1.0f ) * min( halfWidth, halfLength ), rimHeight, rimWidth );
    if ( radius01 < 1.0f )
        height = -depth * SurfaceDeformMath::computeBowl( radius01 );
    return height;
}

SW_SHADER_SHARED_DEFINITION float SurfaceDeformMath::computeTrailHeight( float right, float forward, float sizeX, float sizeY, float depth, float rimHeight, float rimWidth )
{
    const float halfWidth   = sizeX * 0.5f;
    const float halfSegment = sizeY * 0.5f;
    const float aside       = forward - clamp( forward, -halfSegment, halfSegment );
    const float distance    = sqrt( right * right + aside * aside );
    float       height      = SurfaceDeformMath::computeRim( distance - halfWidth, rimHeight, rimWidth );
    if ( distance < halfWidth )
        height = -depth * SurfaceDeformMath::computeBowl( distance / halfWidth );
    return height;
}

SW_SHADER_SHARED_DEFINITION float SurfaceDeformMath::computeFunnelHeight( float right, float forward, float sizeX, float depth, float rimHeight, float rimWidth, float armCount, float phase )
{
    const float radius   = sizeX * 0.5f;
    const float distance = sqrt( right * right + forward * forward );
    float       height   = SurfaceDeformMath::computeRim( distance - radius, rimHeight, rimWidth );
    if ( distance < radius )
    {
        const float radius01 = distance / radius;
        float       share    = 1.0f;
        // 한가운데는 각이 정해지지 않는다(HLSL atan2( 0, 0 )) — 홈 없이 가장 깊다.
        if ( armCount > 0.0f && distance > 0.0f )
        {
            const float groove = 0.5f + 0.5f * cos( armCount * ( atan2( right, forward ) - phase ) + radius01 * kSurfaceMarkFunnelTwist );
            share              = 1.0f - kSurfaceMarkFunnelGrooveShare + kSurfaceMarkFunnelGrooveShare * groove;
        }
        height = -depth * ( 1.0f - radius01 ) * share;
    }
    return height;
}

SW_SHADER_SHARED_DEFINITION float SurfaceDeformMath::computeMarkHeight( uint shape, float right, float forward, float sizeX, float sizeY, float depth, float rimHeight, float rimWidth, float armCount, float phase )
{
    float height = 0.0f;
    if ( shape == SW_SURFACE_MARK_PRINT )
        height = SurfaceDeformMath::computePrintHeight( right, forward, sizeX, sizeY, depth, rimHeight, rimWidth );
    else if ( shape == SW_SURFACE_MARK_TRAIL )
        height = SurfaceDeformMath::computeTrailHeight( right, forward, sizeX, sizeY, depth, rimHeight, rimWidth );
    else if ( shape == SW_SURFACE_MARK_FUNNEL )
        height = SurfaceDeformMath::computeFunnelHeight( right, forward, sizeX, depth, rimHeight, rimWidth, armCount, phase );
    return height;
}

SW_SHADER_SHARED_DEFINITION float SurfaceDeformMath::computeWetPrint( float right, float forward, float sizeX, float sizeY, float strength )
{
    const float scaledX = right / ( sizeX * 0.5f );
    const float scaledZ = forward / ( sizeY * 0.5f );
    const float inside  = 1.0f - ( scaledX * scaledX + scaledZ * scaledZ );
    return strength * saturate( inside / kSurfaceWetPrintFadeRatio );
}

SW_SHADER_SHARED_DEFINITION float SurfaceDeformMath::computeRippleStepCount( float texelSize, float speed, float tickSeconds )
{
    float stepCount = 0.0f;
    if ( speed > 0.0f && texelSize > 0.0f )
    {
        const float cellsPerTick = speed * tickSeconds / texelSize;
        stepCount                = clamp( -floor( -cellsPerTick / sqrt( kSurfaceRippleMaxPropagation ) ), 1.0f, kSurfaceRippleMaxStepCount + 1.0f );
    }
    return stepCount;
}

SW_SHADER_SHARED_DEFINITION float SurfaceDeformMath::computeRippleNeighborScale( float texelSize, float speed, float damping, float stepSeconds )
{
    const float cellsMoved = speed * stepSeconds / texelSize;
    return 2.0f * cellsMoved * cellsMoved / ( max( damping, 0.0f ) * stepSeconds + 2.0f );
}

SW_SHADER_SHARED_DEFINITION float SurfaceDeformMath::computeRipplePreviousScale( float damping, float stepSeconds )
{
    return 1.0f - 4.0f / ( max( damping, 0.0f ) * stepSeconds + 2.0f );
}

SW_SHADER_SHARED_DEFINITION float SurfaceDeformMath::computeRippleKeepScale( float neighborScale, float damping, float stepSeconds )
{
    return 4.0f / ( max( damping, 0.0f ) * stepSeconds + 2.0f ) - 4.0f * neighborScale;
}

SW_SHADER_SHARED_DEFINITION float SurfaceDeformMath::stepRipple( float current, float previous, float neighborSum, float keepScale, float previousScale, float neighborScale, float edge )
{
    const float next = ( keepScale * current + previousScale * previous + neighborScale * neighborSum ) * saturate( edge / kSurfaceRippleEdgeCells );
    return max( abs( next ), abs( current ) ) < kSurfaceRippleFlushHeight ? 0.0f : next;
}

SW_SHADER_SHARED_DEFINITION float SurfaceDeformMath::computeRippleDent( float offsetX, float offsetZ, float radius, float depth )
{
    const float ratio  = saturate( ( offsetX * offsetX + offsetZ * offsetZ ) / ( radius * radius ) );
    const float inside = 1.0f - ratio;
    return depth * inside * inside * ( 1.0f - 4.0f * ratio );
}

SW_SHADER_SHARED_DEFINITION float SurfaceDeformMath::quantize( float value )
{
    return floor( saturate( value ) * 255.0f + 0.5f ) / 255.0f;
}

SW_SHADER_SHARED_DEFINITION float SurfaceDeformMath::encodeSink( float height, float depthRange )
{
    return SurfaceDeformMath::quantize( 1.0f - saturate( -height / max( depthRange, 1.0e-6f ) ) );
}

SW_SHADER_SHARED_DEFINITION float SurfaceDeformMath::encodeRise( float height, float depthRange )
{
    return SurfaceDeformMath::quantize( 1.0f - saturate( height / max( depthRange, 1.0e-6f ) ) );
}

SW_SHADER_SHARED_DEFINITION float SurfaceDeformMath::encodeWetness( float wetness )
{
    return SurfaceDeformMath::quantize( 1.0f - wetness );
}

SW_SHADER_SHARED_DEFINITION float SurfaceDeformMath::encodeRipple( float ripple, float depthRange )
{
    const float scaled = sqrt( min( abs( ripple ) / max( depthRange, 1.0e-6f ), 1.0f ) );
    return SurfaceDeformMath::quantize( ripple < 0.0f ? 0.5f - 0.5f * scaled : 0.5f + 0.5f * scaled );
}

SW_SHADER_SHARED_END

#endif // SW_ENGINE_SURFACEDEFORMMATH_HLSLI
