/**
 * mesh_modifier_math.hlsli — 메시 모디파이어 점 변형의 스칼라 식. CPU 모디파이어(Source/Game/Framework/Plugin/Editor/MeshModifiers/Model/Modifiers 의
 * `deformPoint`)와 GPU 실행기(mesh_modifier.hlsli `MeshDeform`)가 **같은 파일**을 컴파일한다(shader_shared.hlsli). CPU 가 기준(베이크 · 테스트)이고
 * GPU 는 미리보기라 두 벌이면 미리보기와 굽기가 갈라진다.
 *
 * 점은 주축 틀(`ModifierAxisPoint`: 주축 성분 · 다음 축 · 그다음 축)로 받아 같은 틀로 돌려준다. 축이 없는 모디파이어는 축 0 틀(x · y · z)을 쓴다.
 * 매개변수 읽기 · 축 성분 꺼내기 · 벡터 길이(거리)는 언어마다 남는다(float3 형식이 언어마다 다르다). 켜짐 조건은 여기 있고, 꺼지면 받은 점을 그대로 돌려준다
 * (0 을 곱해 끄면 바닥 + (h - 바닥) · 1 처럼 끝 비트가 바뀐다). 함수는 한 출구로 쓴다 — OpenGL 드라이버가 early-return 모양을 잘못 컴파일한 적이 있다(RHIBackendInfo.h).
 */

#ifndef SW_ENGINE_MESHMODIFIERMATH_HLSLI
#define SW_ENGINE_MESHMODIFIERMATH_HLSLI

#include "shader_shared.hlsli"
// kShadingMathPi — 도 · 2π 를 두 언어가 같은 값으로 쓴다. C++ 는 다리(HLSL 내장 함수의 C++ 판, sin · cos · tan 은 결정적 MathUtil 판)가 shading_math.hlsli 를 읽는다.
#if defined( __cplusplus )
    #include "Engine/Graphics/Lighting/ShadingMath.h"
#else
    #include "common.hlsli"
    #include "shading_math.hlsli"
#endif

SW_SHADER_SHARED_BEGIN

SW_SHADER_SHARED_CONSTANT float kModifierEpsilon            = 1e-6f; // MathUtil::kEpsilon 과 같다(MeshModifier.cpp 가 견준다)
SW_SHADER_SHARED_CONSTANT uint  kModifierBezierSegmentCount = 64u;   // Bezier Attractor 가 곡선을 나누는 선분 수
static const float              kModifierDegreeToRadian     = kShadingMathPi / 180.0f;
static const float              kModifierTwoPi              = 2.0f * kShadingMathPi;

/** @brief 주축 틀의 점 · 벡터입니다. 다음 축은 (주축 + 1) % 3, 그다음 축은 (주축 + 2) % 3 입니다. */
struct ModifierAxisPoint
{
    float _height SW_SHADER_SHARED_VALUE_INIT; ///< 주축 성분
    float _u      SW_SHADER_SHARED_VALUE_INIT; ///< 다음 축 성분
    float _v      SW_SHADER_SHARED_VALUE_INIT; ///< 그다음 축 성분
};

/** @brief Page Flip 의 두 성분 — 넘기는 축 좌표와 주축(들어 올리는 축) 좌표입니다. */
struct ModifierPagePoint
{
    float _coordinate SW_SHADER_SHARED_VALUE_INIT;
    float _height     SW_SHADER_SHARED_VALUE_INIT;
};

