#include "pch.h"

#include "Game/Samples/Hub/MatchNet/LaneBattleNetSession.h"

#include "Core/Log/Logger.h"

namespace sw
{
    namespace
    {
        struct LaneBattleNetSessionInternal
        {
            static constexpr int32 kKindBits = 4;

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

    void LaneBattleNetTraits::writeCommand( BitWriter& writer, const LaneBattleCatalog& catalog, const LaneCommand& command )
    {
        uint32 code = 0;
        if ( command._kind == LaneCommandKind::Draft )
            code = LaneBattleNetSessionInternal::findCode( catalog.getChampions().getAll(), command._id );
        else if ( command._kind == LaneCommandKind::Buy || command._kind == LaneCommandKind::Sell )
            code = LaneBattleNetSessionInternal::findCode( catalog.getItems().getAll(), command._id );
        writer.writeBits( static_cast<uint32>( command._kind ), LaneBattleNetSessionInternal::kKindBits );
        writer.writeUint32( static_cast<uint32>( command._champion ) );
        writer.writeUint32( static_cast<uint32>( command._slot ) );
        writer.writeUint32( static_cast<uint32>( command._value ) );
        writer.writeFloat( command._point._x );
        writer.writeFloat( command._point._y );
        writer.writeUint32( code );
        writer.writeUint32( command._step );
    }

    bool LaneBattleNetTraits::readCommand( BitReader& reader, const LaneBattleCatalog& catalog, LaneCommand& outCommand )
    {
        LaneCommand  command;
        const uint32 kind   = reader.readBits( LaneBattleNetSessionInternal::kKindBits );
        command._champion   = static_cast<int32>( reader.readUint32() );
        command._slot       = static_cast<int32>( reader.readUint32() );
        command._value      = static_cast<int32>( reader.readUint32() );
        command._point._x   = reader.readFiniteFloat();
        command._point._y   = reader.readFiniteFloat();
        const uint32 code   = reader.readUint32();
        command._step       = reader.readUint32();
        const bool bUnknown = kind > static_cast<uint32>( LaneCommandKind::Guard );
        if ( reader.hasFailed() || bUnknown )
            return false;
        command._kind   = static_cast<LaneCommandKind>( kind );
        bool bKnownCode = code == 0;
        if ( command._kind == LaneCommandKind::Draft )
            bKnownCode = LaneBattleNetSessionInternal::readID( catalog.getChampions().getAll(), code, command._id );
        else if ( command._kind == LaneCommandKind::Buy || command._kind == LaneCommandKind::Sell )
            bKnownCode = LaneBattleNetSessionInternal::readID( catalog.getItems().getAll(), code, command._id );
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
        command._kind     = LaneCommandKind::SetBot;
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
