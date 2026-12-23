#include "pch.h"

#include "Engine/World/Physics/Smoke/SmokeHole.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    namespace
    {
        struct SmokeHoleInternal
        {
            static constexpr float32 kBlastHoldTime  = 1.5f;
            static constexpr float32 kBlastRefill    = 2.5f;
            static constexpr float32 kTracerHoldTime = 0.6f;
            static constexpr float32 kTracerRefill   = 1.4f;
            static constexpr float32 kSweepHoldTime  = 0.4f;
            static constexpr float32 kSweepRefill    = 1.0f;
            static constexpr float32 kWakeHoldTime   = 0.5f;
            static constexpr float32 kWakeRefill     = 2.0f;

            static SmokeHole makeHole( const float3& start, const float3& end, float32 radius, float32 holdTime, float32 refillTime )
            {
                SmokeHole hole{};
                hole._start      = start;
                hole._end        = end;
                hole._radius     = radius;
                hole._holdTime   = holdTime;
                hole._refillTime = refillTime;
                return hole;
            }
        };
    } // namespace

    SmokeHole SmokeHole::makeTracer( const float3& start, const float3& end )
    {
        return SmokeHoleInternal::makeHole( start, end, kTracerRadius, SmokeHoleInternal::kTracerHoldTime, SmokeHoleInternal::kTracerRefill );
    }

    SmokeHole SmokeHole::makeBlast( const float3& center, float32 radius )
    {
        return SmokeHoleInternal::makeHole( center, center, radius, SmokeHoleInternal::kBlastHoldTime, SmokeHoleInternal::kBlastRefill );
    }

    SmokeHole SmokeHole::makeSweep( const float3& start, const float3& end )
    {
        return SmokeHoleInternal::makeHole( start, end, kSweepRadius, SmokeHoleInternal::kSweepHoldTime, SmokeHoleInternal::kSweepRefill );
    }

    SmokeHole SmokeHole::makeWake( const float3& start, const float3& end, float32 radius )
    {
        return SmokeHoleInternal::makeHole( start, end, radius, SmokeHoleInternal::kWakeHoldTime, SmokeHoleInternal::kWakeRefill );
    }

    float32 SmokeHole::computeStrength() const
    {
        if ( _age <= _holdTime )
            return 1.0f;
        return _refillTime > 0.0f ? MathUtil::saturate( 1.0f - ( _age - _holdTime ) / _refillTime ) : 0.0f;
    }

    float32 SmokeHole::computeClearance( const float3& position ) const
    {
        const float32 edge = _radius * kEdgeSoftness;
        if ( edge <= 0.0f )
            return 0.0f;
        const float32 distance = MathUtil::sqrt( float3::getDistanceSquaredToSegment( position, _start, _end ) );
        return computeStrength() * MathUtil::saturate( ( _radius - distance ) / edge );
    }
} // namespace sw
