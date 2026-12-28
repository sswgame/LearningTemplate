#include "pch.h"

#include "Game/Samples/Hub/HarborRunner/HarborMissionRules.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    HarborMissionResult HarborMissionRules::evaluateArrival( float32 spotDistance, bool bDriving, bool bNeedsVehicle ) const
    {
        const bool bCarried = bNeedsVehicle == false || bDriving;
        return spotDistance <= _reachRadius && bCarried ? HarborMissionResult::Done : HarborMissionResult::Ongoing;
    }

    HarborMissionResult HarborMissionRules::evaluateTail( HarborTailTimer& inoutTimer, float32 targetDistance, bool bTargetArrived, GameSeconds frameTime ) const
    {
        const float32 deltaTime  = frameTime.count();
        inoutTimer._tooCloseTime = targetDistance < _detectDistance ? inoutTimer._tooCloseTime + deltaTime : 0.0f;
        inoutTimer._tooFarTime   = targetDistance > _loseDistance ? inoutTimer._tooFarTime + deltaTime : 0.0f;
        const bool bDetected     = inoutTimer._tooCloseTime > _detectGrace.toSecondsFloat32();
        const bool bLost         = inoutTimer._tooFarTime > _loseGrace.toSecondsFloat32();
        if ( bDetected || bLost )
            return HarborMissionResult::Failed;
        return bTargetArrived && targetDistance <= _loseDistance ? HarborMissionResult::Done : HarborMissionResult::Ongoing;
    }

    HarborMissionResult HarborMissionRules::evaluateEscape( int32 wantedLevel, optional<float32> lawmanDistance ) const
    {
        if ( wantedLevel <= 0 )
            return HarborMissionResult::Done;
        const bool bCaught = lawmanDistance.has_value() && *lawmanDistance <= _arrestDistance;
        return bCaught ? HarborMissionResult::Failed : HarborMissionResult::Ongoing;
    }

    int64 HarborMissionRules::computeFine( int32 bounty, int64 balance )
    {
        return MathUtil::clamp( static_cast<int64>( bounty ), int64{ 0 }, MathUtil::max( balance, int64{ 0 } ) );
    }
} // namespace sw
