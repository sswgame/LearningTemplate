/**
 * vfx_module_math.hlsli: 입자 방출기 모듈(생성 모양 · 회전 · 항력 · 컬 노이즈 난류 · 튀기)의 식 한 벌. GPU 시뮬레이션(vfx_simulate.hlsl)과 CPU 시뮬레이션이 **같은 파일**을 컴파일한다.
 *
 * 셰이더는 vfx_simulate.hlsl 이, C++ 는 VFXEffectDef.cpp · VFXCPUSimulation.cpp · 테스트가 include 한다.
 * 두 벌로 두면 CPU 방출기와 GPU 방출기가 같은 데이터에서 다른 입자를 낸다. 모양 번호와 매개변수 행 번호는 vfx_simulate.hlsli 에 있고 이 파일이 함께 읽는다.
 * 두 언어가 함께 받는 모양만 쓴다(shading_math.hlsli 와 같은 길):
 *   - 벡터는 `VFXModuleVector`(칸 `_x` · `_y` · `_z`)다. C++ 에서는 `sw::float3` 의 별칭이라 변환이 없고, 셰이더에서는 같은 칸을 가진 구조체라 float3 로 옮겨 쓴다.
 *     스위즐 · 벡터 연산자 · `out` 을 쓰지 않는다. 결과가 둘이면 구조체(`VFXSpawnSample`)로 돌려준다.
 *   - 내장 함수는 C++ 쪽 `sw::shadermath`(ShadingMath.h)가 같은 이름을 둔 것만 쓴다(`sqrt` · `pow` · `cos` · `sin` · `floor` · `max`).
 *   - 바깥 정의의 `static` 은 C++ 에서 `inline` 이어야 하므로 `SW_VFX_MODULE_MATH_DEFINITION` 이 고른다.
 *   - C++ 는 이 파일을 바로 include 한다. 그때 필요한 C++ 헤더(float3 · 내장 함수 다리)는 아래 `__cplusplus` 갈래가 읽는다.
 * 비교(기억에 의존): 언리얼 Niagara 는 모듈 HLSL 을 CPU VM 으로도 돌려 한 글을 두 곳에서 쓴다. 이 엔진은 VM 이 없어 두 컴파일러가 같은 글을 읽는다.
 */

#ifndef SW_ENGINE_VFXMODULEMATH_HLSLI
#define SW_ENGINE_VFXMODULEMATH_HLSLI

#include "vfx_simulate.hlsli"

#if defined( __cplusplus )
    #include "Core/Math/VectorMath.h"
    #include "Engine/Graphics/Lighting/ShadingMath.h"
    #define SW_VFX_MODULE_MATH_DEFINITION inline // 헤더의 바깥 정의라 번역 단위마다 한 벌
namespace sw::shadermath
{
    using VFXModuleVector = ::sw::float3;
#else
    #define SW_VFX_MODULE_MATH_DEFINITION static // FXC 는 선언과 정의의 static 이 다르면 거절한다
struct VFXModuleVector
{
    float _x;
    float _y;
    float _z;
};
#endif

    // common.hlsli 의 kTwoPi 와 같은 값. C++ 가 읽는 이 파일은 셰이더 공용 헤더를 include 할 수 없다.
    static const float kVFXModuleTwoPi = 6.28318530717958647692f;
    // 부피가 고르게 차는 거리 비율의 차원. 원판은 넓이(2), 구 · 원뿔은 부피(3).
    static const float kVFXCircleDimension = 2.0f;
    static const float kVFXVolumeDimension = 3.0f;
    // 격자 해시의 좌표 · 채널 곱수와 lowbias32 섞기 곱수.
    static const uint kVFXHashMultiplierX       = 0x8DA6B343u;
    static const uint kVFXHashMultiplierY       = 0xD8163841u;
    static const uint kVFXHashMultiplierZ       = 0xCB1AB31Fu;
    static const uint kVFXHashMultiplierChannel = 0x165667B1u;
    static const uint kVFXHashMix0              = 0x7FEB352Du;
    static const uint kVFXHashMix1              = 0x846CA68Bu;
    // 해시의 위 24 비트(float 에 정확히 담기는 비트 수)를 [-1, 1) 로 펴는 배율.
    static const float kVFXHashToSignedUnit = 2.0f / 16777216.0f;
    // 3 차 smoothstep 3t² - 2t³ 의 계수. 기울기 6t(1 - t) 는 두 계수의 곱 × t(1 - t) 다.
    static const float kVFXFadeSquareCoefficient = 3.0f;
    static const float kVFXFadeCubeCoefficient   = 2.0f;

    /** @brief 생성 모양이 고른 방출기 공간의 자리와 바깥쪽 방향(길이 1, 방향이 없으면 0)입니다. */
    struct VFXSpawnSample
    {
        VFXModuleVector _offset;
        VFXModuleVector _direction;
    };

    struct VFXModuleMath
    {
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
    };

    SW_VFX_MODULE_MATH_DEFINITION VFXModuleVector VFXModuleMath::makeVector( float x, float y, float z )
    {
        VFXModuleVector result;
        result._x = x;
        result._y = y;
        result._z = z;
        return result;
    }

    SW_VFX_MODULE_MATH_DEFINITION float VFXModuleMath::interpolate( float from, float to, float ratio )
    {
        return from + ( to - from ) * ratio;
    }