/** @brief 모디파이어마다의 점 변형 식입니다. 이름은 CPU 모디파이어 이름이고 매개변수는 그 모디파이어의 선언 순서입니다. */
struct MeshModifierMath
{
    static ModifierAxisPoint makeAxisPoint( float height, float u, float v );
    static float             computeAxisLength( float axisSize );                                     ///< MeshModifier::getAxisLength — 상자 축 길이, 0 이면 1
    static float             computeAxisFraction( float height, float lowerBound, float axisLength ); ///< MeshModifier::getAxisFraction — 자르지 않는다
    static uint              selectOtherAxis( uint pickedAxis, uint mainAxis );                       ///< 고른 축이 주축과 같으면 다음 축
    static ModifierAxisPoint applySideShift( ModifierAxisPoint point, float shift, float directionDegree );
    static ModifierAxisPoint applyBend( ModifierAxisPoint point, float angleDegree, float directionDegree, float lowerLimit, float upperLimit, float lowerBound, float axisLength );
    static ModifierAxisPoint applyTwist( ModifierAxisPoint point, float angleDegree, float lowerLimit, float upperLimit, float lowerBound, float axisLength );
    static ModifierAxisPoint applyTaper( ModifierAxisPoint point, float amount, float curve, float lowerBound, float axisLength );
    static ModifierAxisPoint applyStretch( ModifierAxisPoint point, float amount, float volume );
    static ModifierAxisPoint applyWave( ModifierAxisPoint point, float amplitude, float wavelength, float phaseDegree, float decay, float speed, float time, bool bRadial );
    static ModifierAxisPoint applyMelt( ModifierAxisPoint point, float amount, float spread, float lowerBound, float axisLength );
    static ModifierAxisPoint applyPoke( ModifierAxisPoint point, float distance, float amount, float radius, float falloff );
    static ModifierAxisPoint applyDisplace( ModifierAxisPoint point, ModifierAxisPoint normal, float amount, float frequency, float phaseDegree );
    static ModifierAxisPoint applyBubble( ModifierAxisPoint point, ModifierAxisPoint center, float distance, float strength, float radius );
    static ModifierAxisPoint applyBulge( ModifierAxisPoint point, float amount, float curvature, float lowerLimit, float upperLimit, float lowerBound, float axisLength );
    static ModifierAxisPoint applyRadius( ModifierAxisPoint point, float distance, float percent, float radius, bool bCylinder );
    static ModifierAxisPoint applyHump( ModifierAxisPoint point, float radialDistance, float height, float radius );
    static ModifierAxisPoint applyRadialSkew( ModifierAxisPoint point, float radialDistance, float angleDegree, float lowerBound );
    static ModifierAxisPoint applySkew( ModifierAxisPoint point, float amount, float directionDegree, float lowerLimit, float upperLimit, float lowerBound, float axisLength );
    static float             computeSpherifyRadius( float sizeX, float sizeY, float sizeZ );
    static ModifierAxisPoint applySpherify( ModifierAxisPoint point, ModifierAxisPoint center, float distance, float percent, float radius, bool bBoundsValid );
    static ModifierAxisPoint applySqueeze( ModifierAxisPoint point, float amount, float preserve );
    static ModifierAxisPoint applySinusCurve( ModifierAxisPoint point, float amplitude, float frequency, float phaseDegree, float directionDegree, float lowerBound, float axisLength );
    static ModifierAxisPoint applyRolled( ModifierAxisPoint point, float radius, float startLimit, float turns, float directionDegree, float lowerBound, float axisLength );
    static float             computeSimpleModComponent( float coordinate, float offset, float linear, float quadratic );
    static ModifierAxisPoint applySimpleMod( ModifierAxisPoint point, ModifierAxisPoint offset, ModifierAxisPoint linear, ModifierAxisPoint quadratic );
    static ModifierAxisPoint applyNoise( ModifierAxisPoint point, ModifierAxisPoint noise, ModifierAxisPoint strength, float amplitude );
    static ModifierAxisPoint applyCrumple( ModifierAxisPoint point, ModifierAxisPoint normal, ModifierAxisPoint noise, float noiseAlongNormal, float amplitude, float normalBlend );
    static ModifierAxisPoint applyDynamicRipple( ModifierAxisPoint point, float amplitude, float wavelength, float speed, float damping, float radiusLimit, float time );
    static ModifierPagePoint applyPageFlip( float coordinate, float height, float progress, float curlRadius, float minCoordinate, float maxCoordinate, bool bBoundsValid );
    static ModifierAxisPoint applyTreeBend( ModifierAxisPoint point, ModifierAxisPoint wind, float windLength, float strength, float sway, float frequency, float rootHeight, float lowerBound,
                                            float axisLength, float time, bool bBoundsValid );
    static ModifierAxisPoint applyVertNoise( ModifierAxisPoint point, ModifierAxisPoint normal, float noiseValue, float amplitude );
    static float             computeStretchNoiseCoordinate( float coordinate, float amount, float noise, float wobble );
    static float             computeWavingCoordinate( float moveCoordinate, float fixedCoordinate, float amplitude, float wavelength, float speed, float fixedPosition, float lowerBound, float span, float time,
                                                      bool bBoundsValid );
    static ModifierAxisPoint applyDisplaceLimits( ModifierAxisPoint point, ModifierAxisPoint low, ModifierAxisPoint high, float length, float radius, int mode );
    static ModifierAxisPoint evaluateBezier( ModifierAxisPoint p0, ModifierAxisPoint p1, ModifierAxisPoint p2, ModifierAxisPoint p3, float t );
    static ModifierAxisPoint findClosestOnBezier( ModifierAxisPoint point, ModifierAxisPoint p0, ModifierAxisPoint p1, ModifierAxisPoint p2, ModifierAxisPoint p3 );
    static ModifierAxisPoint applyAttractor( ModifierAxisPoint point, ModifierAxisPoint closest, float distance, float strength, float radius, float falloff );
};

SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::makeAxisPoint( float height, float u, float v )
{
    ModifierAxisPoint point;
    point._height = height;
    point._u      = u;
    point._v      = v;
    return point;
}

SW_SHADER_SHARED_DEFINITION float MeshModifierMath::computeAxisLength( float axisSize )
{
    return axisSize > kModifierEpsilon ? axisSize : 1.0f;
}

SW_SHADER_SHARED_DEFINITION float MeshModifierMath::computeAxisFraction( float height, float lowerBound, float axisLength )
{
    return ( height - lowerBound ) / axisLength;
}

SW_SHADER_SHARED_DEFINITION uint MeshModifierMath::selectOtherAxis( uint pickedAxis, uint mainAxis )
{
    return pickedAxis == mainAxis ? ( mainAxis + 1u ) % 3u : pickedAxis;
}

/** @brief Skew · Sinus Curve 의 옆 밀기 — 주축을 도는 방향(도)으로 @p shift 만큼 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applySideShift( ModifierAxisPoint point, float shift, float directionDegree )
{
    const float       direction = directionDegree * kModifierDegreeToRadian;
    ModifierAxisPoint result    = point;
    result._u                   = point._u + shift * cos( direction );
    result._v                   = point._v + shift * sin( direction );
    return result;
}

/** @brief 범위 밖은 끝 접선을 따라 곧게 뻗는다 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyBend( ModifierAxisPoint point, float angleDegree, float directionDegree, float lowerLimit, float upperLimit, float lowerBound,
                                                                           float axisLength )
{
    const float       angle  = angleDegree * kModifierDegreeToRadian;
    ModifierAxisPoint result = point;
    if ( abs( angle ) >= kModifierEpsilon )
    {
        const float lower        = lowerBound + min( lowerLimit, upperLimit ) * axisLength;
        const float upper        = lowerBound + max( lowerLimit, upperLimit ) * axisLength;
        const float direction    = directionDegree * kModifierDegreeToRadian;
        const float cosDirection = cos( direction );
        const float sinDirection = sin( direction );
        const float bendX        = point._u * cosDirection + point._v * sinDirection; // 휘는 방향 성분
        const float sideY        = -point._u * sinDirection + point._v * cosDirection;
        const float clamped      = clamp( point._height, lower, upper );
        const float radius       = axisLength / angle;
        const float phi          = clamped / radius;
        const float cosPhi       = cos( phi );
        const float sinPhi       = sin( phi );
        const float extra        = point._height - clamped;
        const float newX         = radius - ( radius - bendX ) * cosPhi + extra * sinPhi;
        result._height           = ( radius - bendX ) * sinPhi + extra * cosPhi;
        result._u                = newX * cosDirection - sideY * sinDirection;
        result._v                = newX * sinDirection + sideY * cosDirection;
    }
    return result;
}

/** @brief 범위 밖은 끝의 각을 그대로 쓴다 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyTwist( ModifierAxisPoint point, float angleDegree, float lowerLimit, float upperLimit, float lowerBound, float axisLength )
{
    const float       angle  = angleDegree * kModifierDegreeToRadian;
    ModifierAxisPoint result = point;
    if ( abs( angle ) >= kModifierEpsilon )
    {
        const float lower  = lowerBound + min( lowerLimit, upperLimit ) * axisLength;
        const float upper  = lowerBound + max( lowerLimit, upperLimit ) * axisLength;
        const float height = clamp( point._height, lower, upper );
        const float phi    = angle * height / axisLength;
        const float cosPhi = cos( phi );
        const float sinPhi = sin( phi );
        result._u          = point._u * cosPhi - point._v * sinPhi;
        result._v          = point._u * sinPhi + point._v * cosPhi;
    }
    return result;
}

SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyTaper( ModifierAxisPoint point, float amount, float curve, float lowerBound, float axisLength )
{
    ModifierAxisPoint result = point;
    if ( abs( amount ) >= kModifierEpsilon )
    {
        const float fraction = saturate( MeshModifierMath::computeAxisFraction( point._height, lowerBound, axisLength ) );
        const float scale    = 1.0f + amount * pow( fraction, curve );
        result._u            = point._u * scale;
        result._v            = point._v * scale;
    }
    return result;
}

SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyStretch( ModifierAxisPoint point, float amount, float volume )
{
    const float       alongScale = 1.0f + amount;
    const float       sideScale  = pow( abs( alongScale ), -0.5f * volume ); // 배율은 양수다(양 ≥ -0.95) — abs 는 FXC X3571 을 막을 뿐 값을 바꾸지 않는다
    ModifierAxisPoint result;
    result._height = point._height * alongScale;
    result._u      = point._u * sideScale;
    result._v      = point._v * sideScale;
    return result;
}

/** @brief Wave(다음 축 좌표) · Ripple(주축에 수직인 평면의 거리) */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyWave( ModifierAxisPoint point, float amplitude, float wavelength, float phaseDegree, float decay, float speed, float time,
                                                                           bool bRadial )
{
    ModifierAxisPoint result = point;
    if ( abs( amplitude ) >= kModifierEpsilon )
    {
        const float distance = bRadial ? sqrt( point._u * point._u + point._v * point._v ) : point._u;
        const float phase    = ( phaseDegree + speed * time ) * kModifierDegreeToRadian;
        const float angle    = kModifierTwoPi * distance / wavelength + phase;
        result._height       = point._height + amplitude * sin( angle ) * exp( -decay * abs( distance ) );
    }
    return result;
}

SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyMelt( ModifierAxisPoint point, float amount, float spread, float lowerBound, float axisLength )
{
    ModifierAxisPoint result = point;
    if ( amount >= kModifierEpsilon )
    {
        const float fraction = saturate( MeshModifierMath::computeAxisFraction( point._height, lowerBound, axisLength ) );
        const float scale    = 1.0f + spread * amount * ( 1.0f - fraction );
        result._height       = lowerBound + ( point._height - lowerBound ) * ( 1.0f - amount );
        result._u            = point._u * scale;
        result._v            = point._v * scale;
    }
    return result;
}

/** @brief @p distance 는 기즈모 중심까지의 거리 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyPoke( ModifierAxisPoint point, float distance, float amount, float radius, float falloff )
{
    ModifierAxisPoint result = point;
    if ( abs( amount ) >= kModifierEpsilon && distance < radius )
    {
        const float ratio  = distance / radius;
        const float weight = pow( saturate( 1.0f - ratio * ratio ), falloff ); // 반지름 안이라 밑은 (0, 1] — saturate 는 FXC X3571 만 막는다
        result._height     = point._height + amount * weight;
    }
    return result;
}

/** @brief 법선 방향으로 sin(2π f u + 위상) · cos(2π f v + 위상) 만큼 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyDisplace( ModifierAxisPoint point, ModifierAxisPoint normal, float amount, float frequency, float phaseDegree )
{
    ModifierAxisPoint result = point;
    if ( abs( amount ) >= kModifierEpsilon )
    {
        const float scaledFrequency = kModifierTwoPi * frequency;
        const float phase           = phaseDegree * kModifierDegreeToRadian;
        const float offset          = amount * ( sin( scaledFrequency * point._u + phase ) * cos( scaledFrequency * point._v + phase ) );
        result._height              = point._height + normal._height * offset;
        result._u                   = point._u + normal._u * offset;
        result._v                   = point._v + normal._v * offset;
    }
    return result;
}

/** @brief @p distance 는 @p center 까지의 거리. 중심과 겹친 점은 방향이 없어 그대로 둔다 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyBubble( ModifierAxisPoint point, ModifierAxisPoint center, float distance, float strength, float radius )
{
    ModifierAxisPoint result = point;
    if ( abs( strength ) >= kModifierEpsilon && radius >= kModifierEpsilon && distance < radius && distance >= kModifierEpsilon )
    {
        const float ratio   = distance / radius;
        const float falloff = ( 1.0f - ratio * ratio ) * ( 1.0f - ratio * ratio );
        const float scale   = strength * falloff / distance;
        result._height      = point._height + ( point._height - center._height ) * scale;
        result._u           = point._u + ( point._u - center._u ) * scale;
        result._v           = point._v + ( point._v - center._v ) * scale;
    }
    return result;
}

SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyBulge( ModifierAxisPoint point, float amount, float curvature, float lowerLimit, float upperLimit, float lowerBound,
                                                                            float axisLength )
{
    const float       lower    = min( lowerLimit, upperLimit );
    const float       upper    = max( lowerLimit, upperLimit );
    const float       fraction = MeshModifierMath::computeAxisFraction( point._height, lowerBound, axisLength );
    ModifierAxisPoint result   = point;
    if ( abs( amount ) >= kModifierEpsilon && upper - lower >= kModifierEpsilon && fraction > lower && fraction < upper )
    {
        const float ratio   = ( fraction - lower ) / ( upper - lower );
        const float profile = 1.0f - pow( abs( 2.0f * ratio - 1.0f ), curvature );
        const float scale   = max( 1.0f + amount * profile, 0.0f );
        result._u           = point._u * scale;
        result._v           = point._v * scale;
    }
    return result;
}

/** @brief Cylindrify(@p distance 는 주축까지의 거리, 주축 성분은 그대로) · Globe(@p distance 는 원점까지의 거리) */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyRadius( ModifierAxisPoint point, float distance, float percent, float radius, bool bCylinder )
{
    ModifierAxisPoint result = point;
    if ( percent >= kModifierEpsilon && distance >= kModifierEpsilon )
    {
        const float scale = ( distance + ( radius - distance ) * percent ) / distance;
        result._height    = bCylinder ? point._height : point._height * scale;
        result._u         = point._u * scale;
        result._v         = point._v * scale;
    }
    return result;
}

