/**
 * vfx_module_math.hlsli: 입자 방출기 모듈(생성 모양 · 회전 · 항력 · 컬 노이즈 난류 · 튀기)의 식 한 벌. GPU 시뮬레이션(vfx_simulate.hlsl)과 CPU 시뮬레이션이 **같은 파일**을 컴파일한다.
 *
 * 셰이더는 vfx_simulate.hlsl 이, C++ 는 VFXEffectDef.cpp · VFXCPUSimulation.cpp · 테스트가 include 한다.
 * 두 벌로 두면 CPU 방출기와 GPU 방출기가 같은 데이터에서 다른 입자를 낸다. 모양 번호와 매개변수 행 번호는 vfx_simulate.hlsli 에 있고 이 파일이 함께 읽는다.
 * 두 언어가 함께 받는 모양만 쓴다(shading_math.hlsli 와 같은 길):
 *   - 벡터는 `VFXModuleVector`(칸 `_x` · `_y` · `_z`)다. C++ 에서는 `sw::float3` 의 별칭이라 변환이 없고, 셰이더에서는 같은 칸을 가진 구조체라 float3 로 옮겨 쓴다.
 *     스위즐 · 벡터 연산자 · `out` 을 쓰지 않는다. 결과가 둘이면 구조체(`VFXSpawnSample`)로 돌려준다.
 *   - 내장 함수는 C++ 쪽 `sw::shadermath`(ShaderInterop.h)가 같은 이름을 둔 것만 쓴다(`sqrt` · `pow` · `cos` · `sin` · `floor` · `max`).
 *   - 두 언어 갈래(`SW_SHADER_SHARED_DEFINITION` · 네임스페이스)는 shader_shared.hlsli 가 고른다.
 *   - C++ 는 이 파일을 바로 include 한다. float3 · 내장 함수의 C++ 판은 shader_shared.hlsli 가 읽는다.
 * 비교(기억에 의존): 언리얼 Niagara 는 모듈 HLSL 을 CPU VM 으로도 돌려 한 글을 두 곳에서 쓴다. 이 엔진은 VM 이 없어 두 컴파일러가 같은 글을 읽는다.
 */

#ifndef SW_ENGINE_VFXMODULEMATH_HLSLI
#define SW_ENGINE_VFXMODULEMATH_HLSLI

#include "shared/common/hash.hlsli"
#include "shared/common/shader_shared.hlsli"
#include "shared/effects/vfx_simulate.hlsli"

SW_SHADER_SHARED_BEGIN
#if defined( __cplusplus )
using VFXModuleVector = ::sw::float3;
#else
struct VFXModuleVector
{
    float _x;
    float _y;
    float _z;
};
#endif

// 부피가 고르게 차는 거리 비율의 차원. 원판은 넓이(2), 구 · 원뿔은 부피(3).
static const float kVFXCircleDimension = 2.0f;
static const float kVFXVolumeDimension = 3.0f;
// 격자 해시의 채널 곱수. 좌표 곱수는 타일 해시와 같은 kTileHash*(hash.hlsli)다.
static const uint kVFXHashMultiplierChannel = 0x165667B1u;
// 3 차 smoothstep 3t² - 2t³ 의 계수. 기울기 6t(1 - t) 는 두 계수의 곱 × t(1 - t) 다.
static const float kVFXFadeSquareCoefficient = 3.0f;
static const float kVFXFadeCubeCoefficient   = 2.0f;

/** @brief 생성 모양이 고른 방출기 공간의 자리와 바깥쪽 방향(길이 1, 방향이 없으면 0)입니다. */
struct VFXSpawnSample
{
    VFXModuleVector _offset;
    VFXModuleVector _direction;
};

/**
 * @brief 힘장 원천 하나입니다(월드 공간). 지역 물리 필드 · 방사형 충격이 게시하고(`ForceFieldSubsystem`) 입자 · 천이 읽는다.
 * @details 세기 · 흐름은 깊이(0 = 가장자리, 1 = 중심) 0 · 0.5 · 1 의 값(x · y · z)이고 그 사이는 직선이다 — 데이터의 식(`6 * zoneDepth01`)은 GPU 가 풀 수 없어 게시할 때 찍는다.
 *        shortcut: 상자는 월드 축에 맞춘다(볼륨 회전을 보지 않는다). 회전한 상자 지역이 입자를 밀어야 하면 축 둘을 더한다.
 */