    SW_VFX_MODULE_MATH_DEFINITION VFXModuleVector VFXModuleMath::normalizeOrZero( VFXModuleVector value )
    {
        const float lengthSquared = value._x * value._x + value._y * value._y + value._z * value._z;
        if ( lengthSquared <= 0.0f )
            return makeVector( 0.0f, 0.0f, 0.0f );
        const float inverseLength = 1.0f / sqrt( lengthSquared );
        return makeVector( value._x * inverseLength, value._y * inverseLength, value._z * inverseLength );
    }

    SW_VFX_MODULE_MATH_DEFINITION float VFXModuleMath::computeRadiusRatio( float inner, float unit, float power )
    {
        return pow( interpolate( pow( inner, power ), 1.0f, unit ), 1.0f / power );
    }

    SW_VFX_MODULE_MATH_DEFINITION VFXSpawnSample VFXModuleMath::computeSpawnOffset( uint shapeType, VFXModuleVector halfExtents, float radius, float radiusThickness, float coneAngle, float u0, float u1,
                                                                                    float u2 )
    {
        const float    inner = 1.0f - radiusThickness;
        VFXSpawnSample sample;
        if ( shapeType == SW_VFX_SPAWN_SHAPE_SPHERE || shapeType == SW_VFX_SPAWN_SHAPE_CONE )
        {
            // 구는 높이를, 원뿔은 축과의 각의 코사인을 고르게 뽑는다(띠의 넓이가 그 값에 비례해 겉면이 고르게 찬다).
            const float height = shapeType == SW_VFX_SPAWN_SHAPE_SPHERE ? 1.0f - 2.0f * u0 : interpolate( 1.0f, cos( coneAngle ), u0 );
            const float ring   = sqrt( max( 0.0f, 1.0f - height * height ) );
            const float angle  = kVFXModuleTwoPi * u1;
            const float scale  = radius * computeRadiusRatio( inner, u2, kVFXVolumeDimension );
            sample._direction  = makeVector( ring * cos( angle ), height, ring * sin( angle ) );
            sample._offset     = makeVector( sample._direction._x * scale, sample._direction._y * scale, sample._direction._z * scale );
        }
        else if ( shapeType == SW_VFX_SPAWN_SHAPE_CIRCLE )
        {
            const float angle = kVFXModuleTwoPi * u0;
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

    SW_VFX_MODULE_MATH_DEFINITION float VFXModuleMath::computeRotationAngle( float birthAngle, float angularVelocity, float age )
    {
        return birthAngle + angularVelocity * age;
    }

    SW_VFX_MODULE_MATH_DEFINITION float VFXModuleMath::computeDragFactor( float drag, float stepSeconds )
    {
        return max( 0.0f, 1.0f - drag * stepSeconds );
    }

    SW_VFX_MODULE_MATH_DEFINITION float VFXModuleMath::hashLatticeValue( int cellX, int cellY, int cellZ, uint channel )
    {
        // 좌표마다 큰 홀수를 곱해 섞고 lowbias32 로 비트를 흩는다. int → uint 는 두 언어 모두 비트를 그대로 둔다(음수 칸도 같다).
        uint hash = ( uint( cellX ) * kVFXHashMultiplierX ) ^ ( uint( cellY ) * kVFXHashMultiplierY ) ^ ( uint( cellZ ) * kVFXHashMultiplierZ ) ^ ( channel * kVFXHashMultiplierChannel );
        hash ^= hash >> 16u;
        hash *= kVFXHashMix0;
        hash ^= hash >> 15u;
        hash *= kVFXHashMix1;
        hash ^= hash >> 16u;
        return (float)( hash >> 8u ) * kVFXHashToSignedUnit - 1.0f;
    }

    SW_VFX_MODULE_MATH_DEFINITION VFXModuleVector VFXModuleMath::sampleNoiseGradient( VFXModuleVector position, uint channel )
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

    SW_VFX_MODULE_MATH_DEFINITION VFXModuleVector VFXModuleMath::computeTurbulence( VFXModuleVector position, float strength, float frequency )
    {
        const VFXModuleVector samplePoint = makeVector( position._x * frequency, position._y * frequency, position._z * frequency );
        const VFXModuleVector gradient0   = sampleNoiseGradient( samplePoint, 0u );
        const VFXModuleVector gradient1   = sampleNoiseGradient( samplePoint, 1u );
        const VFXModuleVector gradient2   = sampleNoiseGradient( samplePoint, 2u );
        // 퍼텐셜 (N0, N1, N2) 의 컬.
        return makeVector( ( gradient2._y - gradient1._z ) * strength, ( gradient0._z - gradient2._x ) * strength, ( gradient1._x - gradient0._y ) * strength );
    }

    SW_VFX_MODULE_MATH_DEFINITION VFXModuleVector VFXModuleMath::computeBounceVelocity( VFXModuleVector velocity, VFXModuleVector normal, float restitution, float friction )
    {
        const float normalSpeed = velocity._x * normal._x + velocity._y * normal._y + velocity._z * normal._z;
        const float normalX     = normal._x * normalSpeed;
        const float normalY     = normal._y * normalSpeed;
        const float normalZ     = normal._z * normalSpeed;
        const float keep        = 1.0f - friction;
        return makeVector( ( velocity._x - normalX ) * keep - normalX * restitution, ( velocity._y - normalY ) * keep - normalY * restitution,
                           ( velocity._z - normalZ ) * keep - normalZ * restitution );
    }

#if defined( __cplusplus )
} // namespace sw::shadermath
#endif

#endif // SW_ENGINE_VFXMODULEMATH_HLSLI