/** @brief @p radialDistance 는 주축에 수직인 평면에서 중심까지의 거리 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyHump( ModifierAxisPoint point, float radialDistance, float height, float radius )
{
    ModifierAxisPoint result = point;
    if ( abs( height ) >= kModifierEpsilon && radius >= kModifierEpsilon )
    {
        const float ratio = radialDistance / radius;
        result._height    = point._height + height * exp( -ratio * ratio );
    }
    return result;
}

/** @brief @p radialDistance 는 주축까지의 거리. 거리는 0 아래로 내려가지 않는다 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyRadialSkew( ModifierAxisPoint point, float radialDistance, float angleDegree, float lowerBound )
{
    const float       angle  = angleDegree * kModifierDegreeToRadian;
    ModifierAxisPoint result = point;
    if ( abs( angle ) >= kModifierEpsilon && radialDistance >= kModifierEpsilon )
    {
        const float target = max( radialDistance + tan( angle ) * ( point._height - lowerBound ), 0.0f );
        const float scale  = target / radialDistance;
        result._u          = point._u * scale;
        result._v          = point._v * scale;
    }
    return result;
}

/** @brief 범위 폭이 0 이면 범위 아래 0 · 위 1 의 계단이다 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applySkew( ModifierAxisPoint point, float amount, float directionDegree, float lowerLimit, float upperLimit, float lowerBound,
                                                                           float axisLength )
{
    ModifierAxisPoint result = point;
    if ( abs( amount ) >= kModifierEpsilon )
    {
        const float lower    = min( lowerLimit, upperLimit );
        const float upper    = max( lowerLimit, upperLimit );
        const float fraction = MeshModifierMath::computeAxisFraction( point._height, lowerBound, axisLength );
        const float ratio    = upper - lower < kModifierEpsilon ? ( fraction >= lower ? 1.0f : 0.0f ) : saturate( ( fraction - lower ) / ( upper - lower ) );
        result               = MeshModifierMath::applySideShift( point, amount * ratio, directionDegree );
    }
    return result;
}

/** @brief 상자의 가장 긴 변의 절반 */
SW_SHADER_SHARED_DEFINITION float MeshModifierMath::computeSpherifyRadius( float sizeX, float sizeY, float sizeZ )
{
    return 0.5f * max( sizeX, max( sizeY, sizeZ ) );
}

/** @brief @p distance 는 상자 중심 @p center 까지의 거리 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applySpherify( ModifierAxisPoint point, ModifierAxisPoint center, float distance, float percent, float radius, bool bBoundsValid )
{
    ModifierAxisPoint result = point;
    if ( percent >= kModifierEpsilon && bBoundsValid && radius >= kModifierEpsilon && distance >= kModifierEpsilon )
    {
        const float scale = ( distance + ( radius - distance ) * percent ) / distance;
        result._height    = center._height + ( point._height - center._height ) * scale;
        result._u         = center._u + ( point._u - center._u ) * scale;
        result._v         = center._v + ( point._v - center._v ) * scale;
    }
    return result;
}

/** @brief 주축 배율 a = max(1 - 양, 0.1), 직교 배율 = 1 + 보존 · (1/√a - 1) */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applySqueeze( ModifierAxisPoint point, float amount, float preserve )
{
    ModifierAxisPoint result = point;
    if ( abs( amount ) >= kModifierEpsilon )
    {
        const float axisScale   = max( 1.0f - amount, 0.1f );
        const float radialScale = 1.0f + preserve * ( 1.0f / sqrt( axisScale ) - 1.0f );
        result._height          = point._height * axisScale;
        result._u               = point._u * radialScale;
        result._v               = point._v * radialScale;
    }
    return result;
}

SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applySinusCurve( ModifierAxisPoint point, float amplitude, float frequency, float phaseDegree, float directionDegree,
                                                                                 float lowerBound, float axisLength )
{
    ModifierAxisPoint result = point;
    if ( abs( amplitude ) >= kModifierEpsilon )
    {
        const float fraction = MeshModifierMath::computeAxisFraction( point._height, lowerBound, axisLength );
        const float shift    = amplitude * sin( kModifierTwoPi * frequency * fraction + phaseDegree * kModifierDegreeToRadian );
        result               = MeshModifierMath::applySideShift( point, shift, directionDegree );
    }
    return result;
}