struct VFXForceField
{
    VFXModuleVector _center;
    uint            _direction;   // SW_VFX_FIELD_DIRECTION_*
    VFXModuleVector _halfExtents; // 구 · 원기둥의 반지름은 x, 원기둥의 반 높이는 y
    uint            _shape;       // SW_VFX_FIELD_SHAPE_*
    VFXModuleVector _axis;        // Uniform 의 방향(단위)
    float           _drag;        // 흐름과의 속도 차를 줄이는 비율(1/s)
    VFXModuleVector _strength;    // 가속(m/s2)
    float           _gravityScale;
    VFXModuleVector _flow; // 흐름 속도(m/s)
    float           _padding;
};

/** @brief 군집 입자 하나가 이웃에게서 모은 합입니다(`addBoidNeighbor`). */
struct VFXBoidSum
{
    VFXModuleVector _away;     // 분리 반지름 안 이웃에서 멀어지는 방향의 합(가까울수록 크다)
    float           _count;    // 이웃 수
    VFXModuleVector _velocity; // 이웃 속도의 합
    VFXModuleVector _position; // 이웃 위치의 합
};

struct VFXModuleMath
{
    // --- 군집(VFXBoidsDef, GPU 전용) ---
    static VFXBoidSum makeBoidSum();
    /// 이웃 반지름 안(자기 자신 제외 — 거리 0 은 세지 않는다)이면 합에 더합니다.
    static VFXBoidSum addBoidNeighbor( VFXBoidSum sum, VFXModuleVector position, VFXModuleVector otherPosition, VFXModuleVector otherVelocity, float neighborRadius, float separationRadius );
    /// 분리 · 정렬 · 응집 가속(m/s2)입니다. 이웃이 없으면 0 입니다.
    static VFXModuleVector computeBoidSteering( VFXBoidSum sum, VFXModuleVector position, VFXModuleVector velocity, float separationWeight, float alignmentWeight, float cohesionWeight );
    /// 구 장애물(@p radius > 0)에서 밀어내는 가속입니다. 구 표면의 두 배 거리부터 직선으로 커집니다.
    static VFXModuleVector computeAvoidance( VFXModuleVector position, VFXModuleVector center, float radius, float weight );
    /// 격자 칸의 해시 번호(0 ~ @p cellCount - 1, 2 의 거듭제곱)입니다.
    static uint hashBoidCell( int cellX, int cellY, int cellZ, uint cellCount );
    /// 임시 목록의 @p candidate 가 @p self 보다 앞 번호면 지금까지의 @p lower 와 견줘 큰 쪽입니다(셋 다 입자 번호 + 1, 0 은 없음).
    /// 목록을 어느 순서로 훑어도 끝 값은 @p self 바로 앞 번호라, 원자 교환으로 엮은 목록에서 번호 내림차순 목록을 얻는다.
    static uint pickBoidLower( uint lower, uint candidate, uint self );
    /// 속력을 @p maxSpeed 로 자릅니다(0 이하면 그대로).
    static VFXModuleVector clampSpeed( VFXModuleVector velocity, float maxSpeed );

    static VFXModuleVector makeVector( float x, float y, float z );
    /// `from + ( to - from ) * ratio`(MathUtil::lerpDelta 와 같은 식). 내장 lerp 는 컴파일러마다 식이 달라 CPU 와 비트가 갈릴 수 있어 식을 적는다.
    static float interpolate( float from, float to, float ratio );
    /// 길이가 0 이면 0 인 정규화(HLSL normalize 는 0 에서 NaN 이다).
    static VFXModuleVector normalizeOrZero( VFXModuleVector value );

    // --- 생성 모양(VFXSpawnShapeDef) ---
    /// 안쪽 비율 @p inner(0 ~ 1)부터 바깥까지 부피가 고르게 차는 거리 비율(@p power 는 차원, 원판 2 · 구 3).
    static float computeRadiusRatio( float inner, float unit, float power );
    /// 난수 u0 ~ u2([0, 1))로 고른 자리. 원판은 u2 를 쓰지 않지만 부르는 쪽은 늘 셋을 뽑는다(뒤 모듈의 수열이 모양과 무관하다).
    static VFXSpawnSample computeSpawnOffset( uint shapeType, VFXModuleVector halfExtents, float radius, float radiusThickness, float coneAngle, float u0, float u1, float u2 );

