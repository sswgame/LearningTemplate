#include "pch.h"

#include "Engine/Environment/Water/WaterWaveMath.h"

#include "Core/Math/MathUtil.h"

#include "gerstner_math.hlsli"

namespace sw
{
    namespace
    {
        struct WaterWaveMathInternal
        {
            /** @brief 파도 칸 @p wave(방향, 파장, 진폭, 가파름)의 항입니다. 셰이더 `Gerstner::computeTerm` 과 같은 함수를 부른다. */
            static shadermath::GerstnerWaveTerm makeTerm( const float4& wave, uint32 activeCount, const float2& origin, float32 time, float32 gravity )
            {
                return shadermath::GerstnerMath::computeTerm( wave._x, wave._y, wave._z, wave._w, activeCount, origin._x, origin._y, time, gravity );
            }
        };
    } // namespace

    uint32 WaterWaveMath::countActiveWaves( const float4 ( &arrWave )[kMaxWaveCount] )
    {
        uint32 count{ 0 };
        for ( const float4& wave : arrWave )
        {
            count += shadermath::GerstnerMath::countWave( wave._y, wave._z );
        }
        return count;
    }

    float3 WaterWaveMath::computeDisplacement( const float2& origin, float32 time, float32 gravity, const float4 ( &arrWave )[kMaxWaveCount] )
    {
        // 빈 칸은 항이 0 이라 +0 을 더한다(셰이더와 같은 순서 · 같은 값).
        const uint32 activeCount = countActiveWaves( arrWave );
        float3       displacement{};
        for ( const float4& wave : arrWave )
        {
            const shadermath::GerstnerWaveTerm term   = WaterWaveMathInternal::makeTerm( wave, activeCount, origin, time, gravity );
            const float32                      cosine = MathUtil::cos( term._phase );
            displacement._x += term._sharpness * term._amplitude * term._directionX * cosine;
            displacement._y += term._amplitude * MathUtil::sin( term._phase );
            displacement._z += term._sharpness * term._amplitude * term._directionZ * cosine;
        }
        return displacement;
    }

    float3 WaterWaveMath::computeNormal( const float2& origin, float32 time, float32 gravity, const float4 ( &arrWave )[kMaxWaveCount] )
    {
        // 옮겨 간 면의 두 접선(원점 x 와 z 로 편미분)의 외적이다. GPU Gems 의 근사(옮겨 간 위치에서 위상을 다시 측정한다)가 아니라 정확한 노멀이다.
        const uint32 activeCount = countActiveWaves( arrWave );
        float3       tangentX{ 1.0f, 0.0f, 0.0f };
        float3       tangentZ{ 0.0f, 0.0f, 1.0f };
        for ( const float4& wave : arrWave )
        {
            const shadermath::GerstnerWaveTerm term       = WaterWaveMathInternal::makeTerm( wave, activeCount, origin, time, gravity );
            const float32                      cosine     = MathUtil::cos( term._phase );
            const float32                      slope      = term._waveNumber * term._amplitude;
            const float32                      crest      = term._sharpness * slope * MathUtil::sin( term._phase );
            const float32                      directionX = term._directionX;
            const float32                      directionZ = term._directionZ;
            tangentX._x -= crest * directionX * directionX;
            tangentX._y += slope * directionX * cosine;
            tangentX._z -= crest * directionX * directionZ;
            tangentZ._x -= crest * directionX * directionZ;
            tangentZ._y += slope * directionZ * cosine;
            tangentZ._z -= crest * directionZ * directionZ;
        }
        return tangentZ.cross( tangentX ).normalize();
    }

    float32 WaterWaveMath::computeSurfaceHeight( const float2& position, float32 time, float32 gravity, const float4 ( &arrWave )[kMaxWaveCount], uint32 iterationCount, float2* pOutOrigin )
    {
        // 원점 p 는 p + 변위(p).xz = 위치 를 풀어서 찾는다. Q 가 고리를 막는 범위라 수평 변위의 기울기가 1 보다 작아 고정점 반복이 수렴한다.
        float2 origin = position;
        for ( uint32 iteration = 0; iteration < iterationCount; ++iteration )
        {
            const float3 displacement = computeDisplacement( origin, time, gravity, arrWave );
            origin                    = float2{ position._x - displacement._x, position._y - displacement._z };
        }
        if ( pOutOrigin != nullptr )
            *pOutOrigin = origin;
        return computeDisplacement( origin, time, gravity, arrWave )._y;
    }
} // namespace sw
