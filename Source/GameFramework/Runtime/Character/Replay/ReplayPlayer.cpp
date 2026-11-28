#include "pch.h"

#include "GameFramework/Runtime/Character/Replay/ReplayPlayer.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/ByteReader.h"

#include "Engine/Replay/ReplayFile.h"

#include "GameFramework/Runtime/Character/Control/Intent/IntentRewindSession.h"

#include <algorithm>

namespace sw
{
    ReplayPlayer::ReplayPlayer()
        : _pFile{ nullptr }
        , _pWorld{ nullptr }
        , _listKey{}
        , _listHash{}
        , _listDelta{}
        , _firstTick{ 0 }
        , _endTick{ 0 }
        , _ticksPerFrame{ 1 }
        , _maxSeekTicksPerFrame{ 1 }
        , _seekTarget{ 0 }
        , _divergedTick{ 0 }
        , _bSeeking{ SW_FALSE }
        , _bDiverged{ SW_FALSE }
    {
    }

    bool ReplayPlayer::open( const ReplayFile& file, IIntentRewindWorld* pWorld, uint32 maxSeekTicksPerFrame )
    {
        if ( pWorld == nullptr || maxSeekTicksPerFrame == 0 )
        {
            SW_LOG_ERROR_ID( "ReplayPlayer.OpenRefused", "Replay player: refused to open - %#", pWorld == nullptr ? "there is no world to play into" : "the seek step per frame is 0" );
            return false;
        }
        /** @brief 틱 하나의 기록 dt 입니다(모은 뒤 틱 순으로 줄 세워 빈틈을 본다). */
        struct DeltaEntry
        {
            uint32  _tick{ 0 };
            float32 _seconds{ 0.0f };
        };
        vector<KeyEntry>           listKey;
        vector<HashEntry>          listHash;
        vector<DeltaEntry>         listDeltaEntry;
        const vector<ReplayChunk>& listChunk = file.getChunks();
        for ( size_t chunkIndex = 0; chunkIndex < listChunk.size(); ++chunkIndex )
        {
            const ReplayChunk& chunk = listChunk[chunkIndex];
            if ( chunk._track == ReplayTrack::FrameDelta )
            {
                ByteReader    reader( chunk._bytes.data(), chunk._bytes.size() );
                const float32 seconds = reader.readFloat32();
                if ( reader.hasOverflowed() || reader.getRemainingByteCount() != 0 || ( seconds > 0.0f ) == false )
                {
                    SW_LOG_ERROR_ID( "ReplayPlayer.FrameDeltaMalformed", "Replay player: refused to open - the frame delta chunk of tick %# is not one positive finite f32 (%# byte(s))", chunk._tick, chunk._bytes.size() );
                    return false;
                }
                listDeltaEntry.push_back( DeltaEntry{ chunk._tick, seconds } );
            }
            else if ( chunk._track == ReplayTrack::KeySnapshot )
                listKey.push_back( KeyEntry{ chunk._tick, chunkIndex } );
            else if ( chunk._track == ReplayTrack::StateHash )
            {
                ByteReader   reader( chunk._bytes.data(), chunk._bytes.size() );
                const uint64 hash = reader.readUint64();
                if ( reader.hasOverflowed() || reader.getRemainingByteCount() != 0 )
                {
                    SW_LOG_ERROR_ID( "ReplayPlayer.HashChunkMalformed", "Replay player: refused to open - the state hash chunk of tick %# is %# byte(s), not 8", chunk._tick, chunk._bytes.size() );
                    return false;
                }
                listHash.push_back( HashEntry{ chunk._tick, hash } );
            }
        }
        // 기록기는 틱 순서로 덩이를 더하지만 키는 나중에 끼워 넣을 수 있다(킬캠 · 되감기). 찾기는 틱 순서를 믿는다.
        std::stable_sort( listKey.begin(), listKey.end(), []( const KeyEntry& lhs, const KeyEntry& rhs )
        { return lhs._tick < rhs._tick; } );
        std::stable_sort( listHash.begin(), listHash.end(), []( const HashEntry& lhs, const HashEntry& rhs )
        { return lhs._tick < rhs._tick; } );
        std::stable_sort( listDeltaEntry.begin(), listDeltaEntry.end(), []( const DeltaEntry& lhs, const DeltaEntry& rhs )
        { return lhs._tick < rhs._tick; } );
        // 기록기는 dt 가 있는 틱(시뮬레이션이 돈 틱)마다 dt 를 하나 적는다. 빠지거나 겹친 틱은 돌 시간을 모르는 틱이다.
        // shortcut: 기록 중 되감기(`Restore` 덩이)로 같은 틱을 두 번 적은 파일도 여기서 거절한다. 킬캠(P6)이 기록 안에서 되감을 때 Restore 뒤 구간을 따로 읽게 고친다.
        if ( listDeltaEntry.empty() )
        {
            SW_LOG_ERROR_ID( "ReplayPlayer.FrameDeltaMissing", "Replay player: refused to open - the file has no frame delta chunk (an intent-only file plays through intent.play)" );
            return false;
        }
        vector<float32> listDelta;
        listDelta.reserve( listDeltaEntry.size() );
        const uint32 firstTick = listDeltaEntry.front()._tick;
        for ( const DeltaEntry& entry : listDeltaEntry )
        {
            if ( entry._tick != firstTick + static_cast<uint32>( listDelta.size() ) )
            {
                SW_LOG_ERROR_ID( "ReplayPlayer.FrameDeltaGap", "Replay player: refused to open - the frame delta of tick %# follows tick %# (each recorded tick needs exactly one)", entry._tick,
                                 firstTick + static_cast<uint32>( listDelta.size() ) - 1 );
                return false;
            }
            listDelta.push_back( entry._seconds );
        }
        // 재생은 기록을 시작한 틱의 키(`ReplayRecorder::start` 가 찍는다)로 되돌린 자리에서 시작한다. 같은 틱의 키가 여럿이면 마지막 것이 그 틱이 돌기 직전의 상태다.
        const KeyEntry* pFirstKey = nullptr;
        for ( const KeyEntry& key : listKey )
        {
            if ( key._tick == firstTick )
                pFirstKey = &key;
        }
        if ( pFirstKey == nullptr )
        {
            SW_LOG_ERROR_ID( "ReplayPlayer.FirstKeyMissing", "Replay player: refused to open - no key snapshot at tick %# where the recording starts", firstTick );
            return false;
        }
        if ( pWorld->loadRecording( file ) == false )
        {
            SW_LOG_ERROR_ID( "ReplayPlayer.RecordingNotLoaded", "Replay player: refused to open - the world could not load the recorded tracks" );
            return false;
        }
        if ( pWorld->restoreKey( firstTick, listChunk[pFirstKey->_chunkIndex]._bytes ) == false )
        {
            SW_LOG_ERROR_ID( "ReplayPlayer.KeyNotRestored", "Replay player: the world could not restore the key snapshot of tick %#", firstTick );
            return false;
        }

        _pFile                = &file;
        _pWorld               = pWorld;
        _listKey              = std::move( listKey );
        _listHash             = std::move( listHash );
        _listDelta            = std::move( listDelta );
        _firstTick            = firstTick;
        _endTick              = firstTick + static_cast<uint32>( _listDelta.size() );
        _maxSeekTicksPerFrame = maxSeekTicksPerFrame;
        _seekTarget           = 0;
        _divergedTick         = 0;
        _bSeeking             = SW_FALSE;
        _bDiverged            = SW_FALSE;
        return true;
    }

