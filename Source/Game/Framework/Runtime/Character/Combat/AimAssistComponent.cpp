#include "pch.h"

#include "Game/Framework/Runtime/Character/Combat/AimAssistComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

namespace sw
{
    AimAssistComponent::AimAssistComponent( GameObject& owner )
        : Component{ owner }
        , _bGamepadPullOnly{ SW_TRUE }
        , _reserved{ 0 }
    {
        setCanEverTick( false );
    }

    float2 AimAssistComponent::update( const AimAssistFrame& frame, const vector<LockOnCandidate>& listCandidate )
    {
        _aimError = -1.0f;
        if ( frame._bAim == false )
        {
            _selector.release();
            return float2{ 0.0f, 0.0f };
        }
        LockOnRules rules;
        rules._maxDistance   = _maxDistance;
        rules._breakDistance = _maxDistance;
        rules._maxAngle      = _acquireAngle.degrees();
        rules._angleWeight   = _centerWeight;
        _selector.setSettings( rules );

        const float3 forward = OrientationUtil::computeLookDirection( frame._yaw, frame._pitch );
        if ( _selector.update( frame._eye, listCandidate, frame._step ) )
        {
            const LockOnCandidate* pHeld = VectorUtil::findBy<&LockOnCandidate::_id>( listCandidate, _selector.getTarget() );
            if ( OrientationUtil::isInCone( frame._eye, forward, _releaseAngle.degrees(), _maxDistance, pHeld->_position ) == false )
                _selector.release();
            else if ( frame._switchDirection != 0 )
                (void)_selector.cycle( frame._eye, forward, listCandidate, frame._switchDirection );
        }
        if ( _selector.hasTarget() == false )
            (void)_selector.pickBest( frame._eye, forward, listCandidate );

        const LockOnCandidate* pTarget = VectorUtil::findBy<&LockOnCandidate::_id>( listCandidate, _selector.getTarget() );
        if ( pTarget == nullptr )
            return float2{ 0.0f, 0.0f };
        const float3 toTarget    = pTarget->_position - frame._eye;
        _targetDistance          = float3::getDistance( frame._eye, pTarget->_position );
        const float32 deltaYaw   = MathUtil::wrapAngle( OrientationUtil::computeYaw( toTarget ) - frame._yaw );
        const float32 deltaPitch = OrientationUtil::computePitch( toTarget ) - frame._pitch;
        _aimError                = MathUtil::sqrt( deltaYaw * deltaYaw + deltaPitch * deltaPitch );

        const bool bDeviceAllowed = frame._bGamepad || _bGamepadPullOnly == SW_FALSE;
        if ( bDeviceAllowed == false || pTarget->_bVisible == SW_FALSE )
            return float2{ 0.0f, 0.0f };
        const float32 maxStep = _pullRate * MathUtil::max( frame._step, 0.0f );
        return float2{ MathUtil::clamp( deltaYaw, -maxStep, maxStep ), MathUtil::clamp( deltaPitch, -maxStep, maxStep ) };
    }
} // namespace sw
