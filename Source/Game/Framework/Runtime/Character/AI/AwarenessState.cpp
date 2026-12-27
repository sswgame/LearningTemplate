#include "pch.h"

#include "Game/Framework/Runtime/Character/AI/AwarenessState.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    namespace
    {
        struct AwarenessStateInternal
        {
            static constexpr float32 kFarSightScale = 0.25f; ///< 시야 끝에서도 이 속도로 쌓인다(오래 서 있으면 끝내 들킨다)
        };
    } // namespace

    void AwarenessState::update( const AwarenessSettings& settings, const AwarenessInput& input, float32 deltaTime )
    {
        const bool bSeen   = input._bSeen != SW_FALSE;
        const bool bSensed = bSeen || input._bHeard != SW_FALSE;
        if ( bSensed )
        {
            _lastKnownPosition = input._position;
            _quietTime         = 0.0f;
        }
        else
        {
            _quietTime += deltaTime;
        }

        if ( bSeen )
        {
            const float32 reach   = MathUtil::lerp( AwarenessStateInternal::kFarSightScale, 1.0f, MathUtil::saturate( input._closeness ) );
            const float32 caution = _bCautious != SW_FALSE ? settings._cautionScale : 1.0f;
            const float32 visible = MathUtil::max( settings._minVisibility, MathUtil::saturate( input._visibility ) );
            _suspicion            = MathUtil::min( 1.0f, _suspicion + settings._sightGainRate * reach * visible * caution * deltaTime );
        }
        else if ( input._bHeard != SW_FALSE )
        {
            // 소리만으로는 수색까지다
            _suspicion = MathUtil::max( _suspicion, MathUtil::min( _suspicion + settings._noiseGain * deltaTime, settings._searchThreshold ) );
        }

        if ( bSeen && _suspicion >= 1.0f )
        {
            _stage     = AwarenessLevel::Alerted;
            _bCautious = SW_TRUE;
            return;
        }
        if ( _stage == AwarenessLevel::Alerted )
        {
            if ( _quietTime >= settings._loseSightDelay.toSecondsFloat32() )
                startSearch( settings );
            return;
        }
        if ( _stage == AwarenessLevel::Searching )
        {
            _searchTime += deltaTime;
            if ( bSensed )
                _searchTime = 0.0f;
            if ( _searchTime >= settings._searchDuration.toSecondsFloat32() )
            {
                _stage     = AwarenessLevel::Suspicious;
                _suspicion = settings._suspiciousThreshold;
            }
            return;
        }
        if ( bSensed && _suspicion >= settings._searchThreshold )
        {
            startSearch( settings );
            return;
        }
        if ( bSensed == false )
            _suspicion = MathUtil::max( 0.0f, _suspicion - settings._decayRate * deltaTime );
        _stage = _suspicion >= settings._suspiciousThreshold && _suspicion > 0.0f ? AwarenessLevel::Suspicious : AwarenessLevel::Unaware;
    }

    void AwarenessState::investigate( const AwarenessSettings& settings, const float3& position )
    {
        _lastKnownPosition = position;
        _quietTime         = 0.0f;
        _bCautious         = SW_TRUE;
        if ( _stage != AwarenessLevel::Alerted )
            startSearch( settings );
    }

    void AwarenessState::startSearch( const AwarenessSettings& settings )
    {
        _stage      = AwarenessLevel::Searching;
        _searchTime = 0.0f;
        _suspicion  = settings._searchThreshold;
    }

    hashed_string AwarenessState::getStageName() const
    {
        switch ( _stage )
        {
            case AwarenessLevel::Unaware:
                return hashed_string( "Unaware" );
            case AwarenessLevel::Suspicious:
                return hashed_string( "Suspicious" );
            case AwarenessLevel::Searching:
                return hashed_string( "Searching" );
            case AwarenessLevel::Alerted:
                return hashed_string( "Alerted" );
        }
        return hashed_string{}; // 열거자는 위가 전부다(covered-switch) — 닿지 않는다
    }
} // namespace sw
