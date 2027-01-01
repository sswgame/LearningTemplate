#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/GimmickSnapshotCodec.h"

#include "Core/Log/LogOnce.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/ReplicationServer.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickStateSnapshot.h"

namespace sw
{
    uint32 GimmickSnapshotCodec::encode( ReplicationServer& server, const GimmickStateSnapshot& state, uint32 firstNetObjectID, NetObjectTypeID typeID )
    {
        uint32    notSent = 0;
        BitWriter writer; // 회로마다 비우고 다시 쓴다 — 틱마다 회로 수만큼 버퍼를 만들지 않는다
        for ( size_t circuitIndex = 0; circuitIndex < state._listEntry.size(); ++circuitIndex )
        {
            writer.clear();
            const bool bWritten = circuitIndex < kMaxCircuitCount && LayoutSerializer::write( state._listEntry[circuitIndex], writer ); // 상태와 체크포인트를 함께 싣는다
            if ( bWritten == false || writer.getByteCount() > NetStateDelta::getMaxStateBytes() )
            {
                ++notSent;
                continue;
            }
            server.setNetObject( firstNetObjectID + static_cast<uint32>( circuitIndex ), typeID, writer.getBytes() );
        }
        if ( notSent > 0 )
        {
            SW_LOG_ERROR_ONCE_ID( "GimmickSnapshotCodec.CircuitNotReplicated", "GimmickSnapshotCodec: %# gimmick circuits are not replicated (state over %# bytes, a value outside its declared range, or more than %# circuits) - clients keep their own state for them",
                                  notSent, NetStateDelta::getMaxStateBytes(), kMaxCircuitCount );
        }
        return notSent;
    }

    uint32 GimmickSnapshotCodec::decode( const NetSnapshot& snapshot, uint32 firstNetObjectID, NetObjectTypeID typeID, GimmickStateSnapshot& outState )
    {
        outState._listEntry.clear();
        uint32 skipped = 0;
        for ( const NetObjectState& netObject : snapshot._listNetObject ) // id 순이라 회로도 키 순으로 나온다
        {
            const bool bInRange = firstNetObjectID <= netObject._netObjectID && netObject._netObjectID - firstNetObjectID < kMaxCircuitCount;
            if ( bInRange == false || netObject._typeID != typeID )
                continue;
            GimmickStateEntry entry;
            if ( LayoutSerializer::read( netObject._buffer.data(), static_cast<int32>( netObject._buffer.size() ), entry ) == LayoutReadResult::Ok )
                outState._listEntry.push_back( std::move( entry ) );
            else
                ++skipped;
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
