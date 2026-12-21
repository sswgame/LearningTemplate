#include "pch.h"

#include "Engine/Object/GameObject/Subsystem/SubsystemSimulationChunks.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/string.h"
#include "Core/Log/Logger.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSimulationRestoreContext.h"

#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

namespace sw
{
    namespace
    {
        /** @brief 리플레이 키의 서브시스템 덩이 목록입니다. 덩이 본문은 서브시스템이 쓴 바이트 그대로입니다. */
        struct SimulationChunkList
        {
            struct Chunk
            {
                string        _name;
                uint32        _version{ 0 };
                vector<uint8> _bytes;
                bool          _bClaimed{ false }; ///< 싣지 않는다 — 읽은 뒤 서브시스템과 짝지을 때만 쓴다
            };
            vector<Chunk> _listChunk;

            SW_DECLARE_STATE_IO();
        };

        void SimulationChunkList::serializeState( StateIO& io )
        {
            io.list( _listChunk, []( StateIO& entryIO, Chunk& chunk )
            {
                entryIO.value( chunk._name );
                entryIO.value( chunk._version );
                entryIO.value( chunk._bytes );
            } );
            io.end();
        }
    } // namespace

    bool SubsystemSimulationChunks::write( span<Subsystem* const> listSubsystem, vector<uint8>& outBytes )
    {
        outBytes.clear();
        SimulationChunkList list;
        for ( const Subsystem* const pSubsystem : listSubsystem )
        {
            const SubsystemSimulationState state = pSubsystem->getSimulationState();
            if ( state.isCarried() == false )
                continue;
            SimulationChunkList::Chunk& chunk = list._listChunk.emplace_back();
            if ( state.write( *pSubsystem, chunk._bytes ) == false )
                return false;
            chunk._name    = string( pSubsystem->getSubsystemName() );
            chunk._version = state.getVersion();
        }
        Archive arch;
        list.writeState( arch );
        if ( arch.isOk() == false )
            return false;
        outBytes.assign( arch.getData(), arch.getData() + arch.getSize() );
        return true;
    }

    bool SubsystemSimulationChunks::restore( span<const uint8> bytes, span<Subsystem* const> listSubsystem, const SubsystemSimulationRestoreContext& context )
    {
        using Chunk = SimulationChunkList::Chunk;
        SimulationChunkList list;
        Archive             arch( bytes.data(), bytes.size() );
        if ( list.readState( arch ) == false )
        {
            SW_LOG_ERROR_ID( "SubsystemSimulationChunks.Unread", "The subsystem simulation state of the replay key could not be read - nothing is restored" );
            return false;
        }
        vector<Chunk>&       listChunk = list._listChunk;
        vector<const Chunk*> listMatched( listSubsystem.size(), nullptr );
        for ( size_t entryIndex = 0; entryIndex < listSubsystem.size(); ++entryIndex )
        {
            const SubsystemSimulationState state = listSubsystem[entryIndex]->getSimulationState();
            if ( state.isCarried() == false )
                continue;
            const string_view name   = listSubsystem[entryIndex]->getSubsystemName();
            Chunk* const      pChunk = VectorUtil::findIf( listChunk, [name]( const Chunk& chunk )
                 { return chunk._bClaimed == false && string_view( chunk._name ) == name; } );
            if ( pChunk != nullptr )
            {
                pChunk->_bClaimed       = true;
                listMatched[entryIndex] = pChunk;
            }
            if ( listMatched[entryIndex] == nullptr )
            {
                SW_LOG_ERROR_ID( "SubsystemSimulationChunks.Missing", "The replay key carries no simulation state for subsystem '%#' - nothing is restored", name );
                return false;
            }
            if ( listMatched[entryIndex]->_version != state.getVersion() )
            {
                SW_LOG_ERROR_ID( "SubsystemSimulationChunks.Version", "The replay key carries version %# of the simulation state of subsystem '%#' but this build reads version %# - nothing is restored",
                                 listMatched[entryIndex]->_version, name, state.getVersion() );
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
        vector<vector<uint8>> listBackup( listSubsystem.size() );
        for ( size_t entryIndex = 0; entryIndex < listSubsystem.size(); ++entryIndex )
        {
            if ( listMatched[entryIndex] != nullptr && listSubsystem[entryIndex]->getSimulationState().write( *listSubsystem[entryIndex], listBackup[entryIndex] ) == false )
                return false;
        }
        for ( size_t entryIndex = 0; entryIndex < listSubsystem.size(); ++entryIndex )
        {
            const Chunk* const pChunk = listMatched[entryIndex];
            if ( pChunk == nullptr || listSubsystem[entryIndex]->getSimulationState().restore( *listSubsystem[entryIndex], span<const uint8>{ pChunk->_bytes.data(), pChunk->_bytes.size() }, context ) )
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
                if ( listMatched[undoIndex] != nullptr && listSubsystem[undoIndex]->getSimulationState().restore( *listSubsystem[undoIndex], span<const uint8>{ backup.data(), backup.size() }, currentContext ) == false )
                    SW_LOG_ERROR_ID( "SubsystemSimulationChunks.UndoFailed", "Subsystem '%#' could not return to its state before the replay key - it keeps the key's state", listSubsystem[undoIndex]->getSubsystemName() );
            }
            return false;
        }
        return true;
    }
} // namespace sw
