#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSCommand.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

namespace sw
{
    void RTSCommand::serializeState( StateIO& io )
    {
        io.enumValue( _type, RTSCommandType::Count );
        io.validate( _type != RTSCommandType::Count );
        io.list( _listUnit, sizeof( uint64 ), [&io]( RTSUnitID& unitID )
        { io.value( unitID ); } );
        io.validate( static_cast<int32>( _listUnit.size() ) <= kMaxUnitCount );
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

    bool RTSCommand::writeList( const vector<RTSCommand>& listCommand, vector<uint8>& outBytes )
    {
        outBytes.clear();
        // `serializeState` 의 상한 검사는 읽을 때만 걸린다(`StateIO::validate`). 쓰기에서 거르지 않으면 상대가 거절할 바이트를 보낸다.
        for ( const RTSCommand& command : listCommand )
        {
            if ( static_cast<int32>( command._listUnit.size() ) <= kMaxUnitCount )
                continue;
            SW_LOG_ERROR_ID( "RTSCommand.WriteTooManyUnits", "RTS command holds %# units, over the limit %# - the command list is not written", command._listUnit.size(), kMaxUnitCount );
            return false;
        }
        Archive archive;
        StateIO io( archive );
        io.header( kFormat );
        vector<RTSCommand> listCopy = listCommand; // `list` 는 쓰기에도 고칠 수 있는 목록을 받는다(값은 바꾸지 않는다)
        io.list( listCopy, sizeof( uint8 ) + sizeof( uint32 ), [&io]( RTSCommand& command )
        { command.serializeState( io ); } );
        if ( archive.isOk() == false )
            return false;
        outBytes.assign( archive.getData(), archive.getData() + archive.getSize() );
        return true;
    }

    bool RTSCommand::readList( const vector<uint8>& bytes, vector<RTSCommand>& outListCommand )
    {
        outListCommand.clear();
        if ( bytes.empty() )
            return true;
        Archive archive( bytes.data(), bytes.size() );
        StateIO io( archive );
        io.header( kFormat );
        vector<RTSCommand> listCommand;
        io.list( listCommand, sizeof( uint8 ) + sizeof( uint32 ), [&io]( RTSCommand& command )
        { command.serializeState( io ); } );
        io.end();
        if ( io.isOk() == false )
            return false;
        outListCommand = std::move( listCommand );
        return true;
    }
} // namespace sw
