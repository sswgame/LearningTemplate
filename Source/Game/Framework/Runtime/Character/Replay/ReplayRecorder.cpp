#include "pch.h"

#include "Game/Framework/Runtime/Character/Replay/ReplayRecorder.h"

#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Serialization/ByteOrderCodec.h"

#include "Engine/World/Scene/SceneObjectHash.h"

#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntentHistory.h"
#include "Game/Framework/Runtime/Character/Control/Intent/IntentRewindSession.h"

#include <algorithm>

namespace sw
{
    ReplayRecorder::ReplayRecorder( uint64 buildID, IIntentRewindWorld& world, uint32 keyIntervalTicks )
        : _file{ buildID }
        , _pWorld{ &world }
        , _keyIntervalTicks{ keyIntervalTicks }
        , _startTick{ world.getTick() }
        , _attachTick{ world.getTick() }
        , _lastKeyTick{ world.getTick() }
        , _listNamedTrack{}
        , _pControlSystem{ nullptr }
        , _bLastKeyStale{ SW_FALSE }
    {
    }

    ReplayRecorder::ReplayRecorder( ReplayRecorder&& other )
        : _file{ std::move( other._file ) }
        , _pWorld{ other._pWorld }
        , _keyIntervalTicks{ other._keyIntervalTicks }
        , _startTick{ other._startTick }
        , _attachTick{ other._attachTick }
        , _lastKeyTick{ other._lastKeyTick }
        , _listNamedTrack{ std::move( other._listNamedTrack ) }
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

