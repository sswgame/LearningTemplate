#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSCommand.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

namespace sw
{
    void RTSCommand::serializeState( StateIO& io )
    {
        io.enumValue( _kind, RTSCommandKind::Count );
        io.validate( _kind != RTSCommandKind::Count );
        io.list( _unitList, sizeof( uint64 ), [&io]( RTSUnitID& unitID )
        { io.value( unitID ); } );
        io.validate( static_cast<int32>( _unitList.size() ) <= kMaxUnitCount );
        io.value( _target );
        io.value( _targetID );
        io.value( _defID );
        io.value( _boughtResource );
        io.value( _cell );
        io.flag( _bQueue );
        io.flag( _bAttackMove );
        io.flag( _bFormation );
        io.enumValue( _stance, RTSStance::Passive );
    }

    bool RTSCommand::writeList( const vector<RTSCommand>& commands, vector<uint8>& outBytes )
    {
        outBytes.clear();
        // `serializeState` 의 상한 검사는 읽을 때만 걸린다(`StateIO::validate`). 쓰기에서 거르지 않으면 상대가 거절할 바이트를 보낸다.
        for ( const RTSCommand& command : commands )
        {
            if ( static_cast<int32>( command._unitList.size() ) <= kMaxUnitCount )
                continue;
            SW_LOG_ERROR_ID( "RTSCommand.WriteTooManyUnits", "RTS command holds %# units, over the limit %# - the command list is not written", command._unitList.size(), kMaxUnitCount );
            return false;
        }
        Archive archive;
        StateIO io( archive );
        io.header( kFormat );
        vector<RTSCommand> copies = commands; // `list` 는 쓰기에도 고칠 수 있는 목록을 받는다(값은 바꾸지 않는다)
        io.list( copies, sizeof( uint8 ) + sizeof( uint32 ), [&io]( RTSCommand& command )
        { command.serializeState( io ); } );
        if ( archive.isOk() == false )
            return false;
        outBytes.assign( archive.getData(), archive.getData() + archive.getSize() );
        return true;
    }

    bool RTSCommand::readList( const vector<uint8>& bytes, vector<RTSCommand>& outCommands )
    {
        outCommands.clear();
        if ( bytes.empty() )
            return true;
        Archive archive( bytes.data(), bytes.size() );
        StateIO io( archive );
        io.header( kFormat );
        vector<RTSCommand> commands;
        io.list( commands, sizeof( uint8 ) + sizeof( uint32 ), [&io]( RTSCommand& command )
        { command.serializeState( io ); } );
        io.end();
        if ( io.isOk() == false )
            return false;
        outCommands = std::move( commands );
        return true;
    }
} // namespace sw