    bool ReplayPlayer::seek( uint32 targetTick )
    {
        if ( _pWorld == nullptr || _pFile == nullptr )
        {
            SW_LOG_ERROR_ID( "ReplayPlayer.SeekBeforeOpen", "Replay player: seek before open" );
            return false;
        }
        const uint32 target  = MathUtil::min( targetTick, _endTick );
        const uint32 current = _pWorld->getTick();
        // 목표 이하의 가장 가까운 키
        const KeyEntry* pKey = nullptr;
        for ( const KeyEntry& key : _listKey )
        {
            if ( key._tick > target )
                break;
            pKey = &key;
        }
        if ( target < current && pKey == nullptr )
        {
            SW_LOG_ERROR_ID( "ReplayPlayer.SeekNoKey", "Replay player: no key snapshot at or before tick %# - cannot go back from tick %#", target, current );
            return false;
        }
        if ( pKey != nullptr && ( target < current || pKey->_tick > current ) )
        {
            const ReplayChunk& chunk = _pFile->getChunks()[pKey->_chunkIndex];
            if ( _pWorld->restoreKey( pKey->_tick, chunk._bytes ) == false )
            {
                SW_LOG_ERROR_ID( "ReplayPlayer.KeyNotRestored", "Replay player: the world could not restore the key snapshot of tick %#", pKey->_tick );
                return false;
            }
            _bDiverged = SW_FALSE; // 되돌린 자리부터 다시 견준다
        }
        _seekTarget = target;
        _bSeeking   = _pWorld->getTick() < target ? SW_TRUE : SW_FALSE;
        return true;
    }

    void ReplayPlayer::update()
    {
        if ( _pWorld == nullptr || hasDiverged() )
            return;
        if ( isSeeking() )
        {
            for ( uint32 stepped = 0; stepped < _maxSeekTicksPerFrame && _pWorld->getTick() < _seekTarget; ++stepped )
            {
                if ( stepVerified() == false )
                    return;
            }
            if ( _pWorld->getTick() >= _seekTarget )
                _bSeeking = SW_FALSE;
            return;
        }
        for ( uint32 stepped = 0; stepped < _ticksPerFrame && _pWorld->getTick() < _endTick; ++stepped )
        {
            if ( stepVerified() == false )
                return;
        }
    }

    bool ReplayPlayer::isFinished() const
    {
        return _pWorld != nullptr && _pWorld->getTick() >= _endTick;
    }

    bool ReplayPlayer::stepVerified()
    {
        const uint32 tick = _pWorld->getTick();
        // `open` 이 첫 키로 되돌리고 탐색은 첫 키 이후의 키로만 되돌리므로 `_firstTick <= tick` 이다. 부르는 쪽이 `tick < _endTick` 을 지킨다.
        const uint64 replayed = _pWorld->stepReplayTick( _listDelta[tick - _firstTick] );
        const auto   found    = std::lower_bound( _listHash.begin(), _listHash.end(), tick, []( const HashEntry& entry, uint32 value )
             { return entry._tick < value; } );
        if ( found != _listHash.end() && found->_tick == tick && replayed != found->_hash )
        {
            SW_LOG_ERROR_ID( "Replay.Diverged", "Replay diverged at tick %#: recorded state hash %# and replayed %# - playback stops here", tick, found->_hash, replayed );
            _divergedTick = tick;
            _bDiverged    = SW_TRUE;
            _bSeeking     = SW_FALSE;
            return false;
        }
        return true;
    }
} // namespace sw
