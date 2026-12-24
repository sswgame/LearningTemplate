#include "pch.h"

#include "Game/Framework/Runtime/Character/Combat/LockOnSelector.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

namespace sw
{
    namespace
    {
        // 거리는 3D 다(`float3::getDistance`) — 공중 대상 · 높낮이가 있는 록온도 같은 기준.
        struct LockOnSelectorInternal
        {
            /** @brief 앞 방향과 이루는 각(도, 0..180)입니다. */
            static float32 computeAngle( const float3& eye, const float3& forward, const float3& position )
            {
                const float3  toTarget = position - eye;
                const float32 length   = toTarget.getLength() * forward.getLength();
                if ( length < MathUtil::kEpsilon )
                    return 0.0f;
                const float32 cosine = MathUtil::clamp( toTarget.dot( forward ) / length, -1.0f, 1.0f );
                return MathUtil::acos( cosine ) * MathUtil::kRadianToDegree;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    float32 LockOnSelector::computeYawOffset( const float3& eye, const float3& forward, const float3& position )
    {
        const float32 forwardYaw = OrientationUtil::computeYaw( forward );
        const float32 targetYaw  = OrientationUtil::computeYaw( position - eye );
        return MathUtil::wrapAngle( targetYaw - forwardYaw ) * MathUtil::kRadianToDegree;
    }

    bool LockOnSelector::isInReach( const LockOnRules& rules, const float3& eye, const float3& forward, const float3& position )
    {
        if ( float3::getDistance( eye, position ) > rules._maxDistance )
            return false;
        return rules._maxAngle >= LockOnRules::kAllAngles || LockOnSelectorInternal::computeAngle( eye, forward, position ) <= rules._maxAngle;
    }

    uint64 LockOnSelector::findBest( const LockOnRules& rules, const float3& eye, const float3& forward, const vector<LockOnCandidate>& listCandidate )
    {
        uint64  bestID    = 0;
        float32 bestScore = MathUtil::kMaxFloat;
        bool    bVisible  = false;
        for ( const LockOnCandidate& candidate : listCandidate )
        {
            const bool bCandidateVisible = candidate._bVisible == SW_TRUE;
            const bool bHiddenRefused    = bCandidateVisible == false && ( rules._bHiddenWhenNoneVisible == false || bVisible );
            const bool bRefused          = candidate._id == 0 || bHiddenRefused;
            if ( bRefused || isInReach( rules, eye, forward, candidate._position ) == false )
                continue;
            const float32 distance      = float3::getDistance( eye, candidate._position );
            const float32 angle         = LockOnSelectorInternal::computeAngle( eye, forward, candidate._position );
            const float32 score         = distance / rules._maxDistance + angle / MathUtil::max( 1.0f, rules._maxAngle ) * rules._angleWeight - candidate._priority;
            const bool    bFirstVisible = bCandidateVisible && bVisible == false;
            if ( bFirstVisible || score < bestScore )
            {
                bestScore = score;
                bestID    = candidate._id;
                bVisible  = bCandidateVisible;
            }
        }
        return bestID;
    }

    uint64 LockOnSelector::pickBest( const float3& eye, const float3& forward, const vector<LockOnCandidate>& listCandidate )
    {
        _target     = findBest( _settings, eye, forward, listCandidate );
        _hiddenTime = 0.0f;
        return _target;
    }

    uint64 LockOnSelector::cycle( const float3& eye, const float3& forward, const vector<LockOnCandidate>& listCandidate, int32 direction )
    {
        const LockOnCandidate* pCurrent   = VectorUtil::findBy<&LockOnCandidate::_id>( listCandidate, _target );
        const float32          currentYaw = pCurrent != nullptr ? computeYawOffset( eye, forward, pCurrent->_position ) : 0.0f;
        uint64                 bestID     = 0;
        float32                bestGap    = MathUtil::kMaxFloat;
        for ( const LockOnCandidate& candidate : listCandidate )
        {
            const bool bSkipCandidate = candidate._id == _target || candidate._id == 0 || candidate._bVisible == SW_FALSE ||
                                        isInReach( _settings, eye, forward, candidate._position ) == false;
            if ( bSkipCandidate )
                continue;
            const float32 gap = ( computeYawOffset( eye, forward, candidate._position ) - currentYaw ) * static_cast<float32>( direction >= 0 ? 1 : -1 );
            if ( 0.0f < gap && gap < bestGap )
            {
                bestGap = gap;
                bestID  = candidate._id;
            }
        }
        if ( bestID != 0 )
        {
            _target     = bestID;
            _hiddenTime = 0.0f;
        }
        return _target;
    }

    bool LockOnSelector::update( const float3& eye, const vector<LockOnCandidate>& listCandidate, float32 deltaTime )
    {
        if ( _target == 0 )
            return false;
        const LockOnCandidate* pTarget = VectorUtil::findBy<&LockOnCandidate::_id>( listCandidate, _target );
        if ( pTarget == nullptr || float3::getDistance( eye, pTarget->_position ) > _settings._breakDistance )
        {
            release();
            return false;
        }
        _hiddenTime = pTarget->_bVisible == SW_TRUE ? 0.0f : _hiddenTime + deltaTime;
        if ( _hiddenTime > _settings._lostSightGrace.toSecondsFloat32() ) // 누적기(`_hiddenTime`)와 같은 float 로 견준다
        {
            release();
            return false;
        }
        return true;
    }

    void LockOnSelector::release()
    {
        _target     = 0;
        _hiddenTime = 0.0f;
    }

} // namespace sw
