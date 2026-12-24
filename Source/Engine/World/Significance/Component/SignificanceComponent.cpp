#include "pch.h"

#include "Engine/World/Significance/Component/SignificanceComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"

namespace sw
{
    uint32 SignificanceTable::findTier( float32 distance ) const
    {
        uint32 tier = 0;
        while ( tier + 1 < _listTier.size() && distance > _listTier[tier]._maxDistance )
        {
            ++tier;
        }
        return tier;
    }

    uint32 SignificanceTable::classify( float32 distance, uint32 previousTier ) const
    {
        if ( _listTier.empty() )
            return 0;
        const uint32 farther = findTier( distance - _hysteresis );
        if ( farther > previousTier )
            return farther;
        const uint32 nearer = findTier( distance + _hysteresis );
        if ( nearer < previousTier )
            return nearer;
        return MathUtil::min( previousTier, static_cast<uint32>( _listTier.size() - 1 ) );
    }

    SignificanceComponent::SignificanceComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void SignificanceComponent::setTable( const hashed_string& tag, const SignificanceTable& table )
    {
        _tag   = tag;
        _table = table;
    }

    uint32 SignificanceComponent::updateDistanceTier( float32 distance )
    {
        _distanceTier = _table.classify( distance, _distanceTier );
        return _distanceTier;
    }

    void SignificanceComponent::advance( uint32 tier, Duration delta )
    {
        _turnDuration = Duration::zero();
        if ( delta <= Duration::zero() )
            return; // 멈춘 프레임은 차례를 세지 않는다
        const uint32 period  = tier < _table._listTier.size() ? MathUtil::max( _table._listTier[tier]._framePeriod, 1u ) : 1u;
        const bool   bRaised = tier < _tier;
        // 내려간 오브젝트들의 차례를 id 로 흩는다 — 같은 프레임에 내려가도 한 프레임에 몰리지 않는다
        if ( tier > _tier )
            _waitFrameCount = static_cast<uint32>( getComponentID() % period );
        _tier = tier;
        _waitDuration += delta;
        ++_waitFrameCount;
        if ( bRaised == false && _waitFrameCount < period )
            return;
        _turnDuration   = _waitDuration;
        _waitDuration   = Duration::zero();
        _waitFrameCount = 0;
    }
} // namespace sw
