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

// 종류 번호 — GPU 실행기의 switch 와 C++ 표 `MeshModifierGPUProgram.cpp`(번호 = 배열 위치, static_assert 가 견준다)가 함께 읽는다
#define SW_MODIFIER_BEND                 0
#define SW_MODIFIER_TWIST                1
#define SW_MODIFIER_TAPER                2
#define SW_MODIFIER_STRETCH              3
#define SW_MODIFIER_WAVE                 4
#define SW_MODIFIER_RIPPLE               5
#define SW_MODIFIER_NOISE                6
#define SW_MODIFIER_MELT                 7
#define SW_MODIFIER_PUSH                 8
#define SW_MODIFIER_POKE                 9
#define SW_MODIFIER_DISPLACE             10
#define SW_MODIFIER_BUBBLE               11
#define SW_MODIFIER_BULGE                12
#define SW_MODIFIER_CYLINDRIFY           13
#define SW_MODIFIER_GLOBE                14
#define SW_MODIFIER_HUMP                 15
#define SW_MODIFIER_RADIALSKEW           16
#define SW_MODIFIER_SKEW                 17
#define SW_MODIFIER_SPHERIFY             18
#define SW_MODIFIER_SQUEEZE              19
#define SW_MODIFIER_SCALE                20
#define SW_MODIFIER_SINUSCURVE           21
#define SW_MODIFIER_ROLLED               22
#define SW_MODIFIER_SIMPLEMOD            23
#define SW_MODIFIER_CRUMPLE              24
#define SW_MODIFIER_DYNAMICRIPPLE        25
#define SW_MODIFIER_PAGEFLIP             26
#define SW_MODIFIER_TREEBEND             27
#define SW_MODIFIER_VERTNOISE            28
#define SW_MODIFIER_ZSTRETCHNOISE        29
#define SW_MODIFIER_WAVING               30
#define SW_MODIFIER_PIVOTADJUST          31
#define SW_MODIFIER_DISPLACELIMITS       32
#define SW_MODIFIER_BEZIERATTRACTOR      33
#define SW_MODIFIER_RUBBER               34
#define SW_MODIFIER_CURVEDEFORM          35
#define SW_MODIFIER_CURVESCULPT          36
#define SW_MODIFIER_CURVESCULPTLAYERED   37
#define SW_MODIFIER_ROPEDEFORM           38
#define SW_MODIFIER_PATHDEFORM           39
#define SW_MODIFIER_WORLDPATHDEFORM      40
#define SW_MODIFIER_DISPLACERENDERTARGET 41
#define SW_MODIFIER_DISPLACEWEBCAM       42
#define SW_MODIFIER_LATTICE              43
#define SW_MODIFIER_FFD2                 44
#define SW_MODIFIER_FFD3                 45
#define SW_MODIFIER_FFD4                 46
#define SW_MODIFIER_FFD2D                47
#define SW_MODIFIER_COLLISIONDEFORM      48
#define SW_MODIFIER_HITDEFORM            49
#define SW_MODIFIER_CONFORM              50
#define SW_MODIFIER_CONFORMMULTI         51
#define SW_MODIFIER_POINTCACHE           52
#define SW_MODIFIER_VERTEXANIM           53
#define SW_MODIFIER_PAINT                54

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
    static ModifierAxisPoint applySideShift( ModifierAxisPoint location, float shift, float directionDegree );
    static ModifierAxisPoint applyBend( ModifierAxisPoint location, float angleDegree, float directionDegree, float lowerLimit, float upperLimit, float lowerBound, float axisLength );
    static ModifierAxisPoint applyTwist( ModifierAxisPoint location, float angleDegree, float lowerLimit, float upperLimit, float lowerBound, float axisLength );
    static ModifierAxisPoint applyTaper( ModifierAxisPoint location, float amount, float curve, float lowerBound, float axisLength );
    static ModifierAxisPoint applyStretch( ModifierAxisPoint location, float amount, float volume );
    static ModifierAxisPoint applyWave( ModifierAxisPoint location, float amplitude, float wavelength, float phaseDegree, float decay, float speed, float time, bool bRadial );
    static ModifierAxisPoint applyMelt( ModifierAxisPoint location, float amount, float spread, float lowerBound, float axisLength );
    static ModifierAxisPoint applyPoke( ModifierAxisPoint location, float distance, float amount, float radius, float falloff );
    static ModifierAxisPoint applyDisplace( ModifierAxisPoint location, ModifierAxisPoint normal, float amount, float frequency, float phaseDegree );
    static ModifierAxisPoint applyBubble( ModifierAxisPoint location, ModifierAxisPoint center, float distance, float strength, float radius );
    static ModifierAxisPoint applyBulge( ModifierAxisPoint location, float amount, float curvature, float lowerLimit, float upperLimit, float lowerBound, float axisLength );
    static ModifierAxisPoint applyRadius( ModifierAxisPoint location, float distance, float percent, float radius, bool bCylinder );
    static ModifierAxisPoint applyHump( ModifierAxisPoint location, float radialDistance, float height, float radius );
    static ModifierAxisPoint applyRadialSkew( ModifierAxisPoint location, float radialDistance, float angleDegree, float lowerBound );
    static ModifierAxisPoint applySkew( ModifierAxisPoint location, float amount, float directionDegree, float lowerLimit, float upperLimit, float lowerBound, float axisLength );
    static float             computeSpherifyRadius( float sizeX, float sizeY, float sizeZ );
    static ModifierAxisPoint applySpherify( ModifierAxisPoint location, ModifierAxisPoint center, float distance, float percent, float radius, bool bBoundsValid );
    static ModifierAxisPoint applySqueeze( ModifierAxisPoint location, float amount, float preserve );
    static ModifierAxisPoint applySinusCurve( ModifierAxisPoint location, float amplitude, float frequency, float phaseDegree, float directionDegree, float lowerBound, float axisLength );
    static ModifierAxisPoint applyRolled( ModifierAxisPoint location, float radius, float startLimit, float turns, float directionDegree, float lowerBound, float axisLength );
    static float             computeSimpleModComponent( float coordinate, float offset, float linearFactor, float quadratic );
    static ModifierAxisPoint applySimpleMod( ModifierAxisPoint location, ModifierAxisPoint offset, ModifierAxisPoint linearFactor, ModifierAxisPoint quadratic );
    static ModifierAxisPoint applyNoise( ModifierAxisPoint location, ModifierAxisPoint noise, ModifierAxisPoint strength, float amplitude );
    static ModifierAxisPoint applyCrumple( ModifierAxisPoint location, ModifierAxisPoint normal, ModifierAxisPoint noise, float noiseAlongNormal, float amplitude, float normalBlend );
    static ModifierAxisPoint applyDynamicRipple( ModifierAxisPoint location, float amplitude, float wavelength, float speed, float damping, float radiusLimit, float time );
    static ModifierPagePoint applyPageFlip( float coordinate, float height, float progress, float curlRadius, float minCoordinate, float maxCoordinate, bool bBoundsValid );
    static ModifierAxisPoint applyTreeBend( ModifierAxisPoint location, ModifierAxisPoint wind, float windLength, float strength, float sway, float frequency, float rootHeight, float lowerBound,
                                            float axisLength, float time, bool bBoundsValid );
    static ModifierAxisPoint applyVertNoise( ModifierAxisPoint location, ModifierAxisPoint normal, float noiseValue, float amplitude );
    static float             computeStretchNoiseCoordinate( float coordinate, float amount, float noise, float wobble );
    static float             computeWavingCoordinate( float moveCoordinate, float fixedCoordinate, float amplitude, float wavelength, float speed, float fixedPosition, float lowerBound, float span, float time,
                                                      bool bBoundsValid );
    static ModifierAxisPoint applyDisplaceLimits( ModifierAxisPoint location, ModifierAxisPoint low, ModifierAxisPoint high, float length, float radius, int mode );
    static ModifierAxisPoint evaluateBezier( ModifierAxisPoint p0, ModifierAxisPoint p1, ModifierAxisPoint p2, ModifierAxisPoint p3, float t );
    static ModifierAxisPoint findClosestOnBezier( ModifierAxisPoint location, ModifierAxisPoint p0, ModifierAxisPoint p1, ModifierAxisPoint p2, ModifierAxisPoint p3 );
    static ModifierAxisPoint applyAttractor( ModifierAxisPoint location, ModifierAxisPoint closest, float distance, float strength, float radius, float falloff );
    static float             getComponent( ModifierAxisPoint location, uint index ); ///< 0 주축 · 1 다음 축 · 2 그다음 축
    static ModifierAxisPoint setComponent( ModifierAxisPoint location, uint index, float value );
    static ModifierAxisPoint addScaled( ModifierAxisPoint location, ModifierAxisPoint direction, float amount ); ///< Push · Curve Sculpt · Hit Deform · 텍스처 변위의 마지막 한 줄
    static ModifierAxisPoint applyScale( ModifierAxisPoint location, float uniformScale, ModifierAxisPoint axisScale );
    static ModifierAxisPoint applyPivotAdjust( ModifierAxisPoint location, ModifierAxisPoint offset );
    static ModifierAxisPoint applyRubber( ModifierAxisPoint location, float amount, float weight, float axisLength );
    static ModifierAxisPoint applyCurveDeform( ModifierAxisPoint location, float scale, float offset, float directionDegree );
    static float             computeSculptRatio( float coordinateU, float coordinateV, float sizeU, float sizeV );
    static float             computeSculptLayerRatio( float coordinate, float lowerBound, float size );
    static float             computeSculptLayerDistance( float ratioU, float ratioV, float layerU, float layerV, float radius );
    static float             addSculptLayerHeight( float height, float radius, float distance, float layerHeight, float curveValue );
    static ModifierAxisPoint applyTextureDisplace( ModifierAxisPoint location, ModifierAxisPoint normal, float amount, float value, float midLevel, bool bSampled );
    static float             computePathAlong( float distance, float length, bool bLoop );
    static float             computeRopeDistance( float start, float end, float fraction, float length );
    static float             computePathDistance( float height, float stretch, float slide, float length, bool bWorld );
    static ModifierAxisPoint applyPathRoll( ModifierAxisPoint location, float rotateDegree, float twistDegree, float fraction );
    static ModifierAxisPoint addHitOffset( ModifierAxisPoint offset, ModifierAxisPoint direction, float distance, float radius, float strength, float falloff );
    static ModifierAxisPoint pushOutOfSphere( ModifierAxisPoint location, ModifierAxisPoint center, ModifierAxisPoint direction, float distance, float radius );
    static ModifierAxisPoint pushOutOfBox( ModifierAxisPoint location, ModifierAxisPoint center, ModifierAxisPoint halfSize );
    static ModifierAxisPoint pushOutOfPlane( ModifierAxisPoint location, ModifierAxisPoint normal, float distance, float margin );
    static ModifierAxisPoint blendCollision( ModifierAxisPoint location, ModifierAxisPoint target, float keep );
    static float             computeLatticeFraction( float coordinate, float boxMin, float size, bool bUse );
    static float             computeLatticeCoordinate( float moved, float boxMin, float size, float coordinate );
    static float             computeFFDCoordinate( float coordinate, float delta, float size, bool bUse );
    static float             computeVertexAnimCycle( float time, float speed, float phase, uint axis );
    static ModifierAxisPoint applyVertexAnim( ModifierAxisPoint location, ModifierAxisPoint amplitude, ModifierAxisPoint cycle, ModifierAxisPoint noise, float noiseMix );
};

SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::makeAxisPoint( float height, float u, float v )
{
    ModifierAxisPoint location;
    location._height = height;
    location._u      = u;
    location._v      = v;
    return location;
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
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applySideShift( ModifierAxisPoint location, float shift, float directionDegree )
{
    const float       direction = directionDegree * kModifierDegreeToRadian;
    ModifierAxisPoint result    = location;
    result._u                   = location._u + shift * cos( direction );
    result._v                   = location._v + shift * sin( direction );
    return result;
}

/** @brief 범위 밖은 끝 접선을 따라 곧게 뻗는다 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyBend( ModifierAxisPoint location, float angleDegree, float directionDegree, float lowerLimit, float upperLimit, float lowerBound,
                                                                           float axisLength )
{
    const float       angle  = angleDegree * kModifierDegreeToRadian;
    ModifierAxisPoint result = location;
    if ( abs( angle ) >= kModifierEpsilon )
    {
        const float lower        = lowerBound + min( lowerLimit, upperLimit ) * axisLength;
        const float upper        = lowerBound + max( lowerLimit, upperLimit ) * axisLength;
        const float direction    = directionDegree * kModifierDegreeToRadian;
        const float cosDirection = cos( direction );
        const float sinDirection = sin( direction );
        const float bendX        = location._u * cosDirection + location._v * sinDirection; // 휘는 방향 성분
        const float sideY        = -location._u * sinDirection + location._v * cosDirection;
        const float clamped      = clamp( location._height, lower, upper );
        const float radius       = axisLength / angle;
        const float phi          = clamped / radius;
        const float cosPhi       = cos( phi );
        const float sinPhi       = sin( phi );
        const float extra        = location._height - clamped;
        const float newX         = radius - ( radius - bendX ) * cosPhi + extra * sinPhi;
        result._height           = ( radius - bendX ) * sinPhi + extra * cosPhi;
        result._u                = newX * cosDirection - sideY * sinDirection;
        result._v                = newX * sinDirection + sideY * cosDirection;
    }
    return result;
}

/** @brief 범위 밖은 끝의 각을 그대로 쓴다 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyTwist( ModifierAxisPoint location, float angleDegree, float lowerLimit, float upperLimit, float lowerBound, float axisLength )
{
    const float       angle  = angleDegree * kModifierDegreeToRadian;
    ModifierAxisPoint result = location;
    if ( abs( angle ) >= kModifierEpsilon )
    {
        const float lower  = lowerBound + min( lowerLimit, upperLimit ) * axisLength;
        const float upper  = lowerBound + max( lowerLimit, upperLimit ) * axisLength;
        const float height = clamp( location._height, lower, upper );
        const float phi    = angle * height / axisLength;
        const float cosPhi = cos( phi );
        const float sinPhi = sin( phi );
        result._u          = location._u * cosPhi - location._v * sinPhi;
        result._v          = location._u * sinPhi + location._v * cosPhi;
    }
    return result;
}

SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyTaper( ModifierAxisPoint location, float amount, float curve, float lowerBound, float axisLength )
{
    ModifierAxisPoint result = location;
    if ( abs( amount ) >= kModifierEpsilon )
    {
        const float fraction = saturate( MeshModifierMath::computeAxisFraction( location._height, lowerBound, axisLength ) );
        const float scale    = 1.0f + amount * pow( fraction, curve );
        result._u            = location._u * scale;
        result._v            = location._v * scale;
    }
    return result;
}

SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyStretch( ModifierAxisPoint location, float amount, float volume )
{
    const float       alongScale = 1.0f + amount;
    const float       sideScale  = pow( abs( alongScale ), -0.5f * volume ); // 배율은 양수다(양 ≥ -0.95) — abs 는 FXC X3571 을 막을 뿐 값을 바꾸지 않는다
    ModifierAxisPoint result;
    result._height = location._height * alongScale;
    result._u      = location._u * sideScale;
    result._v      = location._v * sideScale;
    return result;
}

/** @brief Wave(다음 축 좌표) · Ripple(주축에 수직인 평면의 거리) */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyWave( ModifierAxisPoint location, float amplitude, float wavelength, float phaseDegree, float decay, float speed, float time,
                                                                           bool bRadial )
{
    ModifierAxisPoint result = location;
    if ( abs( amplitude ) >= kModifierEpsilon )
    {
        const float distance = bRadial ? sqrt( location._u * location._u + location._v * location._v ) : location._u;
        const float phase    = ( phaseDegree + speed * time ) * kModifierDegreeToRadian;
        const float angle    = kModifierTwoPi * distance / wavelength + phase;
        result._height       = location._height + amplitude * sin( angle ) * exp( -decay * abs( distance ) );
    }
    return result;
}

SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyMelt( ModifierAxisPoint location, float amount, float spread, float lowerBound, float axisLength )
{
    ModifierAxisPoint result = location;
    if ( amount >= kModifierEpsilon )
    {
        const float fraction = saturate( MeshModifierMath::computeAxisFraction( location._height, lowerBound, axisLength ) );
        const float scale    = 1.0f + spread * amount * ( 1.0f - fraction );
        result._height       = lowerBound + ( location._height - lowerBound ) * ( 1.0f - amount );
        result._u            = location._u * scale;
        result._v            = location._v * scale;
    }
    return result;
}

/** @brief @p distance 는 기즈모 중심까지의 거리 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyPoke( ModifierAxisPoint location, float distance, float amount, float radius, float falloff )
{
    ModifierAxisPoint result = location;
    if ( abs( amount ) >= kModifierEpsilon && distance < radius )
    {
        const float ratio  = distance / radius;
        const float weight = pow( saturate( 1.0f - ratio * ratio ), falloff ); // 반지름 안이라 밑은 (0, 1] — saturate 는 FXC X3571 만 막는다
        result._height     = location._height + amount * weight;
    }
    return result;
}

/** @brief 법선 방향으로 sin(2π f u + 위상) · cos(2π f v + 위상) 만큼 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyDisplace( ModifierAxisPoint location, ModifierAxisPoint normal, float amount, float frequency, float phaseDegree )
{
    ModifierAxisPoint result = location;
    if ( abs( amount ) >= kModifierEpsilon )
    {
        const float scaledFrequency = kModifierTwoPi * frequency;
        const float phase           = phaseDegree * kModifierDegreeToRadian;
        const float offset          = amount * ( sin( scaledFrequency * location._u + phase ) * cos( scaledFrequency * location._v + phase ) );
        result._height              = location._height + normal._height * offset;
        result._u                   = location._u + normal._u * offset;
        result._v                   = location._v + normal._v * offset;
    }
    return result;
}

/** @brief @p distance 는 @p center 까지의 거리. 중심과 겹친 점은 방향이 없어 그대로 둔다 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyBubble( ModifierAxisPoint location, ModifierAxisPoint center, float distance, float strength, float radius )
{
    ModifierAxisPoint result = location;
    if ( abs( strength ) >= kModifierEpsilon && radius >= kModifierEpsilon && distance < radius && distance >= kModifierEpsilon )
    {
        const float ratio   = distance / radius;
        const float falloff = ( 1.0f - ratio * ratio ) * ( 1.0f - ratio * ratio );
        const float scale   = strength * falloff / distance;
        result._height      = location._height + ( location._height - center._height ) * scale;
        result._u           = location._u + ( location._u - center._u ) * scale;
        result._v           = location._v + ( location._v - center._v ) * scale;
    }
    return result;
}

SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyBulge( ModifierAxisPoint location, float amount, float curvature, float lowerLimit, float upperLimit, float lowerBound,
                                                                            float axisLength )
{
    const float       lower    = min( lowerLimit, upperLimit );
    const float       upper    = max( lowerLimit, upperLimit );
    const float       fraction = MeshModifierMath::computeAxisFraction( location._height, lowerBound, axisLength );
    ModifierAxisPoint result   = location;
    if ( abs( amount ) >= kModifierEpsilon && upper - lower >= kModifierEpsilon && fraction > lower && fraction < upper )
    {
        const float ratio   = ( fraction - lower ) / ( upper - lower );
        const float profile = 1.0f - pow( abs( 2.0f * ratio - 1.0f ), curvature );
        const float scale   = max( 1.0f + amount * profile, 0.0f );
        result._u           = location._u * scale;
        result._v           = location._v * scale;
    }
    return result;
}

/** @brief Cylindrify(@p distance 는 주축까지의 거리, 주축 성분은 그대로) · Globe(@p distance 는 원점까지의 거리) */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyRadius( ModifierAxisPoint location, float distance, float percent, float radius, bool bCylinder )
{
    ModifierAxisPoint result = location;
    if ( percent >= kModifierEpsilon && distance >= kModifierEpsilon )
    {
        const float scale = ( distance + ( radius - distance ) * percent ) / distance;
        result._height    = bCylinder ? location._height : location._height * scale;
        result._u         = location._u * scale;
        result._v         = location._v * scale;
    }
    return result;
}

/** @brief @p radialDistance 는 주축에 수직인 평면에서 중심까지의 거리 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyHump( ModifierAxisPoint location, float radialDistance, float height, float radius )
{
    ModifierAxisPoint result = location;
    if ( abs( height ) >= kModifierEpsilon && radius >= kModifierEpsilon )
    {
        const float ratio = radialDistance / radius;
        result._height    = location._height + height * exp( -ratio * ratio );
    }
    return result;
}

/** @brief @p radialDistance 는 주축까지의 거리. 거리는 0 아래로 내려가지 않는다 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyRadialSkew( ModifierAxisPoint location, float radialDistance, float angleDegree, float lowerBound )
{
    const float       angle  = angleDegree * kModifierDegreeToRadian;
    ModifierAxisPoint result = location;
    if ( abs( angle ) >= kModifierEpsilon && radialDistance >= kModifierEpsilon )
    {
        const float target = max( radialDistance + tan( angle ) * ( location._height - lowerBound ), 0.0f );
        const float scale  = target / radialDistance;
        result._u          = location._u * scale;
        result._v          = location._v * scale;
    }
    return result;
}

/** @brief 범위 폭이 0 이면 범위 아래 0 · 위 1 의 계단이다 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applySkew( ModifierAxisPoint location, float amount, float directionDegree, float lowerLimit, float upperLimit, float lowerBound,
                                                                           float axisLength )
{
    ModifierAxisPoint result = location;
    if ( abs( amount ) >= kModifierEpsilon )
    {
        const float lower    = min( lowerLimit, upperLimit );
        const float upper    = max( lowerLimit, upperLimit );
        const float fraction = MeshModifierMath::computeAxisFraction( location._height, lowerBound, axisLength );
        const float ratio    = upper - lower < kModifierEpsilon ? ( fraction >= lower ? 1.0f : 0.0f ) : saturate( ( fraction - lower ) / ( upper - lower ) );
        result               = MeshModifierMath::applySideShift( location, amount * ratio, directionDegree );
    }
    return result;
}

/** @brief 상자의 가장 긴 변의 절반 */
SW_SHADER_SHARED_DEFINITION float MeshModifierMath::computeSpherifyRadius( float sizeX, float sizeY, float sizeZ )
{
    return 0.5f * max( sizeX, max( sizeY, sizeZ ) );
}

/** @brief @p distance 는 상자 중심 @p center 까지의 거리 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applySpherify( ModifierAxisPoint location, ModifierAxisPoint center, float distance, float percent, float radius, bool bBoundsValid )
{
    ModifierAxisPoint result = location;
    if ( percent >= kModifierEpsilon && bBoundsValid && radius >= kModifierEpsilon && distance >= kModifierEpsilon )
    {
        const float scale = ( distance + ( radius - distance ) * percent ) / distance;
        result._height    = center._height + ( location._height - center._height ) * scale;
        result._u         = center._u + ( location._u - center._u ) * scale;
        result._v         = center._v + ( location._v - center._v ) * scale;
    }
    return result;
}

/** @brief 주축 배율 a = max(1 - 양, 0.1), 직교 배율 = 1 + 보존 · (1/√a - 1) */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applySqueeze( ModifierAxisPoint location, float amount, float preserve )
{
    ModifierAxisPoint result = location;
    if ( abs( amount ) >= kModifierEpsilon )
    {
        const float axisScale   = max( 1.0f - amount, 0.1f );
        const float radialScale = 1.0f + preserve * ( 1.0f / sqrt( axisScale ) - 1.0f );
        result._height          = location._height * axisScale;
        result._u               = location._u * radialScale;
        result._v               = location._v * radialScale;
    }
    return result;
}

SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applySinusCurve( ModifierAxisPoint location, float amplitude, float frequency, float phaseDegree, float directionDegree,
                                                                                 float lowerBound, float axisLength )
{
    ModifierAxisPoint result = location;
    if ( abs( amplitude ) >= kModifierEpsilon )
    {
        const float fraction = MeshModifierMath::computeAxisFraction( location._height, lowerBound, axisLength );
        const float shift    = amplitude * sin( kModifierTwoPi * frequency * fraction + phaseDegree * kModifierDegreeToRadian );
        result               = MeshModifierMath::applySideShift( location, shift, directionDegree );
    }
    return result;
}

/** @brief 시작선 위를 반지름 원통에 감는다. 다 말린 뒤는 끝 접선을 따라 곧게 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyRolled( ModifierAxisPoint location, float radius, float startLimit, float turns, float directionDegree, float lowerBound,
                                                                             float axisLength )
{
    const float       start  = lowerBound + startLimit * axisLength;
    ModifierAxisPoint result = location;
    if ( radius >= kModifierEpsilon && turns >= kModifierEpsilon && location._height > start )
    {
        const float direction    = directionDegree * kModifierDegreeToRadian;
        const float cosDirection = cos( direction );
        const float sinDirection = sin( direction );
        const float rollX        = location._u * cosDirection + location._v * sinDirection; // 말리는 방향 성분
        const float sideY        = -location._u * sinDirection + location._v * cosDirection;
        const float arc          = location._height - start;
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
SW_SHADER_SHARED_DEFINITION float MeshModifierMath::computeSimpleModComponent( float coordinate, float offset, float linearFactor, float quadratic )
{
    return coordinate + ( offset + linearFactor * coordinate + quadratic * coordinate * coordinate );
}

SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applySimpleMod( ModifierAxisPoint location, ModifierAxisPoint offset, ModifierAxisPoint linearFactor, ModifierAxisPoint quadratic )
{
    ModifierAxisPoint result;
    result._height = MeshModifierMath::computeSimpleModComponent( location._height, offset._height, linearFactor._height, quadratic._height );
    result._u      = MeshModifierMath::computeSimpleModComponent( location._u, offset._u, linearFactor._u, quadratic._u );
    result._v      = MeshModifierMath::computeSimpleModComponent( location._v, offset._v, linearFactor._v, quadratic._v );
    return result;
}

/** @brief @p noise 는 값 노이즈 벡터(-1 ~ 1), @p strength 는 축별 세기 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyNoise( ModifierAxisPoint location, ModifierAxisPoint noise, ModifierAxisPoint strength, float amplitude )
{
    ModifierAxisPoint result = location;
    if ( amplitude >= kModifierEpsilon )
    {
        result._height = location._height + noise._height * strength._height * amplitude;
        result._u      = location._u + noise._u * strength._u * amplitude;
        result._v      = location._v + noise._v * strength._v * amplitude;
    }
    return result;
}

/** @brief 노이즈 벡터와 법선 방향 노이즈(@p noiseAlongNormal = 노이즈 벡터의 x)를 법선 섞기 비율로 섞는다 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyCrumple( ModifierAxisPoint location, ModifierAxisPoint normal, ModifierAxisPoint noise, float noiseAlongNormal, float amplitude,
                                                                              float normalBlend )
{
    ModifierAxisPoint result = location;
    if ( amplitude >= kModifierEpsilon )
    {
        const float blend = saturate( normalBlend );
        result._height    = location._height + ( noise._height * ( 1.0f - blend ) + normal._height * noiseAlongNormal * blend ) * amplitude;
        result._u         = location._u + ( noise._u * ( 1.0f - blend ) + normal._u * noiseAlongNormal * blend ) * amplitude;
        result._v         = location._v + ( noise._v * ( 1.0f - blend ) + normal._v * noiseAlongNormal * blend ) * amplitude;
    }
    return result;
}

/** @brief 파면(속도 · 시간)이 닿은 점만 움직인다. 반경 감쇠는 반경이 0 이면 1 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyDynamicRipple( ModifierAxisPoint location, float amplitude, float wavelength, float speed, float damping, float radiusLimit,
                                                                                    float time )
{
    const float       clampedTime = max( time, 0.0f );
    const float       radius      = sqrt( location._u * location._u + location._v * location._v );
    const float       front       = speed * clampedTime;
    ModifierAxisPoint result      = location;
    if ( abs( amplitude ) >= kModifierEpsilon && radius <= front )
    {
        const float falloff = radiusLimit > kModifierEpsilon ? saturate( 1.0f - radius / radiusLimit ) : 1.0f;
        const float angle   = kModifierTwoPi * ( radius - front ) / max( wavelength, 0.001f );
        result._height      = location._height + amplitude * sin( angle ) * exp( -damping * clampedTime ) * falloff;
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
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyTreeBend( ModifierAxisPoint location, ModifierAxisPoint wind, float windLength, float strength, float sway, float frequency,
                                                                               float rootHeight, float lowerBound, float axisLength, float time, bool bBoundsValid )
{
    const float       height = location._height - ( lowerBound + rootHeight );
    ModifierAxisPoint result = location;
    if ( abs( strength ) >= kModifierEpsilon && bBoundsValid && windLength >= kModifierEpsilon && height > 0.0f )
    {
        const float inverseLength = 1.0f / windLength;
        const float ratio         = height / axisLength;
        const float swayScale     = 1.0f + sway * sin( kModifierTwoPi * frequency * time );
        const float scale         = strength * swayScale * ratio * ratio;
        result._u                 = location._u + wind._u * inverseLength * scale;
        result._v                 = location._v + wind._v * inverseLength * scale;
    }
    return result;
}

SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyVertNoise( ModifierAxisPoint location, ModifierAxisPoint normal, float noiseValue, float amplitude )
{
    ModifierAxisPoint result = location;
    if ( abs( amplitude ) >= kModifierEpsilon )
    {
        const float offset = noiseValue * amplitude;
        result._height     = location._height + normal._height * offset;
        result._u          = location._u + normal._u * offset;
        result._v          = location._v + normal._v * offset;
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
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyDisplaceLimits( ModifierAxisPoint location, ModifierAxisPoint low, ModifierAxisPoint high, float length, float radius, int mode )
{
    ModifierAxisPoint result = location;
    if ( mode == 1 )
    {
        result._height = clamp( location._height, min( low._height, high._height ), max( low._height, high._height ) );
        result._u      = clamp( location._u, min( low._u, high._u ), max( low._u, high._u ) );
        result._v      = clamp( location._v, min( low._v, high._v ), max( low._v, high._v ) );
    }
    else if ( mode == 2 && length > radius && length >= kModifierEpsilon )
    {
        const float scale = radius / length;
        result._height    = location._height * scale;
        result._u         = location._u * scale;
        result._v         = location._v * scale;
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

/** @brief 곡선을 kModifierBezierSegmentCount 개 선분으로 나눠 @p location 에 가장 가까운 점을 찾는다 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::findClosestOnBezier( ModifierAxisPoint location, ModifierAxisPoint p0, ModifierAxisPoint p1, ModifierAxisPoint p2,
                                                                                     ModifierAxisPoint p3 )
{
    ModifierAxisPoint previous     = p0;
    ModifierAxisPoint best         = p0;
    const float       startH       = p0._height - location._height;
    const float       startU       = p0._u - location._u;
    const float       startV       = p0._v - location._v;
    float             bestDistance = startH * startH + startU * startU + startV * startV;
    for ( uint segment = 1u; segment <= kModifierBezierSegmentCount; ++segment )
    {
        const ModifierAxisPoint current    = MeshModifierMath::evaluateBezier( p0, p1, p2, p3, (float)segment / (float)kModifierBezierSegmentCount );
        const float             edgeH      = current._height - previous._height;
        const float             edgeU      = current._u - previous._u;
        const float             edgeV      = current._v - previous._v;
        const float             edgeLength = edgeH * edgeH + edgeU * edgeU + edgeV * edgeV;
        const float             along      = ( location._height - previous._height ) * edgeH + ( location._u - previous._u ) * edgeU + ( location._v - previous._v ) * edgeV;
        const float             ratio      = edgeLength > kModifierEpsilon ? saturate( along / edgeLength ) : 0.0f;
        const ModifierAxisPoint candidate  = MeshModifierMath::makeAxisPoint( previous._height + edgeH * ratio, previous._u + edgeU * ratio, previous._v + edgeV * ratio );
        const float             deltaH     = candidate._height - location._height;
        const float             deltaU     = candidate._u - location._u;
        const float             deltaV     = candidate._v - location._v;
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
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyAttractor( ModifierAxisPoint location, ModifierAxisPoint closest, float distance, float strength, float radius, float falloff )
{
    ModifierAxisPoint result = location;
    if ( strength > kModifierEpsilon && distance < radius )
    {
        const float weight = saturate( strength * pow( saturate( 1.0f - distance / radius ), falloff ) ); // 반지름 안이라 밑은 (0, 1] — saturate 는 FXC X3571 만 막는다
        result._height     = location._height + ( closest._height - location._height ) * weight;
        result._u          = location._u + ( closest._u - location._u ) * weight;
        result._v          = location._v + ( closest._v - location._v ) * weight;
    }
    return result;
}

SW_SHADER_SHARED_DEFINITION float MeshModifierMath::getComponent( ModifierAxisPoint location, uint index )
{
    return index == 0u ? location._height : ( index == 1u ? location._u : location._v );
}

SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::setComponent( ModifierAxisPoint location, uint index, float value )
{
    ModifierAxisPoint result = location;
    result._height           = index == 0u ? value : location._height;
    result._u                = index == 1u ? value : location._u;
    result._v                = index == 2u ? value : location._v;
    return result;
}

SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::addScaled( ModifierAxisPoint location, ModifierAxisPoint direction, float amount )
{
    ModifierAxisPoint result;
    result._height = location._height + direction._height * amount;
    result._u      = location._u + direction._u * amount;
    result._v      = location._v + direction._v * amount;
    return result;
}

/** @brief 성분마다 위치 · 균일 배율 · 축별 배율 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyScale( ModifierAxisPoint location, float uniformScale, ModifierAxisPoint axisScale )
{
    ModifierAxisPoint result;
    result._height = location._height * uniformScale * axisScale._height;
    result._u      = location._u * uniformScale * axisScale._u;
    result._v      = location._v * uniformScale * axisScale._v;
    return result;
}

SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyPivotAdjust( ModifierAxisPoint location, ModifierAxisPoint offset )
{
    ModifierAxisPoint result;
    result._height = location._height - offset._height;
    result._u      = location._u - offset._u;
    result._v      = location._v - offset._v;
    return result;
}

/** @brief 주축 밀림 = 양 · w, 단면 배율 = 1/√(1 + |양 · w| / L). @p weight 는 감쇠 곡선 값(CPU 는 키, GPU 는 표본) */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyRubber( ModifierAxisPoint location, float amount, float weight, float axisLength )
{
    ModifierAxisPoint result = location;
    if ( abs( amount ) >= kModifierEpsilon )
    {
        const float thinning = 1.0f / sqrt( 1.0f + abs( amount * weight ) / axisLength );
        result._height       = location._height + amount * weight;
        result._u            = location._u * thinning;
        result._v            = location._v * thinning;
    }
    return result;
}

/** @brief 단면 두 성분을 @p scale 로 키우고 주축을 도는 방향(도)으로 @p offset 만큼 민다. @p scale · @p offset 은 곡선 값에서 낸다 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyCurveDeform( ModifierAxisPoint location, float scale, float offset, float directionDegree )
{
    const float       direction = directionDegree * kModifierDegreeToRadian;
    ModifierAxisPoint result    = location;
    result._u                   = location._u * scale + offset * cos( direction );
    result._v                   = location._v * scale + offset * sin( direction );
    return result;
}

/** @brief Curve Sculpt — 주축에서 떨어진 거리 / 단면 반폭(큰 쪽), [0, 1] 로 자른다 */
SW_SHADER_SHARED_DEFINITION float MeshModifierMath::computeSculptRatio( float coordinateU, float coordinateV, float sizeU, float sizeV )
{
    const float halfSize = 0.5f * max( sizeU, sizeV );
    const float radius   = halfSize > kModifierEpsilon ? halfSize : 1.0f;
    return saturate( sqrt( coordinateU * coordinateU + coordinateV * coordinateV ) / radius );
}

/** @brief Curve Sculpt Layered — 상자 비율 좌표 */
SW_SHADER_SHARED_DEFINITION float MeshModifierMath::computeSculptLayerRatio( float coordinate, float lowerBound, float size )
{
    return ( coordinate - lowerBound ) / max( size, kModifierEpsilon );
}

/** @brief 층 중심까지의 거리 / 층 반경 */
SW_SHADER_SHARED_DEFINITION float MeshModifierMath::computeSculptLayerDistance( float ratioU, float ratioV, float layerU, float layerV, float radius )
{
    const float deltaU = ratioU - layerU;
    const float deltaV = ratioV - layerV;
    return sqrt( deltaU * deltaU + deltaV * deltaV ) / max( radius, kModifierEpsilon );
}

/** @brief 반경이 있고 거리 비율이 1 안인 층만 높이 × 낙하 곡선 값을 더한다 */
SW_SHADER_SHARED_DEFINITION float MeshModifierMath::addSculptLayerHeight( float height, float radius, float distance, float layerHeight, float curveValue )
{
    return radius > kModifierEpsilon && distance < 1.0f ? height + layerHeight * curveValue : height;
}

/** @brief 텍스처 값 - 중간값을 법선으로 양만큼 민다. 표본을 얻지 못했거나 양이 0 이면 그대로 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyTextureDisplace( ModifierAxisPoint location, ModifierAxisPoint normal, float amount, float value, float midLevel,
                                                                                      bool bSampled )
{
    ModifierAxisPoint result = location;
    if ( abs( amount ) >= kModifierEpsilon && bSampled )
        result = MeshModifierMath::addScaled( location, normal, amount * ( value - midLevel ) );
    return result;
}

/** @brief 경로 호 길이 자리 — 반복이면 [0, 길이) 로 감는다 */
SW_SHADER_SHARED_DEFINITION float MeshModifierMath::computePathAlong( float distance, float length, bool bLoop )
{
    return bLoop ? distance - floor( distance / length ) * length : distance;
}

/** @brief Rope Deform — 주축 비율을 경로 [시작, 끝] 비율로 옮긴 호 길이 */
SW_SHADER_SHARED_DEFINITION float MeshModifierMath::computeRopeDistance( float start, float end, float fraction, float length )
{
    return ( start + ( end - start ) * fraction ) * length;
}

/** @brief Path Deform 은 @p slide 가 경로 길이 비율, World Path Deform 은 거리다 */
SW_SHADER_SHARED_DEFINITION float MeshModifierMath::computePathDistance( float height, float stretch, float slide, float length, bool bWorld )
{
    return ( bWorld ? slide : slide * length ) + height * stretch;
}

/** @brief 단면 (u, v) 를 회전 + 비틀기 · 주축 비율(도)만큼 돌린다 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyPathRoll( ModifierAxisPoint location, float rotateDegree, float twistDegree, float fraction )
{
    const float       radian = ( rotateDegree + twistDegree * fraction ) * kModifierDegreeToRadian;
    const float       cosine = cos( radian );
    const float       sine   = sin( radian );
    ModifierAxisPoint result = location;
    result._u                = location._u * cosine - location._v * sine;
    result._v                = location._u * sine + location._v * cosine;
    return result;
}

/** @brief Hit Deform 충돌점 하나 — 반경 안이면 방향(단위) × 세기 × (1 - d / 반경)^(1 + 감쇠) 를 더한다 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::addHitOffset( ModifierAxisPoint offset, ModifierAxisPoint direction, float distance, float radius, float strength,
                                                                              float falloff )
{
    const float       absoluteRadius = abs( radius );
    ModifierAxisPoint result         = offset;
    if ( absoluteRadius >= kModifierEpsilon && distance < absoluteRadius )
    {
        const float exponent = 1.0f + max( falloff, 0.0f );
        result               = MeshModifierMath::addScaled( offset, direction, strength * pow( saturate( 1.0f - distance / absoluteRadius ), exponent ) ); // 반지름 안이라 밑은 (0, 1]
    }
    return result;
}

/** @brief Collision Deform 구 — 반지름 안이면 중심에서 @p direction(중심 → 점 단위, 겹치면 +Y) 으로 반지름 자리 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::pushOutOfSphere( ModifierAxisPoint location, ModifierAxisPoint center, ModifierAxisPoint direction, float distance, float radius )
{
    ModifierAxisPoint result = location; // HLSL 삼항은 구조체를 고르지 못한다
    if ( ( distance >= radius ) == false )
        result = MeshModifierMath::addScaled( center, direction, radius );
    return result;
}

/** @brief Collision Deform 상자 — 안이면 가장 얕은 축의 면으로 민다. 한 축이라도 밖이면 그대로 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::pushOutOfBox( ModifierAxisPoint location, ModifierAxisPoint center, ModifierAxisPoint halfSize )
{
    float bestDepth = 3.0e38f;
    uint  bestAxis  = 0u;
    bool  bOutside  = false;
    for ( uint axis = 0u; axis < 3u; ++axis )
    {
        const float depth = MeshModifierMath::getComponent( halfSize, axis ) - abs( MeshModifierMath::getComponent( location, axis ) - MeshModifierMath::getComponent( center, axis ) );
        bOutside          = bOutside || depth <= 0.0f;
        if ( depth < bestDepth )
        {
            bestDepth = depth;
            bestAxis  = axis;
        }
    }
    const float       local  = MeshModifierMath::getComponent( location, bestAxis ) - MeshModifierMath::getComponent( center, bestAxis );
    const float       sign   = local >= 0.0f ? 1.0f : -1.0f;
    ModifierAxisPoint result = location;
    if ( bOutside == false )
        result = MeshModifierMath::setComponent( location, bestAxis, MeshModifierMath::getComponent( center, bestAxis ) + sign * MeshModifierMath::getComponent( halfSize, bestAxis ) );
    return result;
}

/** @brief Collision Deform 평면 — 법선(단위) 쪽 거리가 여유보다 작으면 여유 자리로 올린다 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::pushOutOfPlane( ModifierAxisPoint location, ModifierAxisPoint normal, float distance, float margin )
{
    ModifierAxisPoint result = location; // HLSL 삼항은 구조체를 고르지 못한다
    if ( ( distance >= margin ) == false )
        result = MeshModifierMath::addScaled( location, normal, margin - distance );
    return result;
}

/** @brief 밀어낸 자리로 @p keep(= 1 - 부드러움) 만큼 옮긴다 */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::blendCollision( ModifierAxisPoint location, ModifierAxisPoint target, float keep )
{
    ModifierAxisPoint result;
    result._height = location._height + ( target._height - location._height ) * keep;
    result._u      = location._u + ( target._u - location._u ) * keep;
    result._v      = location._v + ( target._v - location._v ) * keep;
    return result;
}

/** @brief Lattice · FFD2D — 격자 상자 안의 정규 좌표. 쓰지 않는 축은 0 */
SW_SHADER_SHARED_DEFINITION float MeshModifierMath::computeLatticeFraction( float coordinate, float boxMin, float size, bool bUse )
{
    return bUse ? ( coordinate - boxMin ) / size : 0.0f;
}

/** @brief Lattice — 옮긴 정규 좌표를 상자 좌표로 되돌린다. 폭이 0 인 축은 원래 좌표 */
SW_SHADER_SHARED_DEFINITION float MeshModifierMath::computeLatticeCoordinate( float moved, float boxMin, float size, float coordinate )
{
    return size > kModifierEpsilon ? boxMin + moved * size : coordinate;
}

/** @brief FFD2D — 상자 비율 이동량을 더한다. 쓰지 않는 축은 원래 좌표 */
SW_SHADER_SHARED_DEFINITION float MeshModifierMath::computeFFDCoordinate( float coordinate, float delta, float size, bool bUse )
{
    return bUse ? coordinate + delta * size : coordinate;
}

/** @brief Vertex Anim — 축마다 위상을 1/4 주기씩 어긋낸 주기 */
SW_SHADER_SHARED_DEFINITION float MeshModifierMath::computeVertexAnimCycle( float time, float speed, float phase, uint axis )
{
    return ( time * speed + phase ) + (float)axis * 0.25f;
}

/** @brief 축마다 진폭 × (사인 → 노이즈 섞기). @p cycle · @p noise 는 축마다의 주기와 값 노이즈(커널은 층이 달라 언어마다 있다) */
SW_SHADER_SHARED_DEFINITION ModifierAxisPoint MeshModifierMath::applyVertexAnim( ModifierAxisPoint location, ModifierAxisPoint amplitude, ModifierAxisPoint cycle, ModifierAxisPoint noise,
                                                                                 float noiseMix )
{
    const float       lengthSquared = amplitude._height * amplitude._height + amplitude._u * amplitude._u + amplitude._v * amplitude._v;
    ModifierAxisPoint result        = location;
    if ( lengthSquared >= kModifierEpsilon * kModifierEpsilon )
    {
        const float sineHeight = sin( kModifierTwoPi * cycle._height );
        const float sineU      = sin( kModifierTwoPi * cycle._u );
        const float sineV      = sin( kModifierTwoPi * cycle._v );
        result._height         = location._height + amplitude._height * ( sineHeight + ( noise._height - sineHeight ) * noiseMix );
        result._u              = location._u + amplitude._u * ( sineU + ( noise._u - sineU ) * noiseMix );
        result._v              = location._v + amplitude._v * ( sineV + ( noise._v - sineV ) * noiseMix );
    }
    return result;
}

SW_SHADER_SHARED_END

#endif // SW_ENGINE_MESHMODIFIERMATH_HLSLI
