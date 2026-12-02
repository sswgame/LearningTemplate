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
        for ( uint32 chunkIndex = 0; chunkIndex < chunkCount && reader.hasOverflowed() == false; ++chunkIndex )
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
        for ( size_t entryIndex = 0; entryIndex < listEntry.size(); ++entryIndex )
        {
            const Chunk* const pChunk = listMatched[entryIndex];
            if ( pChunk != nullptr && listEntry[entryIndex]._pSubsystem->restoreSimulationState( pChunk->_bytes, context ) == false )
                return false;
        }
        return true;
    }
} // namespace sw