    bool ReplayRecorder::captureKeyIfDue( GameSeconds frameDeltaTime )
    {
        const uint32 tick = _pWorld->getTick();
        if ( ( frameDeltaTime > GameSeconds{} ) == false )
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

    bool ReplayRecorder::appendIntents( ReplayFile& inoutFile, vector<NamedTrack>& inoutListTrack, uint32 tick, const ControlIntentHistory& history, int32 nameThroughTrackCount )
    {
        const int32  trackCount  = history.getTrackCount();
        const size_t namedBefore = inoutListTrack.size();
        uint64       intentCount = 0;
        // 의도 기록 트랙마다 파일 트랙 번호(이름이 실린 차례)다. 같은 이름이라도 이 틱에 이미 쓴 파일 트랙(같은 이름의 다른 폰)은 잇지 않는다.
        // 처음 보는 이름은 이 덩이에 싣는다. 이 틱에 의도가 있는 트랙은 실어야 읽기가 그 번호를 안다.
        vector<uint64> listFileTrack( static_cast<size_t>( trackCount ), 0 );
        for ( int32 trackIndex = 0; trackIndex < trackCount; ++trackIndex )
        {
            const bool bHasIntent = history.findIntent( trackIndex, tick ) != nullptr;
            if ( bHasIntent == false && trackIndex >= nameThroughTrackCount )
                continue;
            const ControlIntentTrack&    source    = history.getTrack( trackIndex );
            const hashed_string&         name      = source._pawnName;
            const ControlIntentTrackKind kind      = source._kind;
            const auto                   found     = std::find_if( inoutListTrack.begin(), inoutListTrack.end(), [&name, kind, tick]( const NamedTrack& track )
                                  { return track._kind == kind && track._name == name && ( track._bWritten == SW_FALSE || track._lastTick != tick ); } );
            const size_t                 fileIndex = static_cast<size_t>( found - inoutListTrack.begin() );
            if ( found == inoutListTrack.end() )
                inoutListTrack.push_back( NamedTrack{ name, 0, kind, SW_FALSE } );
            listFileTrack[static_cast<size_t>( trackIndex )] = static_cast<uint64>( fileIndex );
            if ( bHasIntent )
            {
                ++intentCount;
                inoutListTrack[fileIndex]._lastTick = tick;
                inoutListTrack[fileIndex]._bWritten = SW_TRUE;
            }
        }
        if ( intentCount == 0 && inoutListTrack.size() == namedBefore )
            return true;

        BitWriter writer;
        writer.writeVarUint( static_cast<uint64>( inoutListTrack.size() - namedBefore ) );
        for ( size_t nameIndex = namedBefore; nameIndex < inoutListTrack.size(); ++nameIndex )
        {
            const string_view name = inoutListTrack[nameIndex]._name.view();
            // 읽기(`ControlIntentHistory::readChunks`)는 상한을 넘는 이름의 파일을 통째로 거절한다. 쓰는 자리에서 막아 녹화가 성공한 척 남지 않게 한다.
            if ( name.size() > static_cast<size_t>( ControlIntentHistory::kMaxNameBytes ) )
            {
                inoutListTrack.erase( inoutListTrack.begin() + static_cast<std::ptrdiff_t>( namedBefore ), inoutListTrack.end() );
                return false;
            }
            writer.writeBlob( reinterpret_cast<const uint8*>( name.data() ), static_cast<int32>( name.size() ) );
            writer.writeVarUint( static_cast<uint64>( inoutListTrack[nameIndex]._kind ) );
        }
        writer.writeVarUint( intentCount );
        for ( int32 trackIndex = 0; trackIndex < trackCount; ++trackIndex )
        {
            const ControlIntent* pIntent = history.findIntent( trackIndex, tick );
            if ( pIntent == nullptr )
                continue;
            writer.writeVarUint( listFileTrack[static_cast<size_t>( trackIndex )] );
            if ( pIntent->write( writer ) == false )
            {
                inoutListTrack.erase( inoutListTrack.begin() + static_cast<std::ptrdiff_t>( namedBefore ), inoutListTrack.end() ); // 덩이를 버리므로 그 이름도 아직 실리지 않았다
                return false;
            }
        }
        const uint8* const pBytes = writer.getBytes().data();
        inoutFile.addChunk( ReplayTrack::Intent, tick, vector<uint8>( pBytes, pBytes + writer.getByteCount() ) );
        return true;
    }

    bool ReplayRecorder::recordIntents( const ControlIntentHistory& history )
    {
        // 기록하는 동안 기록에 든 트랙은 모두 지금까지 나타난 폰이다.
        return appendIntents( _file, _listNamedTrack, _pWorld->getTick(), history, history.getTrackCount() );
    }

    bool ReplayRecorder::captureRestorePoint( vector<uint8>& outKeyBytes )
    {
        if ( captureKey() == false )
            return false;
        outKeyBytes = _file.getChunks().back()._bytes;
        recordRestore( _lastKeyTick );
        return true;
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
            {
                SW_LOG_WARNING_ID( "ControlIntentHistory.IntentTrackLostFirst", "Intent track '%#' lost its first %# tick(s) to the ring - a replay from the scene start will not match", track._pawnName.c_str(),
                                   oldestTick - track._firstTick );
            }
            firstTick = MathUtil::min( firstTick, oldestTick );
            lastTick  = MathUtil::max( lastTick, track._lastTick );
        }
        vector<NamedTrack> listNamedTrack;
        if ( firstTick == constant::invalid_index::kUint32 )
            return appendIntents( inoutFile, listNamedTrack, 0, history, history.getTrackCount() ); // 의도가 없어도 폰 이름은 싣는다
        // 다 쌓인 기록을 틱 차례로 쓴다. 트랙 이름은 그 트랙의 의도가 처음 실리는 틱에 싣는다. 64 비트로 세야 마지막 틱이 uint32 끝일 때 감기지 않고 끝난다.
        for ( uint64 tick = firstTick; tick <= lastTick; ++tick )
        {
            if ( appendIntents( inoutFile, listNamedTrack, static_cast<uint32>( tick ), history, 0 ) == false )
                return false;
        }
        return true;
    }

    void ReplayRecorder::recordFrameDelta( GameSeconds deltaTime )
    {
        vector<uint8> bytes;
        ByteOrderCodec::appendFloat32( bytes, deltaTime.count() );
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

    void ReplayRecorder::recordObjectHashes( const vector<SceneObjectHash>& listObject )
    {
        vector<uint8> bytes;
        SceneObjectHash::appendDigest( listObject, bytes );
        addChunkNow( ReplayTrack::ObjectHashes, std::move( bytes ) );
    }
} // namespace sw
