#include "pch.h"

#include "Game/Samples/Hub/Shooter3D/ShooterWardRules.h"

#include "Core/Base/Duration.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    bool ShooterHackPuzzle::start( const vector<int32>& targets, Duration limit )
    {
        if ( targets.empty() || limit <= Duration::zero() )
            return false;
        for ( const int32 target : targets )
        {
            if ( target < 0 || kPositionCount <= target )
                return false;
        }
        _targets = targets;
        _dials.clear();
        for ( size_t index = 0; index < targets.size(); ++index )
        {
            _dials.push_back( 0 );
        }
        _timeLeft.start( limit );
        _selected = 0;
        _state    = ShooterHackState::Running;
        return true;
    }

    void ShooterHackPuzzle::rotate()
    {
        if ( _state != ShooterHackState::Running )
            return;
        int32& dial = _dials[static_cast<size_t>( _selected )];
        dial        = ( dial + 1 ) % kPositionCount;
        if ( _dials == _targets )
            _state = ShooterHackState::Solved;
    }

    void ShooterHackPuzzle::selectNext()
    {
        if ( _state == ShooterHackState::Running )
            _selected = ( _selected + 1 ) % getDialCount();
    }

    bool ShooterHackPuzzle::update( GameSeconds frameTime )
    {
        if ( _state != ShooterHackState::Running )
            return false;
        (void)_timeLeft.update( frameTime );
        if ( _timeLeft.isActive() )
            return false;
        _state = ShooterHackState::Failed;
        return true;
    }

    bool ShooterWardRules::shouldTurnHostile( float32 distance, float32 aggroRadius, bool bFlashlight )
    {
        return distance <= aggroRadius * ( bFlashlight ? kFlashlightAggroScale : 1.0f );
    }

    int32 ShooterWardRules::computeLitSegments( float32 ratio, int32 segmentCount )
    {
        const float32 lit = MathUtil::ceil( MathUtil::saturate( ratio ) * static_cast<float32>( segmentCount ) );
        return static_cast<int32>( lit );
    }
} // namespace sw
