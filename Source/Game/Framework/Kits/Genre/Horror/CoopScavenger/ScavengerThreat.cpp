#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/ScavengerThreat.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/ScavengerCatalog.h"
#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/ScavengerExpedition.h"

namespace sw
{
    hashed_string ScavengerThreat::computeNextArea( const ScavengerThreatDef& def, const ScavengerExpedition& expedition, const vector<ScavengerNoise>& listNoise, uint32 movingMask ) const
    {
        const ScavengerFacility& facility  = expedition.getFacility();
        const int32              crewCount = expedition.getCrewCount();
        for ( int32 player = 0; def._bFreezeWatched && player < crewCount; ++player )
        {
            if ( expedition.findCrewMember( player )->isWatching( facility, _areaID ) )
                return _areaID;
        }
        vector<hashed_string> listPath;
        hashed_string         next{};
        size_t                nearestStep = 0;
        const auto            consider    = [&]( const hashed_string& targetID )
        {
            if ( facility.getGraph().tryGetPath( _areaID, targetID, facility.getFlags(), listPath ) == false )
                return;
            if ( nearestStep != 0 && listPath.size() >= nearestStep )
                return;
            nearestStep = listPath.size();
            next        = listPath.size() > 1 ? listPath[1] : _areaID;
        };
        if ( def._hunt == ScavengerHunt::Noise )
        {
            for ( const ScavengerNoise& noise : listNoise )
            {
                const optional<int32> separation = facility.computeStepDistance( _areaID, noise._areaID );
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
                const ScavengerCrewMember& member = *expedition.findCrewMember( player );
                if ( member.isDead() || member._areaID == ScavengerFacility::getShipAreaID() )
                    continue;
                if ( def._hunt == ScavengerHunt::Sight )
                {
                    // 켠 손전등은 sightRange 까지, 어둠 속에서는 움직이는 사람만 옆 칸까지 보인다.
                    const bool            bLit       = member._bLightOn == SW_TRUE;
                    const bool            bMoving    = ( movingMask & ( 1u << static_cast<uint32>( player ) ) ) != 0;
                    const optional<int32> separation = facility.computeStepDistance( _areaID, member._areaID );
                    const bool            bVisible   = bLit || bMoving;
                    if ( separation.has_value() == false || bVisible == false )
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
