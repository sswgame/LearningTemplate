#include "pch.h"

#include "Engine/Object/GameObject/Subsystem/SubsystemSimulationChunks.h"

#include "Core/Container/string.h"
#include "Core/Log/Logger.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"

namespace sw
{
    bool SubsystemSimulationChunks::write( span<const SubsystemSimulationEntry> listEntry, vector<uint8>& outBytes )
    {
        outBytes.clear();
        uint32 chunkCount = 0;
        for ( const SubsystemSimulationEntry& entry : listEntry )
        {
            chunkCount += entry._state.isCarried() ? 1u : 0u;
        }
        ByteOrderCodec::appendUint32( outBytes, chunkCount );
        vector<uint8> chunk;
        for ( const SubsystemSimulationEntry& entry : listEntry )
        {
            if ( entry._state.isCarried() == false )
                continue;
            if ( entry._pSubsystem->writeSimulationState( chunk ) == false )
                return false;
            const string_view name = entry._pSubsystem->getSubsystemName();
            ByteOrderCodec::appendUint32( outBytes, static_cast<uint32>( name.size() ) );
            outBytes.insert( outBytes.end(), name.begin(), name.end() );
            ByteOrderCodec::appendUint32( outBytes, entry._state.getVersion() );
            ByteOrderCodec::appendUint32( outBytes, static_cast<uint32>( chunk.size() ) );
            outBytes.insert( outBytes.end(), chunk.begin(), chunk.end() );
        }
        return true;
    }

    bool SubsystemSimulationChunks::restore( span<const uint8> bytes, span<const SubsystemSimulationEntry> listEntry, const SubsystemSimulationRestoreContext& context )
    {
        struct Chunk
        {
            string_view       _name;
            uint32            _version;
            span<const uint8> _bytes;
            bool              _bClaimed;
        };
        constexpr size_t kMinChunkBytes = sizeof( uint32 ) * 3;
        ByteReader       reader{ bytes.data(), bytes.size() };
        const uint32     chunkCount = reader.readCount( kMinChunkBytes );
        vector<Chunk>    listChunk;
        listChunk.reserve( chunkCount );
        for ( uint32 chunkIndex = 0; chunkIndex < chunkCount && reader.hasFailed() == false; ++chunkIndex )
        {
            Chunk chunk{};
            chunk._name               = reader.readStringView();
            chunk._version            = reader.readUint32();
            const uint32       size   = reader.readUint32();
            const uint8* const pBytes = reader.readView( size );
            chunk._bytes              = span<const uint8>{ pBytes, pBytes != nullptr ? size : 0u };
            listChunk.push_back( chunk );
        }
        if ( reader.isFullyRead() == false )
        {
            SW_LOG_ERROR_ID( "SubsystemSimulationChunks.Unread", "The subsystem simulation state of the replay key could not be read - nothing is restored" );
            return false;
        }
        vector<const Chunk*> listMatched( listEntry.size(), nullptr );
        for ( size_t entryIndex = 0; entryIndex < listEntry.size(); ++entryIndex )
        {
            const SubsystemSimulationEntry& entry = listEntry[entryIndex];
            if ( entry._state.isCarried() == false )
                continue;
            const string_view name = entry._pSubsystem->getSubsystemName();
            for ( Chunk& chunk : listChunk )
            {
                if ( chunk._bClaimed == false && chunk._name == name )
                {
                    chunk._bClaimed         = true;
                    listMatched[entryIndex] = &chunk;
                    break;
                }
            }
            if ( listMatched[entryIndex] == nullptr )
            {
                SW_LOG_ERROR_ID( "SubsystemSimulationChunks.Missing", "The replay key carries no simulation state for subsystem '%#' - nothing is restored", name );
                return false;
            }
            if ( listMatched[entryIndex]->_version != entry._state.getVersion() )
            {
                SW_LOG_ERROR_ID( "SubsystemSimulationChunks.Version", "The replay key carries version %# of the simulation state of subsystem '%#' but this build reads version %# - nothing is restored",
                                 listMatched[entryIndex]->_version, name, entry._state.getVersion() );
                return false;
            }
        }
        for ( const Chunk& chunk : listChunk )
        {
            if ( chunk._bClaimed == false )
            {
                SW_LOG_ERROR_ID( "SubsystemSimulationChunks.Unknown", "The replay key carries a simulation state for '%#' which is not a subsystem that carries one in this build - nothing is restored", chunk._name );
                return false;
            }
        }
        // 서브시스템 하나의 복원은 다 읽은 뒤에 입히지만, 뒤 서브시스템이 거절하면 앞 것은 이미 바뀌었다. 지금 상태를 떠 두었다가 되돌린다.
        // 떠 둔 바이트의 오브젝트 id 는 지금 id 라, 되돌릴 때는 복원 표의 지금 id 를 자기 자신에 잇는다.
        vector<vector<uint8>> listBackup( listEntry.size() );
        for ( size_t entryIndex = 0; entryIndex < listEntry.size(); ++entryIndex )
        {
            if ( listMatched[entryIndex] != nullptr && listEntry[entryIndex]._pSubsystem->writeSimulationState( listBackup[entryIndex] ) == false )
                return false;
        }
        for ( size_t entryIndex = 0; entryIndex < listEntry.size(); ++entryIndex )
        {
            const Chunk* const pChunk = listMatched[entryIndex];
            if ( pChunk == nullptr || listEntry[entryIndex]._pSubsystem->restoreSimulationState( pChunk->_bytes, context ) )
                continue;
            unordered_map<uint64, uint64> mapCurrentID;
            for ( const auto& pair : context._mapObjectID )
            {
                mapCurrentID.emplace( pair.second, pair.second );
            }
            const SubsystemSimulationRestoreContext currentContext{ mapCurrentID };
            for ( size_t undoIndex = 0; undoIndex < entryIndex; ++undoIndex )
            {
                const vector<uint8>& backup = listBackup[undoIndex];
                if ( listMatched[undoIndex] != nullptr && listEntry[undoIndex]._pSubsystem->restoreSimulationState( span<const uint8>{ backup.data(), backup.size() }, currentContext ) == false )
                    SW_LOG_ERROR_ID( "SubsystemSimulationChunks.UndoFailed", "Subsystem '%#' could not return to its state before the replay key - it keeps the key's state", listEntry[undoIndex]._pSubsystem->getSubsystemName() );
            }
            return false;
        }
        return true;
    }
} // namespace sw
