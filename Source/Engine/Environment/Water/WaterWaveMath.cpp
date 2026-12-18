#include "pch.h"

#include "Engine/Environment/Water/WaterWaveMath.h"

#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"

#include "gerstner.hlsli" // 파도 항 · 변위 · 접선 몫은 셰이더와 같은 글이다(부력이 GPU 수면과 같은 값을 읽는다)

namespace sw
{
    static_assert( WaterWaveMath::kMaxWaveCount == shaderslot::kGerstnerWaveCount, "the gameplay wave count must match the shader slot table (binding_slots.hlsli SW_GERSTNER_WAVE_COUNT)" );

    uint32 WaterWaveMath::countActiveWaves( const float4 ( &arrWave )[shaderslot::kGerstnerWaveCount] )
    {
        uint32 count{ 0 };
        for ( const float4& wave : arrWave )
        {
            count += shadermath::GerstnerMath::countWave( wave._y, wave._z );
        }
        return count;
    }

    float3 WaterWaveMath::computeDisplacement( const float2& origin, float32 time, float32 gravity, const float4 ( &arrWave )[shaderslot::kGerstnerWaveCount] )
    {
        // 빈 칸도 셰이더처럼 계산한다 — 항이 0 이라 +0 을 더할 뿐이고, 파도 0..3 순서가 셰이더와 같아 합의 반올림도 같다.
        const uint32 activeCount = countActiveWaves( arrWave );
        float3       displacement{};
        for ( const float4& wave : arrWave )
        {
            const shadermath::GerstnerTerm   term   = shadermath::GerstnerMath::computeTerm( wave._x, wave._y, wave._z, wave._w, activeCount, origin._x, origin._y, time, gravity );
            const shadermath::GerstnerOffset offset = shadermath::GerstnerMath::computeOffset( term );
            displacement += float3{ offset._x, offset._y, offset._z };
        }
        return displacement;
    }

    float3 WaterWaveMath::computeNormal( const float2& origin, float32 time, float32 gravity, const float4 ( &arrWave )[shaderslot::kGerstnerWaveCount] )
    {
        // 옮겨 간 면의 두 접선(원점 x 와 z 로 편미분)의 외적이다. GPU Gems 의 근사(옮겨 간 위치에서 위상을 다시 측정한다)가 아니라 정확한 노멀이다.
        const uint32 activeCount = countActiveWaves( arrWave );
        float3       tangentX{ 1.0f, 0.0f, 0.0f };
        float3       tangentZ{ 0.0f, 0.0f, 1.0f };
        for ( const float4& wave : arrWave )
        {
            const shadermath::GerstnerTerm  term  = shadermath::GerstnerMath::computeTerm( wave._x, wave._y, wave._z, wave._w, activeCount, origin._x, origin._y, time, gravity );
            const shadermath::GerstnerSlope slope = shadermath::GerstnerMath::computeSlope( term );
            tangentX += float3{ -slope._crestXX, slope._riseX, -slope._crestXZ };
            tangentZ += float3{ -slope._crestXZ, slope._riseZ, -slope._crestZZ };
        }
        return tangentZ.cross( tangentX ).normalize();
    }

    float32 WaterWaveMath::computeSurfaceHeight( const float2& position, float32 time, float32 gravity, const float4 ( &arrWave )[shaderslot::kGerstnerWaveCount], uint32 iterationCount, float2* pOutOrigin )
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