/** @brief 시작선 위를 반지름 원통에 감는다. 다 말린 뒤는 끝 접선을 따라 곧게 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyRolled( ModifierAxisPoint point, float radius, float startLimit, float turns, float directionDegree, float lowerBound,
                                                                             float axisLength )
{
    const float       start  = lowerBound + startLimit * axisLength;
    ModifierAxisPoint result = point;
    if ( radius >= kModifierEpsilon && turns >= kModifierEpsilon && point._height > start )
    {
        const float direction    = directionDegree * kModifierDegreeToRadian;
        const float cosDirection = cos( direction );
        const float sinDirection = sin( direction );
        const float rollX        = point._u * cosDirection + point._v * sinDirection; // 말리는 방향 성분
        const float sideY        = -point._u * sinDirection + point._v * cosDirection;
        const float arc          = point._height - start;
        const float rolled       = min( arc, turns * kModifierTwoPi * radius );
        const float extra        = arc - rolled;
        const float phi          = rolled / radius;
        const float cosPhi       = cos( phi );
        const float sinPhi       = sin( phi );
        const float newX         = radius - ( radius - rollX ) * cosPhi + extra * sinPhi;
        result._height           = start + ( radius - rollX ) * sinPhi + extra * cosPhi;
        result._u                = newX * cosDirection - sideY * sinDirection;
        result._v                = newX * sinDirection + sideY * cosDirection;
    }
    return result;
}

/** @brief p += A + B · p + C · p² */
SW_SHADER_SHARED_DEFINITION float MeshModifierMath::computeSimpleModComponent( float coordinate, float offset, float linear, float quadratic )
{
    return coordinate + ( offset + linear * coordinate + quadratic * coordinate * coordinate );
}

SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applySimpleMod( ModifierAxisPoint point, ModifierAxisPoint offset, ModifierAxisPoint linear, ModifierAxisPoint quadratic )
{
    ModifierAxisPoint result;
    result._height = MeshModifierMath::computeSimpleModComponent( point._height, offset._height, linear._height, quadratic._height );
    result._u      = MeshModifierMath::computeSimpleModComponent( point._u, offset._u, linear._u, quadratic._u );
    result._v      = MeshModifierMath::computeSimpleModComponent( point._v, offset._v, linear._v, quadratic._v );
    return result;
}

/** @brief @p noise 는 값 노이즈 벡터(-1 ~ 1), @p strength 는 축별 세기 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyNoise( ModifierAxisPoint point, ModifierAxisPoint noise, ModifierAxisPoint strength, float amplitude )
{
    ModifierAxisPoint result = point;
    if ( amplitude >= kModifierEpsilon )
    {
        result._height = point._height + noise._height * strength._height * amplitude;
        result._u      = point._u + noise._u * strength._u * amplitude;
        result._v      = point._v + noise._v * strength._v * amplitude;
    }
    return result;
}

/** @brief 노이즈 벡터와 법선 방향 노이즈(@p noiseAlongNormal = 노이즈 벡터의 x)를 법선 섞기 비율로 섞는다 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyCrumple( ModifierAxisPoint point, ModifierAxisPoint normal, ModifierAxisPoint noise, float noiseAlongNormal, float amplitude,
                                                                              float normalBlend )
{
    ModifierAxisPoint result = point;
    if ( amplitude >= kModifierEpsilon )
    {
        const float blend = saturate( normalBlend );
        result._height    = point._height + ( noise._height * ( 1.0f - blend ) + normal._height * noiseAlongNormal * blend ) * amplitude;
        result._u         = point._u + ( noise._u * ( 1.0f - blend ) + normal._u * noiseAlongNormal * blend ) * amplitude;
        result._v         = point._v + ( noise._v * ( 1.0f - blend ) + normal._v * noiseAlongNormal * blend ) * amplitude;
    }
    return result;
}

/** @brief 파면(속도 · 시간)이 닿은 점만 움직인다. 반경 감쇠는 반경이 0 이면 1 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyDynamicRipple( ModifierAxisPoint point, float amplitude, float wavelength, float speed, float damping, float radiusLimit,
                                                                                    float time )
{
    const float       clampedTime = max( time, 0.0f );
    const float       radius      = sqrt( point._u * point._u + point._v * point._v );
    const float       front       = speed * clampedTime;
    ModifierAxisPoint result      = point;
    if ( abs( amplitude ) >= kModifierEpsilon && radius <= front )
    {
        const float falloff = radiusLimit > kModifierEpsilon ? saturate( 1.0f - radius / radiusLimit ) : 1.0f;
        const float angle   = kModifierTwoPi * ( radius - front ) / max( wavelength, 0.001f );
        result._height      = point._height + amplitude * sin( angle ) * exp( -damping * clampedTime ) * falloff;
    }
    return result;
}

/** @brief 말림선을 넘은 점을 반지름 원통에 감고, 반 바퀴를 넘으면 뒤집어 눕힌다 */
SW_SHADER_SHARED_DEFINITION ModifierPagePoint MeshModifierMath::applyPageFlip( float coordinate, float height, float progress, float curlRadius, float minCoordinate, float maxCoordinate,
                                                                               bool bBoundsValid )
{
    const float       width  = maxCoordinate - minCoordinate;
    const float       radius = max( curlRadius, 0.001f );
    const float       curl   = maxCoordinate - saturate( progress ) * width;
    const float       arc    = coordinate - curl;
    ModifierPagePoint result;
    result._coordinate = coordinate;
    result._height     = height;
    if ( progress >= kModifierEpsilon && bBoundsValid && width >= kModifierEpsilon && arc > 0.0f )
    {
        const float halfTurn = kShadingMathPi * radius;
        const float theta    = arc / radius;
        const bool  bCurled  = arc <= halfTurn;
        result._coordinate   = bCurled ? curl + ( radius - height ) * sin( theta ) : curl - ( arc - halfTurn );
        result._height       = bCurled ? radius - ( radius - height ) * cos( theta ) : 2.0f * radius - height;
    }
    return result;
}

