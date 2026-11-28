#include "pch.h"

#include "GameFramework/Runtime/Character/Replay/ReplayRecorder.h"

#include "Core/File/FileUtil.h"
#include "Core/Foundation/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Serialization/ByteOrderCodec.h"

#include "GameFramework/Runtime/Character/Control/Intent/ControlIntentHistory.h"

namespace sw
{
    ReplayRecorder::ReplayRecorder( uint64 buildID )
        : _file{ buildID }
        , _namedTrackCount{ 0 }
    {
    }

    bool ReplayRecorder::recordIntents( uint32 tick, const ControlIntentHistory& history )
    {
        const int32 trackCount  = history.getTrackCount();
        uint64      intentCount = 0;
        for ( int32 trackIndex = 0; trackIndex < trackCount; ++trackIndex )
        {
            if ( history.findIntent( trackIndex, tick ) != nullptr )
                ++intentCount;
        }
        if ( intentCount == 0 && trackCount == _namedTrackCount )
            return true;

        BitWriter writer;
        writer.writeVarUint( static_cast<uint64>( trackCount - _namedTrackCount ) );
        for ( int32 trackIndex = _namedTrackCount; trackIndex < trackCount; ++trackIndex )
        {
            const string_view name = history.getTrack( trackIndex )._pawnName.view();
            writer.writeBlob( reinterpret_cast<const uint8*>( name.data() ), static_cast<int32>( name.size() ) );
        }
        writer.writeVarUint( intentCount );
        for ( int32 trackIndex = 0; trackIndex < trackCount; ++trackIndex )
        {
            const ControlIntent* pIntent = history.findIntent( trackIndex, tick );
            if ( pIntent == nullptr )
                continue;
            writer.writeVarUint( static_cast<uint64>( trackIndex ) );
            if ( pIntent->write( writer ) == false )
                return false;
        }
        const uint8* const pBytes = writer.getBytes().data();
        _file.addChunk( ReplayTrack::Intent, tick, vector<uint8>( pBytes, pBytes + writer.getByteCount() ) );
        _namedTrackCount = trackCount;
        return true;
    }

    bool ReplayRecorder::recordHistory( const ControlIntentHistory& history )
    {
        uint32 firstTick = constant::invalid_index::kUint32;
        uint32 lastTick  = 0;
        for ( int32 trackIndex = 0; trackIndex < history.getTrackCount(); ++trackIndex )
        {
            const ControlIntentTrack& track = history.getTrack( trackIndex );
            if ( track._ring.getCount() == 0 )
                continue;
            const uint32 oldestTick = ControlIntentHistory::computeOldestTick( track );
            if ( oldestTick != track._firstTick )
                SW_LOG_WARNING_ID( "ControlIntentHistory.IntentTrackLostFirst", "Intent track '%#' lost its first %# tick(s) to the ring - a replay from the scene start will not match", track._pawnName.c_str(),
                                   oldestTick - track._firstTick );
            firstTick = MathUtil::min( firstTick, oldestTick );
            lastTick  = MathUtil::max( lastTick, track._lastTick );
        }
        if ( firstTick == constant::invalid_index::kUint32 )
            return recordIntents( 0, history ); // 의도가 없어도 폰 이름은 싣는다
        for ( uint32 tick = firstTick; tick <= lastTick; ++tick )
        {
            if ( recordIntents( tick, history ) == false )
                return false;
        }
        return true;
    }

    void ReplayRecorder::recordFrameDelta( uint32 tick, float32 deltaSeconds )
    {
        vector<uint8> bytes;
        ByteOrderCodec::appendFloat32( bytes, deltaSeconds );
        _file.addChunk( ReplayTrack::FrameDelta, tick, std::move( bytes ) );
    }

    void ReplayRecorder::recordSeed( uint32 tick, uint64 seed )
    {
        vector<uint8> bytes;
        ByteOrderCodec::appendUint64( bytes, seed );
        _file.addChunk( ReplayTrack::Seed, tick, std::move( bytes ) );
    }

    void ReplayRecorder::recordArrival( uint32 tick, uint64 arrivalID )
    {
        vector<uint8> bytes;
        ByteOrderCodec::appendUint64( bytes, arrivalID );
        _file.addChunk( ReplayTrack::Arrival, tick, std::move( bytes ) );
    }

    void ReplayRecorder::recordRestore( uint32 tick, uint32 keyTick )
    {
        vector<uint8> bytes;
        ByteOrderCodec::appendUint32( bytes, keyTick );
        _file.addChunk( ReplayTrack::Restore, tick, std::move( bytes ) );
    }

    void ReplayRecorder::recordKeySnapshot( uint32 tick, vector<uint8> stateBytes )
    {
        _file.addChunk( ReplayTrack::KeySnapshot, tick, std::move( stateBytes ) );
    }

    void ReplayRecorder::recordStateHash( uint32 tick, uint64 stateHash )
    {
        vector<uint8> bytes;
        ByteOrderCodec::appendUint64( bytes, stateHash );
        _file.addChunk( ReplayTrack::StateHash, tick, std::move( bytes ) );
    }

    bool ReplayRecorder::saveToFile( const AbsolutePath& absPath ) const
    {
        vector<uint8> bytes;
        _file.write( bytes );
        return FileUtil::writeFile( absPath, bytes.data(), bytes.size() ).has_value();
    }
} // namespace sw
