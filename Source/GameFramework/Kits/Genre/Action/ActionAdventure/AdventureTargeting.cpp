#include "pch.h"

#include "GameFramework/Kits/Genre/Action/ActionAdventure/AdventureTargeting.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Reflection/TypeFqn.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

namespace sw
{
    AdventureTargeting::AdventureTargeting()
        : _settings{}
        , _selector{}
        , _targetPosition{}
        , _evade{}
        , _invulnerable{}
        , _state{ AdventureTargetingState::Free }
        , _bHeld{ SW_FALSE }
    {
    }

    void AdventureTargeting::initialize( const AdventureTargetingSettings& settings )
    {
        _settings = settings;
        _selector.setSettings( settings._lockOn );
        release();
        _evade.clear();
        _invulnerable.clear();
        _state = AdventureTargetingState::Free;
    }

    bool AdventureTargeting::press( const float3& eye, const float3& forward, const vector<LockOnCandidate>& listCandidate )
    {
        _bHeld             = SW_TRUE;
        const bool bPicked = _selector.pickBest( eye, forward, listCandidate ) != 0;
        if ( bPicked )
            refreshTargetPosition( listCandidate );
        if ( _evade.isActive() == false ) // 회피 중이면 몸놀림 상태는 회피가 끝난 뒤 `update` 가 정한다
            _state = bPicked ? AdventureTargetingState::Locked : AdventureTargetingState::Parallel;
        return bPicked;
    }

    void AdventureTargeting::release()
    {
        _selector.release();
        _bHeld = SW_FALSE;
        // 시작한 회피는 끝까지 간다. 버튼을 뗐다고 공중에서 멈추거나 무적을 잃지 않는다.
        if ( _evade.isActive() == false )
            _state = AdventureTargetingState::Free;
    }

    uint64 AdventureTargeting::cycleTarget( const float3& eye, const float3& forward, const vector<LockOnCandidate>& listCandidate, int32 direction )
    {
        if ( _selector.hasTarget() == false )
            return 0;
        const uint64 target = _selector.cycle( eye, forward, listCandidate, direction );
        refreshTargetPosition( listCandidate );
        return target;
    }

    AdventureTargetingState AdventureTargeting::update( const float3& eye, const vector<LockOnCandidate>& listCandidate, const float2& moveInput, bool bJumpPressed,
                                                        GameSeconds frameTime )
    {
        const float32 deltaTime = frameTime.count();
        _invulnerable.update( frameTime );
        if ( _selector.hasTarget() && _selector.update( eye, listCandidate, deltaTime ) )
            refreshTargetPosition( listCandidate );
        // 회피 동작은 끝날 때까지 입력을 받지 않는다(공중에서 방향을 바꿀 수 없다).
        if ( _evade.isActive() && _evade.update( frameTime ) == false )
            return _state;
        if ( _bHeld == SW_FALSE )
        {
            _state = AdventureTargetingState::Free;
            return _state;
        }
        const bool bLocked               = _selector.hasTarget();
        const bool bBack                 = moveInput._y < -_settings._deadZone && MathUtil::abs( moveInput._y ) >= MathUtil::abs( moveInput._x );
        const bool bSide                 = MathUtil::abs( moveInput._x ) > _settings._deadZone && MathUtil::abs( moveInput._x ) > MathUtil::abs( moveInput._y );
        const bool bToRight              = moveInput._x > 0.0f;
        const bool bLockedDodgeRequested = bLocked && bJumpPressed && ( bBack || bSide );
        if ( bLockedDodgeRequested )
        {
            if ( bBack )
            {
                _state = AdventureTargetingState::Backflip;
                _evade.start( static_cast<float32>( _settings._backflipDurationSeconds.toSeconds() ) );
            }
            else
            {
                _state = bToRight ? AdventureTargetingState::SideHopRight : AdventureTargetingState::SideHopLeft;
                _evade.start( static_cast<float32>( _settings._sideHopDurationSeconds.toSeconds() ) );
            }
            _invulnerable.start( static_cast<float32>( _settings._evadeInvulnerableSeconds.toSeconds() ) );
            return _state;
        }
        if ( bSide )
            _state = bToRight ? AdventureTargetingState::StrafeRight : AdventureTargetingState::StrafeLeft;
        else
            _state = bLocked ? AdventureTargetingState::Locked : AdventureTargetingState::Parallel;
        return _state;
    }

    float3 AdventureTargeting::computeMoveDirection( const float3& position, const float3& cameraForward, const float2& moveInput ) const
    {
        float3        forward = _selector.hasTarget() ? float3{ _targetPosition._x - position._x, 0.0f, _targetPosition._z - position._z }
                                                      : float3{ cameraForward._x, 0.0f, cameraForward._z };
        const float32 length  = forward.getLength();
        if ( length < 1.0e-5f )
            return float3{};
        forward *= 1.0f / length;
        const float3 right{ forward._z, 0.0f, -forward._x };
        return float3{ right._x * moveInput._x + forward._x * moveInput._y, 0.0f, right._z * moveInput._x + forward._z * moveInput._y };
    }

    void AdventureTargeting::refreshTargetPosition( const vector<LockOnCandidate>& listCandidate )
    {
        for ( const LockOnCandidate& candidate : listCandidate )
        {
            if ( candidate._id == _selector.getTarget() )
                _targetPosition = candidate._position;
        }
    }

    void AdventureTargeting::serializeState( StateIO& io )
    {
        io.reflected( *this );
        io.value( _selector ); // 리플렉션 밖 값 — 자기 `serializeState` 와 `Countdown` 코덱이 있다
        io.value( _evade );
        io.value( _invulnerable );
    }

} // namespace sw