/** @brief @p wind 는 주축 성분을 뺀 풍향(주축 틀), @p windLength 는 그 길이. 옆 변위는 높이 비율의 제곱에 비례한다 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyTreeBend( ModifierAxisPoint point, ModifierAxisPoint wind, float windLength, float strength, float sway, float frequency,
                                                                               float rootHeight, float lowerBound, float axisLength, float time, bool bBoundsValid )
{
    const float       height = point._height - ( lowerBound + rootHeight );
    ModifierAxisPoint result = point;
    if ( abs( strength ) >= kModifierEpsilon && bBoundsValid && windLength >= kModifierEpsilon && height > 0.0f )
    {
        const float inverseLength = 1.0f / windLength;
        const float ratio         = height / axisLength;
        const float swayScale     = 1.0f + sway * sin( kModifierTwoPi * frequency * time );
        const float scale         = strength * swayScale * ratio * ratio;
        result._u                 = point._u + wind._u * inverseLength * scale;
        result._v                 = point._v + wind._v * inverseLength * scale;
    }
    return result;
}

SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyVertNoise( ModifierAxisPoint point, ModifierAxisPoint normal, float noiseValue, float amplitude )
{
    ModifierAxisPoint result = point;
    if ( abs( amplitude ) >= kModifierEpsilon )
    {
        const float offset = noiseValue * amplitude;
        result._height     = point._height + normal._height * offset;
        result._u          = point._u + normal._u * offset;
        result._v          = point._v + normal._v * offset;
    }
    return result;
}

/** @brief Z Stretch Noise — 늘일 축 좌표 · (1 + 양) + 노이즈 · 흔들림 */
SW_SHADER_SHARED_DEFINITION float MeshModifierMath::computeStretchNoiseCoordinate( float coordinate, float amount, float noise, float wobble )
{
    float result = coordinate;
    if ( abs( amount ) >= kModifierEpsilon || abs( noise ) >= kModifierEpsilon )
        result = coordinate * ( 1.0f + amount ) + noise * wobble;
    return result;
}

/** @brief Waving — 고정 축으로 잰 거리 d 가 양수인 점의 움직일 축 좌표에 진폭 · (d / 폭) · sin(2π (d / 파장 - 속도 · 시간)) 을 더한다 */
SW_SHADER_SHARED_DEFINITION float MeshModifierMath::computeWavingCoordinate( float moveCoordinate, float fixedCoordinate, float amplitude, float wavelength, float speed, float fixedPosition,
                                                                             float lowerBound, float span, float time, bool bBoundsValid )
{
    const float distance = fixedCoordinate - ( lowerBound + fixedPosition );
    float       result   = moveCoordinate;
    if ( abs( amplitude ) >= kModifierEpsilon && bBoundsValid && distance > 0.0f )
    {
        const float ratio = distance / ( span > kModifierEpsilon ? span : 1.0f );
        const float phase = distance / max( wavelength, 0.001f ) - speed * time;
        result            = moveCoordinate + amplitude * ratio * sin( kModifierTwoPi * phase );
    }
    return result;
}