    // --- 회전(VFXRotationDef) ---
    /// 그릴 때의 각. 태어날 때의 각 + 각속도 × 나이이고 감쇠는 없다.
    static float computeRotationAngle( float birthAngle, float angularVelocity, float age );

    // --- 힘(VFXForceDef) ---
    /// 단계 하나의 항력 배율(0 ~ 1). 한 단계에 다 멈춰도 뒤로 가지 않는다.
    static float computeDragFactor( float drag, float stepSeconds );
    /// 격자 칸 · 채널의 값 노이즈 높이([-1, 1)). 32 비트 정수 식이라 CPU 와 GPU 가 비트까지 같다. 음수 칸은 비트 그대로 쓴다.
    static float hashLatticeValue( int cellX, int cellY, int cellZ, uint channel );
    /// 값 노이즈 채널 하나의 해석 기울기.
    static VFXModuleVector sampleNoiseGradient( VFXModuleVector position, uint channel );
    /// 세 채널 퍼텐셜의 컬 × 세기. 발산이 없어 입자가 한곳에 모이지 않는다. 주파수는 읽는 자리에만 곱한다. 세기가 0 이면 부르는 쪽이 건너뛴다.
    static VFXModuleVector computeTurbulence( VFXModuleVector position, float strength, float frequency );

    // --- 충돌(VFXCollisionDef) ---
    /// 튀긴 속도. 법선 성분은 뒤집어 반발 계수만큼, 접선 성분은 마찰만큼 줄인다. @p normal 은 길이 1 이다.
    static VFXModuleVector computeBounceVelocity( VFXModuleVector velocity, VFXModuleVector normal, float restitution, float friction );

    // --- 힘장 · 바람 ---
    /// 힘장 안 깊이([0, 1])입니다. 밖이면 -1. `ZoneVolumeComponent::trySampleInWorld` 와 같은 정의다.
    static float computeFieldDepth( VFXForceField field, VFXModuleVector position );
    /// 그 자리의 방향(길이 1 또는 0)입니다. 중심으로 · 회전은 수평, 방사형 바깥은 3 차원이다.
    static VFXModuleVector computeFieldDirection( VFXForceField field, VFXModuleVector position );
    static float           sampleDepthSamples( VFXModuleVector samples, float depth );
    /// 단계 하나의 힘장을 월드 속도에 더합니다. @p scale 은 받는 쪽의 배율, @p gravity 는 받는 쪽의 중력 가속이다(힘장의 중력 배율 차이만 더한다).
    static VFXModuleVector applyField( VFXForceField field, VFXModuleVector position, VFXModuleVector velocity, VFXModuleVector gravity, float scale, float stepSeconds );
    /// 속도를 바람 속도로 끈다(@p response 는 1/s, 한 단계에 바람을 넘지 않는다).
    static VFXModuleVector applyWind( VFXModuleVector velocity, VFXModuleVector windVelocity, float response, float stepSeconds );
};

SW_SHADER_SHARED_DEFINITION VFXBoidSum VFXModuleMath::makeBoidSum()
{
    VFXBoidSum sum;
    sum._away     = makeVector( 0.0f, 0.0f, 0.0f );
    sum._count    = 0.0f;
    sum._velocity = makeVector( 0.0f, 0.0f, 0.0f );
    sum._position = makeVector( 0.0f, 0.0f, 0.0f );
    return sum;
}

SW_SHADER_SHARED_DEFINITION VFXBoidSum VFXModuleMath::addBoidNeighbor( VFXBoidSum sum, VFXModuleVector position, VFXModuleVector otherPosition, VFXModuleVector otherVelocity, float neighborRadius,
                                                                       float separationRadius )
{
    const float x            = position._x - otherPosition._x;
    const float y            = position._y - otherPosition._y;
    const float z            = position._z - otherPosition._z;
    const float distanceSq   = x * x + y * y + z * z;
    const bool  bNotNeighbor = distanceSq <= 0.0f || distanceSq > neighborRadius * neighborRadius;
    if ( bNotNeighbor )
        return sum;
    sum._count += 1.0f;
    sum._velocity        = makeVector( sum._velocity._x + otherVelocity._x, sum._velocity._y + otherVelocity._y, sum._velocity._z + otherVelocity._z );
    sum._position        = makeVector( sum._position._x + otherPosition._x, sum._position._y + otherPosition._y, sum._position._z + otherPosition._z );
    const float distance = sqrt( distanceSq );
    if ( distance < separationRadius )
    {
        const float scale = ( 1.0f - distance / separationRadius ) / distance;
        sum._away         = makeVector( sum._away._x + x * scale, sum._away._y + y * scale, sum._away._z + z * scale );
    }
    return sum;
}

