#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/GimmickSnapshotCodec.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Serialization/ByteReader.h"

#include "Engine/Serialization/Layout/LayoutSerializer.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationServer.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickStateSnapshot.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        /** @brief 스냅샷에서 읽은 조각 하나입니다. */
        struct GimmickChunk
        {
            const NetObjectState* _pNetObject{ nullptr };
            uint64                _ownerKey{ 0 };
            uint8                 _index{ 0 };
            uint8                 _count{ 0 };
        };
    } // namespace
} // namespace sw

namespace sw
{
    uint32 GimmickSnapshotCodec::encode( ReplicationServer& server, const GimmickStateSnapshot& state, uint32 firstNetObjectID, NetObjectTypeID typeID )
    {
        uint32        notSent = 0;
        vector<uint8> chunk;
        for ( size_t circuitIndex = 0; circuitIndex < state._listEntry.size(); ++circuitIndex )
        {
            const GimmickStateEntry& entry = state._listEntry[circuitIndex];
            if ( circuitIndex >= kMaxCircuitCount )
            {
                ++notSent;
                continue;
            }
            BitWriter           writer;
            const bool          bWritten = LayoutSerializer::write( entry, writer ); // 상태와 체크포인트를 함께 싣는다(키는 조각 머리와 같다)
            const vector<uint8> bytes( writer.getBytes().begin(), writer.getBytes().begin() + writer.getByteCount() );
            if ( bWritten == false || bytes.size() > kMaxCircuitBytes )
            {
                ++notSent;
                continue;
            }
            const uint32 chunkCount = MathUtil::max( 1u, static_cast<uint32>( ( bytes.size() + kChunkPayloadBytes - 1 ) / kChunkPayloadBytes ) );
            for ( uint32 chunkIndex = 0; chunkIndex < chunkCount; ++chunkIndex )
            {
                const size_t offset  = static_cast<size_t>( chunkIndex ) * kChunkPayloadBytes;
                const size_t payload = MathUtil::min( static_cast<size_t>( kChunkPayloadBytes ), bytes.size() - offset );
                chunk.clear();
                ByteOrderCodec::appendUint64( chunk, entry._ownerKey );
                chunk.push_back( static_cast<uint8>( chunkIndex ) );
                chunk.push_back( static_cast<uint8>( chunkCount ) );
                chunk.insert( chunk.end(), bytes.begin() + static_cast<ptrdiff_t>( offset ), bytes.begin() + static_cast<ptrdiff_t>( offset + payload ) );
                server.setNetObject( firstNetObjectID + static_cast<uint32>( circuitIndex ) * kMaxChunksPerCircuit + chunkIndex, typeID, chunk );
            }
        }
        if ( notSent > 0 )
        {
            SW_LOG_ERROR_ONCE_ID( "GimmickSnapshotCodec.CircuitNotReplicated", "GimmickSnapshotCodec: %# gimmick circuits are not replicated (state over %# bytes, a value outside its declared range, or more than %# circuits) - clients keep their own state for them",
                                  notSent, kMaxCircuitBytes, kMaxCircuitCount );
        }
        return notSent;
    }

    uint32 GimmickSnapshotCodec::decode( const NetSnapshot& snapshot, uint32 firstNetObjectID, NetObjectTypeID typeID, GimmickStateSnapshot& outState )
    {
        outState._listEntry.clear();
        const uint64 rangeEnd = static_cast<uint64>( firstNetObjectID ) + static_cast<uint64>( kMaxCircuitCount ) * kMaxChunksPerCircuit;

        vector<GimmickChunk> listChunk;
        for ( const NetObjectState& netObject : snapshot._listNetObject )
        {
            const bool bInRange       = firstNetObjectID <= netObject._netObjectID && netObject._netObjectID < rangeEnd;
            const bool bSkipNetObject = bInRange == false || netObject._typeID != typeID || netObject._buffer.size() < kChunkHeaderBytes;
            if ( bSkipNetObject )
                continue;
            GimmickChunk chunk;
            chunk._pNetObject = &netObject;
            chunk._ownerKey   = ByteReader( netObject._buffer.data(), netObject._buffer.size() ).readUint64();
            chunk._index      = netObject._buffer[8];
            chunk._count      = netObject._buffer[9];
            listChunk.push_back( chunk );
        }
        VectorUtil::sort( listChunk, []( const GimmickChunk& lhs, const GimmickChunk& rhs )
        { return lhs._ownerKey != rhs._ownerKey ? lhs._ownerKey < rhs._ownerKey : lhs._index < rhs._index; } );

        uint32 skipped = 0;
        for ( size_t begin = 0; begin < listChunk.size(); )
        {
            size_t end = begin;
            while ( end < listChunk.size() && listChunk[end]._ownerKey == listChunk[begin]._ownerKey )
            {
                ++end;
            }
            // 조각이 0 .. count-1 이 하나씩 모두 있어야 회로 하나다.
            const uint8 chunkCount = listChunk[begin]._count;
            bool        bComplete  = 1 <= chunkCount && chunkCount <= kMaxChunksPerCircuit && end - begin == chunkCount;
            for ( size_t index = begin; index < end && bComplete; ++index )
            {
                bComplete = listChunk[index]._count == chunkCount && listChunk[index]._index == index - begin;
            }
            bool bRead = false;
            if ( bComplete )
            {
                vector<uint8> bytes;
                for ( size_t index = begin; index < end; ++index )
                {
                    const vector<uint8>& buffer = listChunk[index]._pNetObject->_buffer;
                    bytes.insert( bytes.end(), buffer.begin() + kChunkHeaderBytes, buffer.end() );
                }
                GimmickStateEntry entry;
                // 몸의 키가 조각 머리의 키와 다르면 깨진 조각이다.
                bRead = LayoutSerializer::read( bytes.data(), static_cast<int32>( bytes.size() ), entry ) == LayoutReadResult::Ok && entry._ownerKey == listChunk[begin]._ownerKey;
                if ( bRead )
                    outState._listEntry.push_back( std::move( entry ) );
            }
            if ( bRead == false )
                ++skipped;
            begin = end;
        }
        return skipped;
    }

    void GimmickSnapshotCodec::encodeScene( ReplicationServer& server, const GameObjectManager& manager, uint32 firstNetObjectID, NetObjectTypeID typeID )
    {
        GimmickStateSnapshot state;
        state.collect( manager );
        (void)encode( server, state, firstNetObjectID, typeID ); // 싣지 못한 회로는 encode 가 알렸다
    }

    uint32 GimmickSnapshotCodec::applyToScene( const NetSnapshot& snapshot, GameObjectManager& manager, uint32 firstNetObjectID, NetObjectTypeID typeID )
    {
        GimmickStateSnapshot state;
        (void)decode( snapshot, firstNetObjectID, typeID, state );
        return state.apply( manager );
    }
} // namespace sw
