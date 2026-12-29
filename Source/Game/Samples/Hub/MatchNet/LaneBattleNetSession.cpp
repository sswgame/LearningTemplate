#include "pch.h"

#include "Game/Samples/Hub/MatchNet/LaneBattleNetSession.h"

#include "Core/Log/Logger.h"

namespace sw
{
    namespace
    {
        struct LaneBattleNetSessionInternal
        {
            /** @brief 종류마다 `_id` 가 가리키는 목록의 번호 + 1 입니다. 목록이 없는 종류 · 없는 id 는 0 입니다. */
            template <typename TDef>
            static uint32 findCode( const vector<TDef>& listDef, const hashed_string& id )
            {
                for ( size_t index = 0; index < listDef.size(); ++index )
                {
                    if ( listDef[index]._id == id )
                        return static_cast<uint32>( index ) + 1;
                }
                return 0;
            }

            template <typename TDef>
            static bool readID( const vector<TDef>& listDef, uint32 code, hashed_string& outID )
            {
                if ( code == 0 )
                    return true;
                if ( code > listDef.size() )
                    return false;
                outID = listDef[code - 1]._id;
                return true;
            }
        };
    } // namespace

    LaneCommandBody LaneBattleNetTraits::makeBody( const LaneBattleCatalog& catalog, const LaneCommand& command )
    {
        LaneCommandBody body;
        body._type                  = command._type;
        body._champion              = command._champion;
        body._slot                  = command._slot;
        body._value                 = command._value;
        body._point                 = command._point;
        body._step                  = command._step;
        const LaneCommandInfo& info = LaneCommandInfo::get( command._type );
        if ( info._bNamesChampion )
            body._idCode = LaneBattleNetSessionInternal::findCode( catalog.getChampions().getAll(), command._id );
        else if ( info._bNamesItem )
            body._idCode = LaneBattleNetSessionInternal::findCode( catalog.getItems().getAll(), command._id );
        return body;
    }

    bool LaneBattleNetTraits::tryFromBody( const LaneBattleCatalog& catalog, const LaneCommandBody& body, LaneCommand& outCommand )
    {
        LaneCommand command;
        command._type     = body._type;
        command._champion = body._champion;
        command._slot     = body._slot;
        command._value    = body._value;
        command._point    = body._point;
        command._step     = body._step;
        bool bKnownCode   = body._idCode == 0;
        if ( command._type >= LaneCommandType::Count )
            return false;
        const LaneCommandInfo& info = LaneCommandInfo::get( command._type );
        if ( info._bNamesChampion )
            bKnownCode = LaneBattleNetSessionInternal::readID( catalog.getChampions().getAll(), body._idCode, command._id );
        else if ( info._bNamesItem )
            bKnownCode = LaneBattleNetSessionInternal::readID( catalog.getItems().getAll(), body._idCode, command._id );
        if ( bKnownCode == false )
            return false;
        outCommand = command;
        return true;
    }

    int32 LaneBattleNetTraits::findSeatChampion( int32 order, int32 teamSize )
    {
        // 0 번은 호스트다. 원격 자리는 팀 1 첫 챔피언부터 두 팀을 번갈아 채운다.
        if ( order < 0 || order >= teamSize * LaneBattleMatch::kTeamCount - 1 )
            return kNoLaneIndex;
        return order % 2 == 0 ? teamSize + order / 2 : ( order + 1 ) / 2;
    }

    int32 LaneBattleNetTraits::findSeat( const LaneBattleCatalog& catalog, int32 order )
    {
        return findSeatChampion( order, catalog.getRules()._teamSize );
    }

    int32 LaneBattleNetTraits::countSlots( const LaneBattleCatalog& catalog )
    {
        return catalog.getRules()._teamSize * LaneBattleMatch::kTeamCount;
    }

    bool LaneBattleNetTraits::isBot( const LaneBattleMatch& match, int32 champion )
    {
        return match.getChampions()[static_cast<size_t>( champion )]._bBot;
    }

    LaneCommand LaneBattleNetTraits::makeBotCommand( int32 champion, bool bBot )
    {
        LaneCommand command;
        command._champion = champion;
        command._type     = LaneCommandType::SetBot;
        command._value    = bBot ? 1 : 0;
        return command;
    }

    void LaneBattleNetTraits::reportHandlerTaken()
    {
        SW_LOG_ERROR_ID( "LaneBattleNet.HandlerTaken", "[LaneBattleNet] the command log message range is taken by another handler - the network match cannot start" );
    }

    void LaneBattleNetTraits::reportSeated( int32 connectionID, int32 champion )
    {
        SW_LOG_INFO_ID( "LaneBattleNet.PeerJoined", "[LaneBattleNet] connection %# took the remote seat of champion %#", connectionID, champion );
    }

    void LaneBattleNetTraits::reportPeerLeft( int32 connectionID )
    {
        SW_LOG_INFO_ID( "LaneBattleNet.PeerLeft", "[LaneBattleNet] connection %# left the match world", connectionID );
    }

    void LaneBattleNetTraits::reportDesync( uint32 step )
    {
        SW_LOG_ERROR_ID( "LaneBattleNet.Desync", "[LaneBattleNet] the server's command of step %# does not apply here - the matches diverged", step );
    }
} // namespace sw