/** @brief 모드 1 은 상자(최소 · 최대를 바꿔 읽어도 된다), 2 는 원점 둘레 반지름 구(@p length 는 원점까지의 거리), 그 밖은 그대로 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyDisplaceLimits( ModifierAxisPoint point, ModifierAxisPoint low, ModifierAxisPoint high, float length, float radius, int mode )
{
    ModifierAxisPoint result = point;
    if ( mode == 1 )
    {
        result._height = clamp( point._height, min( low._height, high._height ), max( low._height, high._height ) );
        result._u      = clamp( point._u, min( low._u, high._u ), max( low._u, high._u ) );
        result._v      = clamp( point._v, min( low._v, high._v ), max( low._v, high._v ) );
    }
    else if ( mode == 2 && length > radius && length >= kModifierEpsilon )
    {
        const float scale = radius / length;
        result._height    = point._height * scale;
        result._u         = point._u * scale;
        result._v         = point._v * scale;
    }
    return result;
}

/** @brief 3차 베지어(제어점 넷)의 @p t 자리 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::evaluateBezier( ModifierAxisPoint p0, ModifierAxisPoint p1, ModifierAxisPoint p2, ModifierAxisPoint p3, float t )
{
    const float       inverse = 1.0f - t;
    const float       weight0 = inverse * inverse * inverse;
    const float       weight1 = 3.0f * inverse * inverse * t;
    const float       weight2 = 3.0f * inverse * t * t;
    const float       weight3 = t * t * t;
    ModifierAxisPoint result;
    result._height = p0._height * weight0 + p1._height * weight1 + p2._height * weight2 + p3._height * weight3;
    result._u      = p0._u * weight0 + p1._u * weight1 + p2._u * weight2 + p3._u * weight3;
    result._v      = p0._v * weight0 + p1._v * weight1 + p2._v * weight2 + p3._v * weight3;
    return result;
}

/** @brief 곡선을 kModifierBezierSegmentCount 개 선분으로 나눠 @p point 에 가장 가까운 점을 찾는다 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::findClosestOnBezier( ModifierAxisPoint point, ModifierAxisPoint p0, ModifierAxisPoint p1, ModifierAxisPoint p2,
                                                                                     ModifierAxisPoint p3 )
{
    ModifierAxisPoint previous     = p0;
    ModifierAxisPoint best         = p0;
    const float       startH       = p0._height - point._height;
    const float       startU       = p0._u - point._u;
    const float       startV       = p0._v - point._v;
    float             bestDistance = startH * startH + startU * startU + startV * startV;
    for ( uint segment = 1u; segment <= kModifierBezierSegmentCount; ++segment )
    {
        const ModifierAxisPoint current    = MeshModifierMath::evaluateBezier( p0, p1, p2, p3, (float)segment / (float)kModifierBezierSegmentCount );
        const float             edgeH      = current._height - previous._height;
        const float             edgeU      = current._u - previous._u;
        const float             edgeV      = current._v - previous._v;
        const float             edgeLength = edgeH * edgeH + edgeU * edgeU + edgeV * edgeV;
        const float             along      = ( point._height - previous._height ) * edgeH + ( point._u - previous._u ) * edgeU + ( point._v - previous._v ) * edgeV;
        const float             ratio      = edgeLength > kModifierEpsilon ? saturate( along / edgeLength ) : 0.0f;
        const ModifierAxisPoint candidate  = MeshModifierMath::makeAxisPoint( previous._height + edgeH * ratio, previous._u + edgeU * ratio, previous._v + edgeV * ratio );
        const float             deltaH     = candidate._height - point._height;
        const float             deltaU     = candidate._u - point._u;
        const float             deltaV     = candidate._v - point._v;
        const float             distance   = deltaH * deltaH + deltaU * deltaU + deltaV * deltaV;
        if ( distance < bestDistance )
        {
            bestDistance = distance;
            best         = candidate;
        }
        previous = current;
    }
    return best;
}

/** @brief Bezier Attractor — @p closest(곡선 위 가장 가까운 점, 거리 @p distance) 쪽으로 세기 · (1 - d / 반경)^감쇠 만큼 섞는다 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyAttractor( ModifierAxisPoint point, ModifierAxisPoint closest, float distance, float strength, float radius, float falloff )
{
    ModifierAxisPoint result = point;
    if ( strength > kModifierEpsilon && distance < radius )
    {
        const float weight = saturate( strength * pow( saturate( 1.0f - distance / radius ), falloff ) ); // 반지름 안이라 밑은 (0, 1] — saturate 는 FXC X3571 만 막는다
        result._height     = point._height + ( closest._height - point._height ) * weight;
        result._u          = point._u + ( closest._u - point._u ) * weight;
        result._v          = point._v + ( closest._v - point._v ) * weight;
    }
    return result;
}

SW_SHADER_SHARED_END

#endif // SW_ENGINE_MESHMODIFIERMATH_HLSLI
