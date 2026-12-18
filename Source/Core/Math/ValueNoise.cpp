#include "pch.h"

#include "Core/Math/ValueNoise.h"

#include "Core/Hash/RandomMix.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"

namespace sw
{
    namespace
    {
        struct ValueNoiseInternal
        {
            /** @brief 해시 아래 16 비트(0..65535)를 -1..1 로 옮기는 반폭입니다. */
            static constexpr float32 kLatticeHalfRange = 32767.5f;
            /** @brief 1D 값 노이즈의 입력 한계입니다. int32 로 바꿀 때 넘치지 않게 자른다. */
            static constexpr float32 kValue1DInputLimit = 1.0e6f;
            /** @brief 격자 칸 번호의 끝(±2^30)입니다. 이웃 칸(`+ 1`)이 int32 를 넘치지 않는다(`GridTopology::kMaxCoordinate` 와 같은 까닭). */
            static constexpr int32 kMaxLattice = 1 << 30;
            /** @brief 펄린 개선판 페이드 6t⁵ − 15t⁴ + 10t³ 의 계수입니다. */
            static constexpr float32 kFadeCoefficient5 = 6.0f;
            static constexpr float32 kFadeCoefficient4 = 15.0f;
            static constexpr float32 kFadeCoefficient3 = 10.0f;
            /** @brief `sampleVector3D` 의 y · z 성분이 표본 점을 옮기는 거리입니다. GPU 판(`mesh_modifier.hlsli` 의 axisOffset)과 같은 값이어야 한다. */
            static constexpr float32 kVectorOffsetY = 31.416f;
            static constexpr float32 kVectorOffsetZ = 67.123f;

            /** @brief 3D 격자점 (x, y, z) 와 시드를 32 비트로 섞습니다(murmur3 마무리 섞기). */
            static uint32 hashLattice3D( int32 x, int32 y, int32 z, uint32 seed )
            {
                uint32 hash = seed * RandomMix::kCoordMultiplierX;
                hash ^= static_cast<uint32>( x ) * RandomMix::kFinalMixMultiplier0;
                hash = ( hash << 13 ) | ( hash >> 19 );
                hash ^= static_cast<uint32>( y ) * RandomMix::kCoordMultiplierY;
                hash = ( hash << 13 ) | ( hash >> 19 );
                hash ^= static_cast<uint32>( z ) * RandomMix::kLatticeMultiplierZ;
                return RandomMix::finalMix32( hash );
            }

            /** @brief 실수 좌표 @p value 의 격자 칸 번호입니다(내림). NaN · 범위 밖은 끝 칸이다(정수 변환이 정의되지 않은 동작이라 플랫폼마다 칸이 갈렸다). */
            static int32 toLattice( float32 value ) { return MathUtil::floorToIntClamped( value, -kMaxLattice, kMaxLattice ); }

            static float32 getLatticeValue3D( int32 x, int32 y, int32 z, uint32 seed )
            {
                return static_cast<float32>( hashLattice3D( x, y, z, seed ) & 0xFFFFu ) / kLatticeHalfRange - 1.0f;
            }

            /** @brief 1D 펄린 격자점의 기울기(-1..1)입니다. */
            static float32 computeGradient( int32 lattice, uint32 seed )
            {
                uint32 hash = static_cast<uint32>( lattice ) * RandomMix::kGradientLatticeMultiplier ^ seed * RandomMix::kGradientSeedMultiplier;
                hash ^= hash >> 15; // 첫 밀기가 `RandomMix::finalMix32`(16)와 달라 그것을 부르지 않는다
                hash *= RandomMix::kFinalMixMultiplier0;
                hash ^= hash >> 13;
                hash *= RandomMix::kFinalMixMultiplier1;
                hash ^= hash >> 16;
                return static_cast<float32>( hash & 0xFFFFu ) / kLatticeHalfRange - 1.0f;
            }

            static float32 computeFade( float32 t ) { return t * t * t * ( t * ( t * kFadeCoefficient5 - kFadeCoefficient4 ) + kFadeCoefficient3 ); }
        };
    } // namespace

    float32 ValueNoise::hashLattice( int32 x, int32 z, uint32 seed )
    {
        return RandomMix::toUnitFloat( RandomMix::hashCoord( x, z, seed ) );
    }

    float32 ValueNoise::sampleValue( float32 x, float32 z, uint32 seed )
    {
        const float32 floorX  = MathUtil::floor( x );
        const float32 floorZ  = MathUtil::floor( z );
        const int32   cellX   = ValueNoiseInternal::toLattice( x );
        const int32   cellZ   = ValueNoiseInternal::toLattice( z );
        const float32 tx      = MathUtil::smoothstep( 0.0f, 1.0f, x - floorX );
        const float32 tz      = MathUtil::smoothstep( 0.0f, 1.0f, z - floorZ );
        const float32 v00     = hashLattice( cellX, cellZ, seed );
        const float32 v10     = hashLattice( cellX + 1, cellZ, seed );
        const float32 v01     = hashLattice( cellX, cellZ + 1, seed );
        const float32 v11     = hashLattice( cellX + 1, cellZ + 1, seed );
        const float32 rowNear = MathUtil::lerpDelta( v00, v10, tx );
        const float32 rowFar  = MathUtil::lerpDelta( v01, v11, tx );
        return MathUtil::lerpDelta( rowNear, rowFar, tz );
    }

