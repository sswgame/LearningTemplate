#include "pch.h"

#include "Game/Samples/Hub/MatchNet/AreaSurvivalNetSession.h"

#include "Core/Log/Logger.h"

#include "Game/Framework/Kits/Genre/Action/AreaSurvival/AreaSurvivalCatalog.h"

namespace sw
{
    namespace
    {
        struct AreaSurvivalNetSessionInternal
        {
            /** @brief `_id` 가 장비 id 인 명령입니다. `Craft` 의 레시피 id 는 만들어지는 장비 id 와 같다(장비가 아닌 id 는 읽는 쪽이 거절한다). */
            static bool hasGearID( SurvivalCommandType type )
            {
                const bool bMake = type == SurvivalCommandType::Craft || type == SurvivalCommandType::Equip;
                return bMake || type == SurvivalCommandType::Use;
            }
        };
    } // namespace

    SurvivalCommandBody AreaSurvivalNetTraits::makeBody( const AreaSurvivalCatalog& catalog, const SurvivalCommand& command )
    {
        SurvivalCommandBody body;
        body._type     = command._type;
        body._survivor = command._survivor;
        body._value    = command._value;
        body._point    = command._point;
        body._step     = command._step;
        if ( AreaSurvivalNetSessionInternal::hasGearID( command._type ) )
        {
            const vector<SurvivalGearDef>& listGear = catalog.getGear().getAll();
            for ( size_t index = 0; index < listGear.size(); ++index )
            {
                if ( listGear[index]._id == command._id )
                    body._gearCode = static_cast<uint32>( index ) + 1;
            }
        }
        return body;
    }

    bool AreaSurvivalNetTraits::tryFromBody( const AreaSurvivalCatalog& catalog, const SurvivalCommandBody& body, SurvivalCommand& outCommand )
    {
        SurvivalCommand command;
        command._type                           = body._type;
        command._survivor                       = body._survivor;
        command._value                          = body._value;
        command._point                          = body._point;
        command._step                           = body._step;
        const vector<SurvivalGearDef>& listGear = catalog.getGear().getAll();
        const bool                     bNoCode  = body._gearCode == 0;
        if ( AreaSurvivalNetSessionInternal::hasGearID( command._type ) )
        {
            if ( bNoCode || body._gearCode > listGear.size() )
                return false;
            command._id = listGear[body._gearCode - 1]._id;
        }
        else if ( bNoCode == false )
        {
            return false;
        }
        outCommand = command;
        return true;
    }

    int32 AreaSurvivalNetTraits::findSeatSurvivor( int32 order, int32 teamCount, int32 teamSize )
    {
        if ( order < 0 || order >= teamCount * teamSize - 1 )
            return constant::invalid_index::kInt32;
        // 0 번(호스트)을 뺀 자리를 팀 1 첫 사람부터 팀을 돌아가며 채운다.
        const int32 seat = order + 1;
        return ( seat % teamCount ) * teamSize + seat / teamCount;
    }

    int32 AreaSurvivalNetTraits::findSeat( const AreaSurvivalCatalog& catalog, int32 order )
    {
        return findSeatSurvivor( order, catalog.getRules()._teamCount, catalog.getRules()._teamSize );
    }

    int32 AreaSurvivalNetTraits::countSlots( const AreaSurvivalCatalog& catalog )
    {
        return catalog.getRules()._teamCount * catalog.getRules()._teamSize;
    }

    bool AreaSurvivalNetTraits::isBot( const AreaSurvivalMatch& match, int32 survivor )
    {
        return match.getSurvivors()[static_cast<size_t>( survivor )]._bBot;
    }

    SurvivalCommand AreaSurvivalNetTraits::makeBotCommand( int32 survivor, bool bBot )
    {
        SurvivalCommand command;
        command._survivor = survivor;
        command._type     = SurvivalCommandType::SetBot;
        command._value    = bBot ? 1 : 0;
        return command;
    }

    void AreaSurvivalNetTraits::reportHandlerTaken()
    {
        SW_LOG_ERROR_ID( "AreaSurvivalNet.HandlerTaken", "[AreaSurvivalNet] the command log message range is taken by another handler - the network match cannot start" );
    }

    void AreaSurvivalNetTraits::reportSeated( int32 connectionID, int32 survivor )
    {
        SW_LOG_INFO_ID( "AreaSurvivalNet.PeerJoined", "[AreaSurvivalNet] connection %# took the remote seat of survivor %#", connectionID, survivor );
    }

    void AreaSurvivalNetTraits::reportPeerLeft( int32 connectionID )
    {
        SW_LOG_INFO_ID( "AreaSurvivalNet.PeerLeft", "[AreaSurvivalNet] connection %# left the match world", connectionID );
    }

    void AreaSurvivalNetTraits::reportDesync( uint32 step )
    {
        SW_LOG_ERROR_ID( "AreaSurvivalNet.Desync", "[AreaSurvivalNet] the server's command of step %# does not apply here - the matches diverged", step );
    }
} // namespace sw
