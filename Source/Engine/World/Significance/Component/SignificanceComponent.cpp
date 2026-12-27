#include "pch.h"

#include "Engine/World/Significance/Component/SignificanceComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/TickSchedule.h"

namespace sw
{
    uint32 SignificanceTierCatalog::findTier( float32 distance ) const
    {
        uint32 tier = 0;
        while ( tier + 1 < _listTier.size() && distance > _listTier[tier]._maxDistance )
        {
            ++tier;
        }
        return tier;
    }

    uint32 SignificanceTierCatalog::classify( float32 distance, uint32 previousTier ) const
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
        , _bScored{ SW_FALSE }
        , _bSimplified{ SW_FALSE }
    {
    }

    uint32 SignificanceComponent::findFramePeriod( const GameObject& object )
    {
        const SignificanceComponent* const pSignificance = object.getComponent<SignificanceComponent>();
        return pSignificance != nullptr && pSignificance->isActiveSelf() ? pSignificance->getFramePeriod() : 1u;
    }

    bool SignificanceComponent::isSimplifiedObject( const GameObject& object )
    {
        const SignificanceComponent* const pSignificance = object.getComponent<SignificanceComponent>();
        return pSignificance != nullptr && pSignificance->isActiveSelf() && pSignificance->isSimplified();
    }

    uint32 SignificanceComponent::updateScoreTier( float32 score, const SignificanceTierCatalog& table )
    {
        const bool bJumped = _bScored == SW_FALSE || MathUtil::abs( score - _lastScore ) > table._hysteresis;
        _scoreTier         = bJumped ? table.findTier( score ) : table.classify( score, _scoreTier );
        _lastScore         = score;
        _bScored           = SW_TRUE;
        return _scoreTier;
    }

    void SignificanceComponent::advance( uint32 tier, uint32 framePeriod, bool bSimplified, Duration delta, uint64 frameIndex )
    {
        _turnDuration = Duration::zero();
        if ( delta <= Duration::zero() )
            return; // 멈춘 프레임은 차례가 없다
        const bool bRaised = tier < _tier;
        _tier              = tier;
        _framePeriod       = MathUtil::max( framePeriod, 1u );
        _bSimplified       = bSimplified ? SW_TRUE : SW_FALSE;
        _waitDuration += delta;
        // 위상은 오브젝트 이름의 해시다 — 같은 프레임에 내려간 것들이 한 프레임에 몰리지 않는다. id 는 할당 순서를 따라 서버 · 클라이언트 · 다시 연 씬마다 다르다
        const uint32 phase = static_cast<uint32>( getOwner().getName().getHash() % _framePeriod );
        if ( bRaised == false && TickSchedule::isOnFrame( frameIndex, phase, _framePeriod ) == false )
            return;
        _turnDuration = _waitDuration;
        _waitDuration = Duration::zero();
    }
} // namespace sw
