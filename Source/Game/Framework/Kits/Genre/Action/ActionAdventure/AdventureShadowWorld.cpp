#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureShadowWorld.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

namespace sw
{
    namespace
    {
        bool isNear( const float2& lhs, const float2& rhs, float32 radius )
        {
            return float2::getDistanceSquared( lhs, rhs ) <= radius * radius;
        }
    } // namespace

    bool AdventureShadowWorldRules::isBlocked( AdventureWorldLayer layer, const float2& position ) const
    {
        for ( const AdventureLayerWallDef& wall : _walls )
        {
            const bool bInsideX = wall._min._x <= position._x && position._x <= wall._max._x;
            const bool bInsideY = wall._min._y <= position._y && position._y <= wall._max._y;
            const bool bInside  = bInsideX && bInsideY;
            if ( wall._layer == layer && bInside )
                return true;
        }
        return false;
    }

    bool AdventureShadowWorldRules::validate() const
    {
        if ( _fragments.empty() )
            return true;
        if ( _charmFlag.isValid() == false )
        {
            SW_LOG_ERROR_ID( "Adventure.FragmentsNeedCharm", "Adventure: 겹세계에 조각이 있는데 부적 깃발(_charmFlag)이 없다 - 다 모아도 되찾는 것이 없다" );
            return false;
        }
        for ( size_t index = 1; index < _fragments.size(); ++index )
        {
            for ( size_t other = 0; other < index; ++other )
            {
                if ( _fragments[other]._id != _fragments[index]._id )
                    continue;
                SW_LOG_ERROR_ID( "Adventure.FragmentIDRepeated", "Adventure: 조각 id '%#' 가 둘이다 - 다 모을 수 없다", _fragments[index]._id.c_str() );
                return false;
            }
        }
        return true;
    }

    bool AdventureShadowWorld::isAtPortal( const AdventureShadowWorldRules& rules, const float2& position ) const
    {
        bool bAtPortal = _bHasReturnPortal == SW_TRUE && isNear( position, _returnPortal, rules._portalRadius );
        for ( const float2& portal : rules._portals )
        {
            bAtPortal = bAtPortal || isNear( position, portal, rules._portalRadius );
        }
        return bAtPortal;
    }

    const AdventureShadowFragmentDef* AdventureShadowWorld::collectFragment( const AdventureShadowWorldRules& rules, const float2& position )
    {
        if ( _layer != AdventureWorldLayer::Shadow )
            return nullptr;
        for ( const AdventureShadowFragmentDef& fragment : rules._fragments )
        {
            if ( hasFragment( fragment._id ) || isNear( position, fragment._at, rules._fragmentRadius ) == false )
                continue;
            _collectedFragments.push_back( fragment._id );
            return &fragment;
        }
        return nullptr;
    }

    bool AdventureShadowWorld::hasFragment( const hashed_string& id ) const
    {
        return VectorUtil::contains( _collectedFragments, id );
    }

    bool AdventureShadowWorld::hasAllFragments( const AdventureShadowWorldRules& rules ) const
    {
        for ( const AdventureShadowFragmentDef& fragment : rules._fragments )
        {
            if ( hasFragment( fragment._id ) == false )
                return false;
        }
        return rules._fragments.empty() == false;
    }

    AdventureWorldShift AdventureShadowWorld::shift( const AdventureShadowWorldRules& rules, const float2& position, bool bHasCharm )
    {
        if ( _layer == AdventureWorldLayer::Shadow )
        {
            // 거울: 빛 세계의 그 자리가 벽 안이면 튕겨 돌아온다
            if ( rules.isBlocked( AdventureWorldLayer::Light, position ) )
                return AdventureWorldShift::Blocked;
            _layer            = AdventureWorldLayer::Light;
            _bTransformed     = SW_FALSE;
            _drainElapsed     = 0.0f;
            _returnPortal     = position;
            _bHasReturnPortal = SW_TRUE;
            return AdventureWorldShift::Returned;
        }
        if ( isAtPortal( rules, position ) == false )
            return AdventureWorldShift::NoPortal;
        if ( rules.isBlocked( AdventureWorldLayer::Shadow, position ) )
            return AdventureWorldShift::Blocked;
        // 거울이 남긴 틈은 한 번 쓰면 사라진다(씬의 틈은 남는다)
        if ( _bHasReturnPortal == SW_TRUE && isNear( position, _returnPortal, rules._portalRadius ) )
            _bHasReturnPortal = SW_FALSE;
        _layer        = AdventureWorldLayer::Shadow;
        _bTransformed = bHasCharm ? SW_FALSE : SW_TRUE;
        _drainElapsed = 0.0f;
        return AdventureWorldShift::Entered;
    }

    int32 AdventureShadowWorld::update( const AdventureShadowWorldRules& rules, const float2& position, float32 deltaTime, bool bHasCharm )
    {
        if ( bHasCharm )
            _bTransformed = SW_FALSE;
        bool bSafe = _layer != AdventureWorldLayer::Shadow || rules._drainQuarters <= 0;
        for ( const float2& lamp : rules._lamps )
        {
            bSafe = bSafe || isNear( position, lamp, rules._lampRadius );
        }
        if ( bSafe )
        {
            _drainElapsed = 0.0f; // 등불에 닿으면 다시 처음부터 센다
            return 0;
        }
        _drainElapsed += deltaTime;
        const float32 interval = rules._drainInterval.toSecondsFloat32();
        if ( _drainElapsed < interval )
            return 0;
        _drainElapsed -= interval;
        return rules._drainQuarters;
    }

    void AdventureShadowWorld::returnToLight()
    {
        _layer        = AdventureWorldLayer::Light;
        _bTransformed = SW_FALSE;
        _drainElapsed = 0.0f;
    }
} // namespace sw