SW_SHADER_SHARED_DEFINITION VFXModuleVector VFXModuleMath::computeBoidSteering( VFXBoidSum sum, VFXModuleVector position, VFXModuleVector velocity, float separationWeight, float alignmentWeight,
                                                                                float cohesionWeight )
{
    if ( sum._count <= 0.0f )
        return makeVector( 0.0f, 0.0f, 0.0f );
    const float inverse = 1.0f / sum._count;
    return makeVector(
        sum._away._x * separationWeight + ( sum._velocity._x * inverse - velocity._x ) * alignmentWeight + ( sum._position._x * inverse - position._x ) * cohesionWeight,
        sum._away._y * separationWeight + ( sum._velocity._y * inverse - velocity._y ) * alignmentWeight + ( sum._position._y * inverse - position._y ) * cohesionWeight,
        sum._away._z * separationWeight + ( sum._velocity._z * inverse - velocity._z ) * alignmentWeight + ( sum._position._z * inverse - position._z ) * cohesionWeight );
}

SW_SHADER_SHARED_DEFINITION VFXModuleVector VFXModuleMath::computeAvoidance( VFXModuleVector position, VFXModuleVector center, float radius, float weight )
{
    const float x        = position._x - center._x;
    const float y        = position._y - center._y;
    const float z        = position._z - center._z;
    const float distance = sqrt( x * x + y * y + z * z );
    const bool  bFar     = radius <= 0.0f || distance >= radius * 2.0f || distance <= 0.0f;
    if ( bFar )
        return makeVector( 0.0f, 0.0f, 0.0f );
    const float scale = weight * ( 2.0f - distance / radius ) / distance;
    return makeVector( x * scale, y * scale, z * scale );
}

SW_SHADER_SHARED_DEFINITION uint VFXModuleMath::hashBoidCell( int cellX, int cellY, int cellZ, uint cellCount )
{
    return HashMix::mix32( ( uint( cellX ) * kTileHashX ) ^ ( uint( cellY ) * kTileHashY ) ^ ( uint( cellZ ) * kTileHashZ ) ) & ( cellCount - 1u );
}

SW_SHADER_SHARED_DEFINITION uint VFXModuleMath::pickBoidLower( uint lower, uint candidate, uint self )
{
    const bool bCloser = candidate < self && candidate > lower;
    return bCloser ? candidate : lower;
}

SW_SHADER_SHARED_DEFINITION VFXModuleVector VFXModuleMath::clampSpeed( VFXModuleVector velocity, float maxSpeed )
{
    const float speedSq = velocity._x * velocity._x + velocity._y * velocity._y + velocity._z * velocity._z;
    const bool  bWithin = maxSpeed <= 0.0f || speedSq <= maxSpeed * maxSpeed;
    if ( bWithin )
        return velocity;
    const float scale = maxSpeed / sqrt( speedSq );
    return makeVector( velocity._x * scale, velocity._y * scale, velocity._z * scale );
}

SW_SHADER_SHARED_DEFINITION VFXModuleVector VFXModuleMath::makeVector( float x, float y, float z )
{
    VFXModuleVector result;
    result._x = x;
    result._y = y;
    result._z = z;
    return result;
}

SW_SHADER_SHARED_DEFINITION float VFXModuleMath::interpolate( float from, float to, float ratio )
{
    return from + ( to - from ) * ratio;
}

SW_SHADER_SHARED_DEFINITION VFXModuleVector VFXModuleMath::normalizeOrZero( VFXModuleVector value )
{
    const float lengthSquared = value._x * value._x + value._y * value._y + value._z * value._z;
    if ( lengthSquared <= 0.0f )
        return makeVector( 0.0f, 0.0f, 0.0f );
    const float inverseLength = 1.0f / sqrt( lengthSquared );
    return makeVector( value._x * inverseLength, value._y * inverseLength, value._z * inverseLength );
}

