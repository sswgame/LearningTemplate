#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/ScavengerThreat.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"

#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/ScavengerCatalog.h"
#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/ScavengerExpedition.h"

namespace sw
{
    namespace
    {
        /** @brief 켠 손전등이나 걸음으로 눈에 띄면 true 입니다. */
        bool isVisibleCrew( const ScavengerExpedition::CrewMember& member, uint32 movingMask, int32 player )
        {
            return member._bLightOn == SW_TRUE || ( movingMask & ( 1u << static_cast<uint32>( player ) ) ) != 0;
        }
    } // namespace

    bool ScavengerThreat::isFrozen( const ScavengerThreatDef& def, const ScavengerExpedition& expedition ) const
    {
        for ( int32 player = 0; def._bFreezeWatched && player < expedition.getCrewCount(); ++player )
        {
            if ( expedition.findCrewMember( player )->isWatching( expedition.getFacility(), _areaID ) )
                return true;
        }
        return false;
    }

    bool ScavengerThreat::canDamage( const ScavengerThreatDef& def, const ScavengerExpedition& expedition, const vector<ScavengerNoise>& listNoise, uint32 movingMask, int32 player ) const
    {
        const ScavengerExpedition::CrewMember& member  = *expedition.findCrewMember( player );
        const bool                             bInArea = member.isDead() == false && member._areaID == _areaID;
        if ( bInArea == false || isFrozen( def, expedition ) )
            return false;
        if ( def._hunt == ScavengerHunt::Sight )
            return isVisibleCrew( member, movingMask, player );
        const bool bHeard = ContainerUtil::containsIf( listNoise, [this]( const ScavengerNoise& noise )
        { return noise._areaID == _areaID && noise._remaining.isActive(); } );
        return def._hunt != ScavengerHunt::Noise || bHeard;
    }

    hashed_string ScavengerThreat::computeNextArea( const ScavengerThreatDef& def, const ScavengerExpedition& expedition, const vector<ScavengerNoise>& listNoise, uint32 movingMask ) const
    {
        const ScavengerFacility& facility  = expedition.getFacility();
        const int32              crewCount = expedition.getCrewCount();
        if ( isFrozen( def, expedition ) )
            return _areaID;
        const AreaRoutes routes = facility.computeRoutes( _areaID );
        hashed_string    next{};
        optional<int32>  nearestStep;
        const auto       consider = [&]( const hashed_string& targetID )
        {
            const optional<int32> step = routes.findStepCount( targetID );
            if ( step.has_value() == false )
                return;
            if ( nearestStep.has_value() && *step >= *nearestStep )
                return;
            nearestStep = step;
            next        = *step > 0 ? routes.findNextArea( targetID ) : _areaID;
        };
        if ( def._hunt == ScavengerHunt::Noise )
        {
            for ( const ScavengerNoise& noise : listNoise )
            {
                const optional<int32> separation = routes.findStepCount( noise._areaID );
                const bool            bHeard     = separation.has_value() && *separation <= noise._reach;
                if ( noise._remaining.isActive() && bHeard )
                    consider( noise._areaID );
            }
        }
        else
        {
            const int32 sightRange = expedition.getSensesSettings()._sightRange;
            for ( int32 player = 0; player < crewCount; ++player )
            {
                const ScavengerExpedition::CrewMember& member = *expedition.findCrewMember( player );
                if ( member.isDead() || member._areaID == ScavengerFacility::getShipAreaID() )
                    continue;
                if ( def._hunt == ScavengerHunt::Sight )
                {
                    // 켠 손전등은 sightRange 까지, 어둠 속에서는 움직이는 사람만 옆 칸까지 보인다.
                    const bool            bLit       = member._bLightOn == SW_TRUE;
                    const optional<int32> separation = routes.findStepCount( member._areaID );
                    if ( separation.has_value() == false || isVisibleCrew( member, movingMask, player ) == false )
                        continue;
                    if ( *separation > ( bLit ? sightRange : 1 ) )
                        continue;
                }
                consider( member._areaID );
            }
        }
        const bool bStays = next.empty() || ( _bIndoor == SW_TRUE ) == ( next == ScavengerFacility::getOutsideAreaID() );
        return bStays ? _areaID : next;
    }

    bool ScavengerThreat::strike( vector<ScavengerThreat>& listThreat, const ScavengerCatalog& catalog, const hashed_string& areaID, optional<ScavengerThreat>& outKilled )
    {
        outKilled = nullopt;
        for ( size_t index = 0; index < listThreat.size(); ++index )
        {
            ScavengerThreat&                threat = listThreat[index];
            const ScavengerThreatDef* const pDef   = threat._areaID == areaID ? catalog.findThreat( threat._entryID ) : nullptr;
            if ( pDef == nullptr || pDef->_health == 0 )
                continue;
            threat._stepRemaining.start( pDef->_step ); // 비틀거린다(옥토패스의 브레이크)
            if ( --threat._health <= 0 )
            {
                outKilled = threat;
                VectorUtil::removeAt( listThreat, index );
            }
            return true;
        }
        return false;
    }
} // namespace sw