    float32 ValueNoise::sampleFractal( float32 x, float32 z, uint32 seed, int32 octaveCount )
    {
        float32 sum       = 0.0f;
        float32 weight    = 0.0f;
        float32 amplitude = 1.0f;
        float32 frequency = 1.0f;
        for ( int32 octave = 0; octave < MathUtil::max( 1, octaveCount ); ++octave )
        {
            sum += amplitude * sampleValue( x * frequency, z * frequency, seed + static_cast<uint32>( octave ) * 7919u );
            weight += amplitude;
            amplitude *= 0.5f;
            frequency *= 2.0f;
        }
        return sum / weight;
    }

    float32 ValueNoise::sampleValue1D( float32 x, uint32 seed )
    {
        const float32 safeX  = MathUtil::clamp( x, -ValueNoiseInternal::kValue1DInputLimit, ValueNoiseInternal::kValue1DInputLimit );
        const float32 cell   = MathUtil::floor( safeX );
        const float32 ratio  = safeX - cell;
        const int32   index  = ValueNoiseInternal::toLattice( safeX ); // NaN 은 위 clamp 를 지나온다
        const float32 valueA = RandomMix::toUnitFloatExclusive( RandomMix::mix32( seed * RandomMix::kGoldenRatio32 + static_cast<uint32>( index ) ) );
        const float32 valueB = RandomMix::toUnitFloatExclusive( RandomMix::mix32( seed * RandomMix::kGoldenRatio32 + static_cast<uint32>( index + 1 ) ) );
        const float32 weight = MathUtil::smoothstep( 0.0f, 1.0f, ratio );
        return MathUtil::lerpDelta( valueA, valueB, weight ) * 2.0f - 1.0f;
    }

    float32 ValueNoise::sampleValue3D( const float3& point, uint32 seed )
    {
        using Internal       = ValueNoiseInternal;
        const float32 floorX = MathUtil::floor( point._x );
        const float32 floorY = MathUtil::floor( point._y );
        const float32 floorZ = MathUtil::floor( point._z );
        const int32   x      = Internal::toLattice( point._x );
        const int32   y      = Internal::toLattice( point._y );
        const int32   z      = Internal::toLattice( point._z );
        const float32 tx     = MathUtil::smoothstep( 0.0f, 1.0f, point._x - floorX );
        const float32 ty     = MathUtil::smoothstep( 0.0f, 1.0f, point._y - floorY );
        const float32 tz     = MathUtil::smoothstep( 0.0f, 1.0f, point._z - floorZ );

        const float32 value00 = MathUtil::lerpDelta( Internal::getLatticeValue3D( x, y, z, seed ), Internal::getLatticeValue3D( x + 1, y, z, seed ), tx );
        const float32 value10 = MathUtil::lerpDelta( Internal::getLatticeValue3D( x, y + 1, z, seed ), Internal::getLatticeValue3D( x + 1, y + 1, z, seed ), tx );
        const float32 value01 = MathUtil::lerpDelta( Internal::getLatticeValue3D( x, y, z + 1, seed ), Internal::getLatticeValue3D( x + 1, y, z + 1, seed ), tx );
        const float32 value11 = MathUtil::lerpDelta( Internal::getLatticeValue3D( x, y + 1, z + 1, seed ), Internal::getLatticeValue3D( x + 1, y + 1, z + 1, seed ), tx );
        return MathUtil::lerpDelta( MathUtil::lerpDelta( value00, value10, ty ), MathUtil::lerpDelta( value01, value11, ty ), tz );
    }

    float3 ValueNoise::sampleVector3D( const float3& point, uint32 seed )
    {
        return float3{ sampleValue3D( point, seed ), sampleValue3D( point + float3{ ValueNoiseInternal::kVectorOffsetY, 0.0f, 0.0f }, seed ),
                       sampleValue3D( point + float3{ 0.0f, 0.0f, ValueNoiseInternal::kVectorOffsetZ }, seed ) };
    }

    float32 ValueNoise::samplePerlin1D( float32 x, uint32 seed )
    {
        const float32 floorValue = MathUtil::floor( x );
        const int32   lattice    = ValueNoiseInternal::toLattice( x );
        const float32 fraction   = x - floorValue;
        const float32 left       = ValueNoiseInternal::computeGradient( lattice, seed ) * fraction;
        const float32 right      = ValueNoiseInternal::computeGradient( lattice + 1, seed ) * ( fraction - 1.0f );
        // 1D 펄린의 값은 ±0.5 안이다. 두 배 해서 진폭이 곧 최대 흔들림이 되게 한다.
        return MathUtil::lerp( left, right, ValueNoiseInternal::computeFade( fraction ) ) * 2.0f;
    }
} // namespace sw