SW_SHADER_SHARED_DEFINITION float VFXModuleMath::computeRadiusRatio( float inner, float unit, float power )
{
    // 반지름 비율 · 단위 값은 0 이상이다 — max 는 FXC X3571(음수 밑의 pow)을 막을 뿐 값을 바꾸지 않는다(abs 는 C++ 다리 sw::shadermath 에 없다).
    return pow( max( interpolate( pow( max( inner, 0.0f ), power ), 1.0f, unit ), 0.0f ), 1.0f / power );
}

SW_SHADER_SHARED_DEFINITION VFXSpawnSample VFXModuleMath::computeSpawnOffset( uint shapeType, VFXModuleVector halfExtents, float radius, float radiusThickness, float coneAngle, float u0, float u1,
                                                                              float u2 )
{
    const float    inner = 1.0f - radiusThickness;
    VFXSpawnSample sample;
    if ( shapeType == SW_VFX_SPAWN_SHAPE_SPHERE || shapeType == SW_VFX_SPAWN_SHAPE_CONE )
    {
        // 구는 높이를, 원뿔은 축과의 각의 코사인을 고르게 뽑는다(띠의 넓이가 그 값에 비례해 겉면이 고르게 찬다).
        const float height = shapeType == SW_VFX_SPAWN_SHAPE_SPHERE ? 1.0f - 2.0f * u0 : interpolate( 1.0f, cos( coneAngle ), u0 );
        const float ring   = sqrt( max( 0.0f, 1.0f - height * height ) );
        const float angle  = kTwoPi * u1;
        const float scale  = radius * computeRadiusRatio( inner, u2, kVFXVolumeDimension );
        sample._direction  = makeVector( ring * cos( angle ), height, ring * sin( angle ) );
        sample._offset     = makeVector( sample._direction._x * scale, sample._direction._y * scale, sample._direction._z * scale );
    }
    else if ( shapeType == SW_VFX_SPAWN_SHAPE_CIRCLE )
    {
        const float angle = kTwoPi * u0;
        const float scale = radius * computeRadiusRatio( inner, u1, kVFXCircleDimension );
        sample._direction = makeVector( cos( angle ), 0.0f, sin( angle ) );
        sample._offset    = makeVector( sample._direction._x * scale, 0.0f, sample._direction._z * scale );
    }
    else
    {
        sample._offset    = makeVector( interpolate( -halfExtents._x, halfExtents._x, u0 ), interpolate( -halfExtents._y, halfExtents._y, u1 ), interpolate( -halfExtents._z, halfExtents._z, u2 ) );
        sample._direction = normalizeOrZero( sample._offset );
    }
    return sample;
}

SW_SHADER_SHARED_DEFINITION float VFXModuleMath::computeRotationAngle( float birthAngle, float angularVelocity, float age )
{
    return birthAngle + angularVelocity * age;
}

SW_SHADER_SHARED_DEFINITION float VFXModuleMath::computeDragFactor( float drag, float stepSeconds )
{
    return max( 0.0f, 1.0f - drag * stepSeconds );
}

SW_SHADER_SHARED_DEFINITION float VFXModuleMath::hashLatticeValue( int cellX, int cellY, int cellZ, uint channel )
{
    // 좌표마다 큰 홀수를 곱해 섞고 lowbias32 로 비트를 흩는다. int → uint 는 두 언어 모두 비트를 그대로 둔다(음수 칸도 같다).
    // [0, 1) 를 [-1, 1) 로 펴는 곱 2 는 2 의 거듭제곱이라 끝 비트가 바뀌지 않는다.
    const uint hash = HashMix::mix32( ( uint( cellX ) * kTileHashX ) ^ ( uint( cellY ) * kTileHashY ) ^ ( uint( cellZ ) * kTileHashZ ) ^ ( channel * kVFXHashMultiplierChannel ) );
    return HashMix::toUnit( hash ) * 2.0f - 1.0f;
}

