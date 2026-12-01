#include "pch.h"

#include "GameFramework/Kits/Genre/Horror/CoopScavenger/ScavengerQuota.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Serialization/Serializer/Archive.h"

#include "GameFramework/Runtime/Foundation/Random/GameRandom.h"

namespace sw
{
    ScavengerQuota::ScavengerQuota()
        : _settings{}
        , _quota{ 0 }
        , _fulfilled{ 0 }
        , _daysLeft{ 0 }
        , _cycle{ 0 }
        , _result{ MatchResult::Ongoing }
    {
    }

    void ScavengerQuota::initialize( const ScavengerQuotaDef& settings )
    {
        _settings  = settings;
        _quota     = settings._startQuota;
        _fulfilled = 0;
        _daysLeft  = settings._daysPerCycle;
        _cycle     = 0;
        _result    = MatchResult::Ongoing;
    }

    void ScavengerQuota::addFulfilled( int32 value )
    {
        if ( value > 0 && _result == MatchResult::Ongoing )
            _fulfilled += value;
    }

    ScavengerDeadlineResult ScavengerQuota::endDay( GameRandom& random, int32& outOvertimeBonus )
    {
        outOvertimeBonus = 0;
        if ( _result != MatchResult::Ongoing )
            return ScavengerDeadlineResult::QuotaMissed;
        if ( _daysLeft > 0 )
        {
            --_daysLeft;
            return ScavengerDeadlineResult::NotDue;
        }
        if ( isMet() == false )
        {
            _result = MatchResult::Lose;
            return ScavengerDeadlineResult::QuotaMissed;
        }
        if ( _settings._overtimeDivisor > 0.0f )
            outOvertimeBonus = static_cast<int32>( static_cast<float32>( _fulfilled - _quota ) / _settings._overtimeDivisor );
        _quota += computeIncrease( _cycle, random.nextFloat() );
        ++_cycle;
        _fulfilled = 0;
        _daysLeft  = _settings._daysPerCycle;
        return ScavengerDeadlineResult::QuotaMet;
    }

    int32 ScavengerQuota::computeIncrease( int32 cycleIndex, float32 randomValue ) const
    {
        const float32 cycle    = static_cast<float32>( cycleIndex + 1 );
        const float32 curve    = 1.0f + cycle * cycle / _settings._steepness;
        const float32 noise    = 1.0f + _settings._randomness * ( randomValue - 0.5f );
        const float32 increase = _settings._increase * curve * MathUtil::max( 0.0f, noise );
        return static_cast<int32>( MathUtil::round( increase ) );
    }

} // namespace sw
