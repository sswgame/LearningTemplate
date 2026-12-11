#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Overworld/TileStepLocomotion.h"

#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    TileStepLocomotion::TileStepLocomotion() = default;

    void TileStepLocomotion::setState( LocomotionState state )
    {
        _state = state;
        _stateTimer.clear();
    }

    void TileStepLocomotion::update( GameSeconds frameTime )
    {
        if ( _stateTimer.isActive() == false )
            return;
        if ( _stateTimer.update( frameTime ) == false )
            return;

        if ( _state == LocomotionState::Walk || _state == LocomotionState::Interact )
            _state = LocomotionState::Idle;
    }

    void TileStepLocomotion::notifyStepStarted( Duration stepSeconds )
    {
        // 시간이 0 이하면 타이머가 서지 않아 Walk 에 갇힌다 - 그 자리에서 끝난 걸음이다.
        _stateTimer.start( stepSeconds );
        _state = _stateTimer.isActive() ? LocomotionState::Walk : LocomotionState::Idle;
    }

    void TileStepLocomotion::notifyStepFinished()
    {
        if ( _state == LocomotionState::Walk )
            _state = LocomotionState::Idle;
        _stateTimer.clear();
    }

    void TileStepLocomotion::beginInteract( Duration durationSeconds )
    {
        _stateTimer.start( durationSeconds );
        _state = _stateTimer.isActive() ? LocomotionState::Interact : LocomotionState::Idle;
    }

    void TileStepLocomotion::setFacingFromDelta( int32 dx, int32 dy )
    {
        if ( dy < 0 )
            _facing = FacingDirection::Up;
        else if ( dy > 0 )
            _facing = FacingDirection::Down;
        else if ( dx < 0 )
            _facing = FacingDirection::Left;
        else if ( dx > 0 )
            _facing = FacingDirection::Right;
    }

    bool TileStepLocomotion::canAcceptMoveInput() const
    {
        return _state == LocomotionState::Idle;
    }

    void TileStepLocomotion::serializeState( StateIO& io )
    {
        io.reflected( *this ); // 상태 · 방향(열거자 밖은 거절) · 남은 시간. 칸 사이 검사는 `validateRead`
    }

    void TileStepLocomotion::validateRead( ValidationContext& context ) const
    {
        if ( _state == LocomotionState::Idle || _stateTimer.isActive() )
            return;
        context.addError( "TileStepLocomotion.BusyWithoutTimer", "locomotion state %# has no time left - it would never go back to Idle", static_cast<int32>( _state ) );
    }

} // namespace sw