SW_SHADER_SHARED_DEFINITION VFXModuleVector VFXModuleMath::sampleNoiseGradient( VFXModuleVector position, uint channel )
{
    const float floorX = floor( position._x );
    const float floorY = floor( position._y );
    const float floorZ = floor( position._z );
    const int   cellX  = int( floorX );
    const int   cellY  = int( floorY );
    const int   cellZ  = int( floorZ );
    const float ratioX = position._x - floorX;
    const float ratioY = position._y - floorY;
    const float ratioZ = position._z - floorZ;
    const float fadeX  = ratioX * ratioX * ( kVFXFadeSquareCoefficient - kVFXFadeCubeCoefficient * ratioX );
    const float fadeY  = ratioY * ratioY * ( kVFXFadeSquareCoefficient - kVFXFadeCubeCoefficient * ratioY );
    const float fadeZ  = ratioZ * ratioZ * ( kVFXFadeSquareCoefficient - kVFXFadeCubeCoefficient * ratioZ );
    const float slopeX = kVFXFadeSquareCoefficient * kVFXFadeCubeCoefficient * ratioX * ( 1.0f - ratioX );
    const float slopeY = kVFXFadeSquareCoefficient * kVFXFadeCubeCoefficient * ratioY * ( 1.0f - ratioY );
    const float slopeZ = kVFXFadeSquareCoefficient * kVFXFadeCubeCoefficient * ratioZ * ( 1.0f - ratioZ );
    // 모서리 여덟(이름의 숫자는 x · y · z 쪽으로 한 칸 옮겼는지)과 삼선형 보간의 항.
    const float corner000 = hashLatticeValue( cellX, cellY, cellZ, channel );
    const float corner100 = hashLatticeValue( cellX + 1, cellY, cellZ, channel );
    const float corner010 = hashLatticeValue( cellX, cellY + 1, cellZ, channel );
    const float corner110 = hashLatticeValue( cellX + 1, cellY + 1, cellZ, channel );
    const float corner001 = hashLatticeValue( cellX, cellY, cellZ + 1, channel );
    const float corner101 = hashLatticeValue( cellX + 1, cellY, cellZ + 1, channel );
    const float corner011 = hashLatticeValue( cellX, cellY + 1, cellZ + 1, channel );
    const float corner111 = hashLatticeValue( cellX + 1, cellY + 1, cellZ + 1, channel );
    const float termX     = corner100 - corner000;
    const float termY     = corner010 - corner000;
    const float termZ     = corner001 - corner000;
    const float termXY    = corner000 - corner100 - corner010 + corner110;
    const float termYZ    = corner000 - corner010 - corner001 + corner011;
    const float termXZ    = corner000 - corner100 - corner001 + corner101;
    const float termXYZ   = -corner000 + corner100 + corner010 - corner110 + corner001 - corner101 - corner011 + corner111;
    return makeVector( slopeX * ( termX + termXY * fadeY + termXZ * fadeZ + termXYZ * fadeY * fadeZ ), slopeY * ( termY + termYZ * fadeZ + termXY * fadeX + termXYZ * fadeZ * fadeX ),
                       slopeZ * ( termZ + termXZ * fadeX + termYZ * fadeY + termXYZ * fadeX * fadeY ) );
}

SW_SHADER_SHARED_DEFINITION VFXModuleVector VFXModuleMath::computeTurbulence( VFXModuleVector position, float strength, float frequency )
{
    const VFXModuleVector samplePoint = makeVector( position._x * frequency, position._y * frequency, position._z * frequency );
    const VFXModuleVector gradient0   = sampleNoiseGradient( samplePoint, 0u );
    const VFXModuleVector gradient1   = sampleNoiseGradient( samplePoint, 1u );
    const VFXModuleVector gradient2   = sampleNoiseGradient( samplePoint, 2u );
    // 퍼텐셜 (N0, N1, N2) 의 컬.
    return makeVector( ( gradient2._y - gradient1._z ) * strength, ( gradient0._z - gradient2._x ) * strength, ( gradient1._x - gradient0._y ) * strength );
}

SW_SHADER_SHARED_DEFINITION VFXModuleVector VFXModuleMath::computeBounceVelocity( VFXModuleVector velocity, VFXModuleVector normal, float restitution, float friction )
{
    const float normalSpeed = velocity._x * normal._x + velocity._y * normal._y + velocity._z * normal._z;
    const float normalX     = normal._x * normalSpeed;
    const float normalY     = normal._y * normalSpeed;
    const float normalZ     = normal._z * normalSpeed;
    const float keep        = 1.0f - friction;
    return makeVector( ( velocity._x - normalX ) * keep - normalX * restitution, ( velocity._y - normalY ) * keep - normalY * restitution,
                       ( velocity._z - normalZ ) * keep - normalZ * restitution );
}

