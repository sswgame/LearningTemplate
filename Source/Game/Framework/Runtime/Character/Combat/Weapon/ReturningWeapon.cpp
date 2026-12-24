#include "pch.h"

#include "Game/Framework/Runtime/Character/Combat/Weapon/ReturningWeapon.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    ReturningWeapon::ReturningWeapon()
        : _listHitID{}
        , _position{}
        , _direction{}
        , _travelled{ 0.0f }
        , _phase{ ReturningWeaponPhase::Held }
        , _bCharged{ SW_FALSE }
        , _bCatchPrimed{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    bool ReturningWeapon::throwFrom( const float3& origin, const float3& direction )
    {
        const float32 length = direction.getLength();
        if ( _phase != ReturningWeaponPhase::Held || length <= MathUtil::kLooseEpsilon )
            return false;
        _phase     = ReturningWeaponPhase::Flying;
        _position  = origin;
        _direction = direction * ( 1.0f / length );
        _travelled = 0.0f;
        _listHitID.clear();
        return true;
    }

    bool ReturningWeapon::recall( const ReturningWeaponRules& rules, const float3& handPosition )
    {
        switch ( _phase )
        {
            case ReturningWeaponPhase::Held:
            {
                return false;
            }
            case ReturningWeaponPhase::Flying:
            case ReturningWeaponPhase::Stuck:
            {
                _phase        = ReturningWeaponPhase::Returning;
                _bCharged     = SW_FALSE;
                _bCatchPrimed = SW_FALSE;
                _listHitID.clear();
                return true;
            }
            case ReturningWeaponPhase::Returning:
            {
                const float32 window = static_cast<float32>( rules._catchWindow.toSeconds() );
                const float32 reach  = rules._returnSpeed * window + rules._catchRadius;
                if ( float3::getDistance( _position, handPosition ) > reach )
                    return false;
                _bCatchPrimed = SW_TRUE;
                return true;
            }
        }
        return false;
    }

    void ReturningWeapon::step( const ReturningWeaponRules& rules, GameSeconds deltaTime, const float3& handPosition, const vector<ReturningWeaponTarget>& listTarget,
                                vector<ReturningWeaponHit>& outListHit )
    {
        if ( _phase == ReturningWeaponPhase::Flying )
        {
            const float32 stepLength = MathUtil::min( rules._throwSpeed * deltaTime.count(), rules._range - _travelled );
            const float3  next       = _position + _direction * stepLength;
            const size_t  before     = outListHit.size();
            collectHits( rules, _position, next, listTarget, outListHit );
            _travelled += stepLength;
            _position         = next;
            const bool bEnded = _travelled >= rules._range - MathUtil::kLooseEpsilon;
            if ( outListHit.size() != before || bEnded )
                _phase = ReturningWeaponPhase::Stuck;
            return;
        }
        if ( _phase != ReturningWeaponPhase::Returning )
            return;
        const float3  toHand     = handPosition - _position;
        const float32 distance   = toHand.getLength();
        const float32 stepLength = rules._returnSpeed * deltaTime.count();
        const bool    bArrived   = distance <= stepLength + rules._catchRadius;
        const float3  next       = bArrived ? handPosition : _position + toHand * ( stepLength / distance );
        collectHits( rules, _position, next, listTarget, outListHit );
        _position = next;
        if ( bArrived )
        {
            _phase        = ReturningWeaponPhase::Held;
            _bCharged     = _bCatchPrimed;
            _bCatchPrimed = SW_FALSE;
        }
    }

    void ReturningWeapon::collectHits( const ReturningWeaponRules& rules, const float3& from, const float3& to, const vector<ReturningWeaponTarget>& listTarget,
                                       vector<ReturningWeaponHit>& outListHit )
    {
        const bool bReturning = _phase == ReturningWeaponPhase::Returning;
        for ( const ReturningWeaponTarget& target : listTarget )
        {
            const float32 reach = rules._radius + target._radius;
            const bool    bSkip = VectorUtil::contains( _listHitID, target._id ) || float3::getDistanceSquaredToSegment( target._position, from, to ) > reach * reach;
            if ( bSkip )
                continue;
            _listHitID.push_back( target._id );
            ReturningWeaponHit hit{};
            hit._targetID   = target._id;
            hit._bReturning = bReturning;
            hit._damage     = bReturning ? rules._returnDamage : rules._throwDamage * ( isCharged() ? rules._perfectCatchScale : 1.0f );
            outListHit.push_back( hit );
        }
    }
} // namespace sw
