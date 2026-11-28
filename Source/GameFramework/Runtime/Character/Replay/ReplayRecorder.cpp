#include "pch.h"

#include "GameFramework/Runtime/Character/Replay/ReplayRecorder.h"

#include "Core/Foundation/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Serialization/ByteOrderCodec.h"

#include "GameFramework/Runtime/Character/Control/ControlSystem.h"
#include "GameFramework/Runtime/Character/Control/Intent/ControlIntentHistory.h"
#include "GameFramework/Runtime/Character/Control/Intent/IntentRewindSession.h"

namespace sw
{
    ReplayRecorder::ReplayRecorder( uint64 buildID, IIntentRewindWorld& world, uint32 keyIntervalTicks )
        : _file{ buildID }
        , _pWorld{ &world }
        , _keyIntervalTicks{ keyIntervalTicks }
        , _startTick{ world.getTick() }
        , _lastKeyTick{ world.getTick() }
        , _namedTrackCount{ 0 }
        , _pControlSystem{ nullptr }
        , _bLastKeyStale{ SW_FALSE }
    {
    }

    ReplayRecorder::ReplayRecorder( ReplayRecorder&& other )
        : _file{ std::move( other._file ) }
        , _pWorld{ other._pWorld }
        , _keyIntervalTicks{ other._keyIntervalTicks }
        , _startTick{ other._startTick }
        , _lastKeyTick{ other._lastKeyTick }
        , _namedTrackCount{ other._namedTrackCount }
        , _pControlSystem{ nullptr }
        , _bLastKeyStale{ other._bLastKeyStale }
    {
        SW_ASSERT( other._pControlSystem == nullptr ); // 붙은 것을 옮기면 조종 시스템이 옛 주소에 넣는다
    }

    ReplayRecorder::~ReplayRecorder()
    {
        if ( _pControlSystem != nullptr )
            _pControlSystem->detachReplayRecorder();
    }

    expected<ReplayRecorder> ReplayRecorder::start( uint64 buildID, IIntentRewindWorld& world, uint32 keyIntervalTicks )
    {
        if ( keyIntervalTicks == 0 )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the replay key interval is 0 ticks" } );
        ReplayRecorder recorder{ buildID, world, keyIntervalTicks };
        if ( recorder.captureKey() == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the world could not capture the first key snapshot - a replay without it cannot start" } );
        return recorder;
    }

    bool ReplayRecorder::captureKey()
    {
        vector<uint8> bytes;
        if ( _pWorld->captureKey( bytes ) == false )
            return false;
        _lastKeyTick   = _pWorld->getTick();
        _bLastKeyStale = SW_FALSE;
        _file.addChunk( ReplayTrack::KeySnapshot, _lastKeyTick, std::move( bytes ) );
        return true;
    }

    bool ReplayRecorder::captureKeyIfDue( float32 frameDeltaSeconds )
    {
        const uint32 tick = _pWorld->getTick();
        if ( ( frameDeltaSeconds > 0.0f ) == false )
        {
            if ( tick == _lastKeyTick )
                _bLastKeyStale = SW_TRUE;
            return true;
        }
        const bool bDue = tick == _lastKeyTick ? _bLastKeyStale != SW_FALSE : tick % _keyIntervalTicks == 0;
        if ( bDue == false || captureKey() )
            return true;
        SW_LOG_ERROR_ID( "ReplayRecorder.KeyNotCaptured", "Replay recording: the key snapshot of tick %# could not be captured - seeking to it will not work", tick );
        return false;
    }

    bool ReplayRecorder::appendIntents( ReplayFile& inoutFile, int32& inoutNamedTrackCount, uint32 tick, const ControlIntentHistory& history, int32 nameThroughTrackCount )
    {
        const int32 trackCount  = history.getTrackCount();
        uint64      intentCount = 0;
        // 이름은 트랙 번호 차례로만 싣는다(읽기가 실린 차례를 번호로 쓴다). 이 틱에 의도가 있는 트랙까지는 실어야 읽기가 그 번호를 안다.
        int32 namedTrackCount = MathUtil::max( inoutNamedTrackCount, nameThroughTrackCount );
        for ( int32 trackIndex = 0; trackIndex < trackCount; ++trackIndex )
        {
            if ( history.findIntent( trackIndex, tick ) == nullptr )
                continue;
            ++intentCount;
            namedTrackCount = MathUtil::max( namedTrackCount, trackIndex + 1 );
        }
        if ( intentCount == 0 && namedTrackCount == inoutNamedTrackCount )
            return true;

        BitWriter writer;
        writer.writeVarUint( static_cast<uint64>( namedTrackCount - inoutNamedTrackCount ) );
        for ( int32 trackIndex = inoutNamedTrackCount; trackIndex < namedTrackCount; ++trackIndex )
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
        inoutFile.addChunk( ReplayTrack::Intent, tick, vector<uint8>( pBytes, pBytes + writer.getByteCount() ) );
        inoutNamedTrackCount = namedTrackCount;
        return true;
    }

    bool ReplayRecorder::recordIntents( const ControlIntentHistory& history )
    {
        // 기록하는 동안 기록에 든 트랙은 모두 지금까지 나타난 폰이다.
        return appendIntents( _file, _namedTrackCount, _pWorld->getTick(), history, history.getTrackCount() );
    }

    void ReplayRecorder::addChunkNow( ReplayTrack track, vector<uint8>&& bytes )
    {
        _file.addChunk( track, _pWorld->getTick(), std::move( bytes ) );
    }

    bool ReplayRecorder::appendIntentHistory( const ControlIntentHistory& history, ReplayFile& inoutFile )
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
        int32 namedTrackCount = 0;
        if ( firstTick == constant::invalid_index::kUint32 )
            return appendIntents( inoutFile, namedTrackCount, 0, history, history.getTrackCount() ); // 의도가 없어도 폰 이름은 싣는다
        // 다 쌓인 기록을 틱 차례로 쓴다. 트랙 이름은 그 트랙의 의도가 처음 실리는 틱에 싣는다.
        for ( uint32 tick = firstTick; tick <= lastTick; ++tick )
        {
            if ( appendIntents( inoutFile, namedTrackCount, tick, history, 0 ) == false )
                return false;
        }
        return true;
    }

    void ReplayRecorder::recordFrameDelta( float32 deltaSeconds )
    {
        vector<uint8> bytes;
        ByteOrderCodec::appendFloat32( bytes, deltaSeconds );
        addChunkNow( ReplayTrack::FrameDelta, std::move( bytes ) );
    }

    void ReplayRecorder::recordSeed( uint64 seed )
    {
        vector<uint8> bytes;
        ByteOrderCodec::appendUint64( bytes, seed );
        addChunkNow( ReplayTrack::Seed, std::move( bytes ) );
    }

    void ReplayRecorder::recordArrival( uint64 arrivalID )
    {
        vector<uint8> bytes;
        ByteOrderCodec::appendUint64( bytes, arrivalID );
        addChunkNow( ReplayTrack::Arrival, std::move( bytes ) );
    }

    void ReplayRecorder::recordRestore( uint32 keyTick )
    {
        vector<uint8> bytes;
        ByteOrderCodec::appendUint32( bytes, keyTick );
        addChunkNow( ReplayTrack::Restore, std::move( bytes ) );
    }

    void ReplayRecorder::recordStateHash( uint64 stateHash )
    {
        vector<uint8> bytes;
        ByteOrderCodec::appendUint64( bytes, stateHash );
        addChunkNow( ReplayTrack::StateHash, std::move( bytes ) );
    }
} // namespace sw