SW_SHADER_SHARED_DEFINITION float VFXModuleMath::computeFieldDepth( VFXForceField field, VFXModuleVector position )
{
    const float x = position._x - field._center._x;
    const float y = position._y - field._center._y;
    const float z = position._z - field._center._z;
    if ( field._shape == SW_VFX_FIELD_SHAPE_SPHERE )
    {
        const float radius = field._halfExtents._x;
        const float length = sqrt( x * x + y * y + z * z );
        return ( radius <= 0.0f || length > radius ) ? -1.0f : 1.0f - length / radius;
    }
    if ( field._shape == SW_VFX_FIELD_SHAPE_CYLINDER )
    {
        const float radius     = field._halfExtents._x;
        const float horizontal = sqrt( x * x + z * z );
        const bool  bOut       = radius <= 0.0f || horizontal > radius || max( y, -y ) > field._halfExtents._y;
        return bOut ? -1.0f : 1.0f - horizontal / radius;
    }
    const float absoluteX = max( x, -x );
    const float absoluteZ = max( z, -z );
    const bool  bOutBox   = absoluteX > field._halfExtents._x || max( y, -y ) > field._halfExtents._y || absoluteZ > field._halfExtents._z;
    if ( bOutBox )
        return -1.0f;
    const float depthX = 1.0f - absoluteX / field._halfExtents._x;
    const float depthZ = 1.0f - absoluteZ / field._halfExtents._z;
    return depthX < depthZ ? depthX : depthZ;
}

SW_SHADER_SHARED_DEFINITION VFXModuleVector VFXModuleMath::computeFieldDirection( VFXForceField field, VFXModuleVector position )
{
    if ( field._direction == SW_VFX_FIELD_DIRECTION_UNIFORM )
        return field._axis;
    if ( field._direction == SW_VFX_FIELD_DIRECTION_RADIAL )
        return normalizeOrZero( makeVector( position._x - field._center._x, position._y - field._center._y, position._z - field._center._z ) );
    const VFXModuleVector inward = normalizeOrZero( makeVector( field._center._x - position._x, 0.0f, field._center._z - position._z ) );
    if ( field._direction == SW_VFX_FIELD_DIRECTION_TO_CENTER )
        return inward;
    return makeVector( inward._z, 0.0f, -inward._x ); // 위 축 둘레의 접선(위에서 보면 시계 반대)
}

SW_SHADER_SHARED_DEFINITION float VFXModuleMath::sampleDepthSamples( VFXModuleVector samples, float depth )
{
    if ( depth < 0.5f )
        return interpolate( samples._x, samples._y, depth * 2.0f );
    return interpolate( samples._y, samples._z, depth * 2.0f - 1.0f );
}

SW_SHADER_SHARED_DEFINITION VFXModuleVector VFXModuleMath::applyField( VFXForceField field, VFXModuleVector position, VFXModuleVector velocity, VFXModuleVector gravity, float scale,
                                                                       float stepSeconds )
{
    const float depth = computeFieldDepth( field, position );
    if ( depth < 0.0f || scale <= 0.0f )
        return velocity;
    const VFXModuleVector direction    = computeFieldDirection( field, position );
    const float           acceleration = sampleDepthSamples( field._strength, depth ) * scale * stepSeconds;
    const float           gravityShare = ( field._gravityScale - 1.0f ) * scale * stepSeconds;
    const VFXModuleVector result       = makeVector( velocity._x + direction._x * acceleration + gravity._x * gravityShare, velocity._y + direction._y * acceleration + gravity._y * gravityShare,
                                                     velocity._z + direction._z * acceleration + gravity._z * gravityShare );
    if ( field._drag <= 0.0f )
        return result;
    const float flow = sampleDepthSamples( field._flow, depth );
    return applyWind( result, makeVector( direction._x * flow, direction._y * flow, direction._z * flow ), field._drag * scale, stepSeconds );
}

SW_SHADER_SHARED_DEFINITION VFXModuleVector VFXModuleMath::applyWind( VFXModuleVector velocity, VFXModuleVector windVelocity, float response, float stepSeconds )
{
    float share = response * stepSeconds;
    if ( share <= 0.0f )
        return velocity;
    share = share < 1.0f ? share : 1.0f;
    return makeVector( interpolate( velocity._x, windVelocity._x, share ), interpolate( velocity._y, windVelocity._y, share ), interpolate( velocity._z, windVelocity._z, share ) );
}

SW_SHADER_SHARED_END

#endif // SW_ENGINE_VFXMODULEMATH_HLSLI
