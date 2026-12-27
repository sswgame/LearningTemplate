#include "pch.h"

#include "Game/Framework/Runtime/Character/Replay/ReplayPlayer.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/World/Replay/ReplayFile.h"
#include "Engine/World/Scene/GameObjectHash.h"

#include "Game/Framework/Runtime/Character/Control/Intent/IntentRewindSession.h"

#include <algorithm>
#include <limits>

namespace sw
{
    namespace
    {
        struct ReplayPlayerInternal
        {
            /** @brief 기록 dt 합의 상한(약 3 년)입니다. int64 나노초(약 292 년)에 넉넉히 들어간다. */
            static constexpr Duration kMaxRecordedLength = Duration::fromSeconds( int64{ 100'000'000 } );

            /** @brief 상태 해시 덩이 하나(u64 하나)를 읽습니다. 8 바이트가 아니면 false 입니다. */
            static bool readHash( const ReplayChunk& chunk, uint64& outHash )
            {
                ByteReader reader( chunk._bytes.data(), chunk._bytes.size() );
                outHash = reader.readUint64();
                return reader.hasFailed() == false && reader.getRemainingByteCount() == 0;
            }

            /** @brief @p file 의 상태 해시를 틱 오름차순으로 모으고 같은 틱은 처음 것만 남깁니다. 깨진 덩이가 있으면 그 틱을 @p outBadTick 에 두고 false 입니다. */
            static bool collectHashes( const ReplayFile& file, vector<ReplayPlayer::HashEntry>& outHashes, uint32& outBadTick )
            {
                outHashes.clear();
                for ( const ReplayChunk& chunk : file.getChunks() )
                {
                    if ( chunk._track != ReplayTrack::StateHash )
                        continue;
                    uint64 hash = 0;
                    if ( readHash( chunk, hash ) == false )
                    {
                        outBadTick = chunk._tick;
                        return false;
                    }
                    outHashes.push_back( ReplayPlayer::HashEntry{ chunk._tick, hash } );
                }
                VectorUtil::sort<SortStability::Stable>( outHashes, Ascending<&ReplayPlayer::HashEntry::_tick>{} );
                outHashes.erase( std::unique( outHashes.begin(), outHashes.end(), []( const ReplayPlayer::HashEntry& lhs, const ReplayPlayer::HashEntry& rhs )
                { return lhs._tick == rhs._tick; } ),
                                 outHashes.end() );
                return true;
            }
        };
    } // namespace

    ReplayPlayer::ReplayPlayer()
        : _pFile{ nullptr }
        , _pWorld{ nullptr }
        , _keys{}
        , _restores{}
        , _hashes{}
        , _deltas{}
        , _tickStarts{}
        , _firstTick{ 0 }
        , _endTick{ 0 }
        , _ticksPerFrame{ 1 }
        , _maxSeekTicksPerFrame{ 1 }
        , _seekTarget{ 0 }
        , _divergedTick{ 0 }
        , _divergedObjects{}
        , _bSeeking{ SW_FALSE }
        , _bDiverged{ SW_FALSE }
    {
    }

    bool ReplayPlayer::open( const ReplayFile& file, IIntentRewindTarget* pWorld, uint32 maxSeekTicksPerFrame )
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
        vector<KeyEntry>           keys;
        vector<KeyEntry>           restores; ///< 복원 표시의 틱과 그 틱에 돌아갈 키 덩이
        vector<HashEntry>          hashes;
        vector<DeltaEntry>         deltaEntries;
        const vector<ReplayChunk>& chunks = file.getChunks();
        for ( size_t chunkIndex = 0; chunkIndex < chunks.size(); ++chunkIndex )
        {
            const ReplayChunk& chunk = chunks[chunkIndex];
            if ( chunk._track == ReplayTrack::FrameDelta )
            {
                ByteReader    reader( chunk._bytes.data(), chunk._bytes.size() );
                const float32 seconds     = reader.readFloat32();
                const bool    bWholeChunk = reader.hasFailed() == false && reader.getRemainingByteCount() == 0;
                if ( bWholeChunk == false || ( seconds > 0.0f ) == false )
                {
                    SW_LOG_ERROR_ID( "ReplayPlayer.FrameDeltaMalformed", "Replay player: refused to open - the frame delta chunk of tick %# is not one positive finite f32 (%# byte(s))", chunk._tick, chunk._bytes.size() );
                    return false;
                }
                deltaEntries.push_back( DeltaEntry{ chunk._tick, seconds } );
            }
            else if ( chunk._track == ReplayTrack::KeySnapshot )
            {
                keys.push_back( KeyEntry{ chunk._tick, chunkIndex } );
            }
            else if ( chunk._track == ReplayTrack::Restore )
            {
                // 복원 표시는 그 틱에 찍은 키(`ReplayRecorder::captureRestorePoint`, 표시 바로 앞 덩이)로 돌아간다. 아직 덩이 차례 그대로인 키 목록의 뒤에서 찾는다.
                ByteReader   reader( chunk._bytes.data(), chunk._bytes.size() );
                const uint32 keyTick     = reader.readUint32();
                const auto   found       = std::find_if( keys.rbegin(), keys.rend(), [&chunk]( const KeyEntry& key )
                { return key._tick == chunk._tick; } );
                const bool   bWholeChunk = reader.hasFailed() == false && reader.getRemainingByteCount() == 0;
                const bool   bKeyFound   = keyTick == chunk._tick && found != keys.rend();
                if ( bWholeChunk == false || bKeyFound == false )
                {
                    // shortcut: 앞 틱의 키로 되감는 표시(기록 중 되감기)는 같은 틱의 dt 를 두 번 적어 아래 dt 검사에서도 거절된다. 그런 기록을 만드는 기능이 생기면 Restore 뒤 구간을 따로 읽는다.
                    SW_LOG_ERROR_ID( "ReplayPlayer.RestoreUnsupported", "Replay player: refused to open - the restore chunk of tick %# does not return to a key captured at that tick", chunk._tick );
                    return false;
                }
                restores.push_back( KeyEntry{ chunk._tick, found->_chunkIndex } );
            }
        }
        // 상태 해시는 `findFirstHashMismatch` 와 같은 모으기(정렬 · 같은 틱은 처음 것)를 쓴다.
        uint32 badHashTick = 0;
        if ( ReplayPlayerInternal::collectHashes( file, hashes, badHashTick ) == false )
        {
            SW_LOG_ERROR_ID( "ReplayPlayer.HashChunkMalformed", "Replay player: refused to open - the state hash chunk of tick %# is not 8 bytes", badHashTick );
            return false;
        }
        // 기록기는 틱 순서로 덩이를 더하지만 키는 나중에 끼워 넣을 수 있다(킬캠 · 되감기). 찾기는 틱 순서를 믿는다.
        VectorUtil::sort<SortStability::Stable>( keys, Ascending<&KeyEntry::_tick>{} );
        VectorUtil::sort<SortStability::Stable>( restores, Ascending<&KeyEntry::_tick>{} );
        VectorUtil::sort<SortStability::Stable>( deltaEntries, Ascending<&DeltaEntry::_tick>{} );
        // 기록기는 dt 가 있는 틱(시뮬레이션이 돈 틱)마다 dt 를 하나 적는다. 빠지거나 겹친 틱은 돌 시간을 모르는 틱이다.
        // 로컬 킬캠은 기록기를 떼고 지난 틱을 돌므로 같은 틱을 두 번 적지 않는다.
        if ( deltaEntries.empty() )
        {
            SW_LOG_ERROR_ID( "ReplayPlayer.FrameDeltaMissing", "Replay player: refused to open - the file has no frame delta chunk (an intent-only file plays through intent.play)" );
            return false;
        }
        vector<float32>  deltas;
        vector<Duration> tickStarts;
        deltas.reserve( deltaEntries.size() );
        tickStarts.reserve( deltaEntries.size() + 1 );
        tickStarts.push_back( Duration::zero() );
        const uint32 firstTick = deltaEntries.front()._tick;
        Duration     recorded  = Duration::zero();
        for ( const DeltaEntry& entry : deltaEntries )
        {
            if ( entry._tick != firstTick + static_cast<uint32>( deltas.size() ) )
            {
                SW_LOG_ERROR_ID( "ReplayPlayer.FrameDeltaGap", "Replay player: refused to open - the frame delta of tick %# follows tick %# (each recorded tick needs exactly one)", entry._tick,
                                 firstTick + static_cast<uint32>( deltas.size() ) - 1 );
                return false;
            }
            // 시간 찾기(`findTimeAtTick`)가 dt 를 int64 나노초로 더한다. 무한 · 큰 dt 를 받으면 그 변환과 합이 넘친다(정의되지 않은 동작)
            Duration   delta         = Duration::zero();
            const bool bDeltaInRange = Duration::fromKeyUnit( entry._seconds, constant::time::kNanosecondsPerSecond, delta ) && delta <= ReplayPlayerInternal::kMaxRecordedLength;
            if ( bDeltaInRange == false || recorded > ReplayPlayerInternal::kMaxRecordedLength - delta )
            {
                SW_LOG_ERROR_ID( "ReplayPlayer.FrameDeltaTooLong", "Replay player: refused to open - the frame delta of tick %# (%# s) takes the recording past %# s", entry._tick, entry._seconds,
                                 ReplayPlayerInternal::kMaxRecordedLength.toSeconds() );
                return false;
            }
            recorded += delta;
            deltas.push_back( entry._seconds );
            // 시간 찾기 둘(`findTimeAtTick` · `findTickAtTime`)이 읽는 합이다. 예전에 두 함수가 부를 때마다 더하던 차례 그대로 더해 짝이 어긋나지 않는다.
            tickStarts.push_back( tickStarts.back() + Duration::fromSeconds( entry._seconds ) );
        }
        // 키 · 복원 틱은 파일 값이다. 첫 dt 틱 앞의 키로 되돌리면 dt 목록 앞을, 끝 틱 뒤면 뒤를 읽는다 — 기록한 틱 [첫 틱, 끝 틱] 밖은 거절한다.
        const uint64 endTick       = uint64{ firstTick } + deltas.size();
        const auto   isOutsideKeys = [firstTick, endTick]( const vector<KeyEntry>& list )
        { return ContainerUtil::containsIf( list, [firstTick, endTick]( const KeyEntry& key )
          { return key._tick < firstTick || key._tick > endTick; } ); };
        const bool bKeysOutside = isOutsideKeys( keys ) || isOutsideKeys( restores );
        if ( endTick > std::numeric_limits<uint32>::max() || bKeysOutside )
        {
            SW_LOG_ERROR_ID( "ReplayPlayer.KeyOutsideRecording", "Replay player: refused to open - a key or restore chunk lies outside the recorded ticks %#..%#", firstTick, endTick );
            return false;
        }
        // 재생은 기록을 시작한 틱의 키(`ReplayRecorder::start` 가 찍는다)로 되돌린 자리에서 시작한다. 같은 틱의 키가 여럿이면 마지막 것이 그 틱이 돌기 직전의 상태다.
        const KeyEntry* pFirstKey = nullptr;
        for ( const KeyEntry& key : keys )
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
        if ( pWorld->restoreKey( firstTick, chunks[pFirstKey->_chunkIndex]._bytes ) == false )
        {
            SW_LOG_ERROR_ID( "ReplayPlayer.KeyNotRestored", "Replay player: the world could not restore the key snapshot of tick %#", firstTick );
            return false;
        }

        _pFile                = &file;
        _pWorld               = pWorld;
        _keys                 = std::move( keys );
        _restores             = std::move( restores );
        _hashes               = std::move( hashes );
        _deltas               = std::move( deltas );
        _tickStarts           = std::move( tickStarts );
        _firstTick            = firstTick;
        _endTick              = static_cast<uint32>( endTick );
        _maxSeekTicksPerFrame = maxSeekTicksPerFrame;
        _seekTarget           = 0;
        _divergedTick         = 0;
        _divergedObjects.clear();
        _bSeeking  = SW_FALSE;
        _bDiverged = SW_FALSE;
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
        for ( const KeyEntry& key : _keys )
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
        const bool bNeedsKey = pKey != nullptr && ( target < current || pKey->_tick > current );
        if ( bNeedsKey )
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

    uint32 ReplayPlayer::getTick() const
    {
        return _pWorld != nullptr ? _pWorld->getTick() : 0;
    }

    bool ReplayPlayer::isFinished() const
    {
        return _pWorld != nullptr && _pWorld->getTick() >= _endTick;
    }

    Duration ReplayPlayer::findTimeAtTick( uint32 tick ) const
    {
        // 재생 막대가 프레임마다 묻는다 — `open` 이 쌓아 둔 합을 읽는다(dt 전부를 프레임마다 더하지 않는다).
        if ( _tickStarts.empty() || tick <= _firstTick )
            return Duration::zero();
        const size_t index = MathUtil::min( static_cast<size_t>( tick - _firstTick ), _deltas.size() );
        return _tickStarts[index];
    }

    uint32 ReplayPlayer::findTickBeforeEnd( Duration length ) const
    {
        if ( length <= Duration::zero() )
            return _endTick;
        return findTickAtTime( findTimeAtTick( _endTick ) - length );
    }

    uint32 ReplayPlayer::findTickAtTime( Duration elapsed ) const
    {
        // 틱 자리의 끝 시간(`_tickStarts[자리 + 1]`)이 @p elapsed 보다 큰 첫 틱이다. dt 가 양수라 합은 오름차순이다(`open` 이 거른다).
        if ( _tickStarts.size() < 2 )
            return _endTick;
        const auto found = std::upper_bound( _tickStarts.begin() + 1, _tickStarts.end(), elapsed );
        if ( found == _tickStarts.end() )
            return _endTick;
        return _firstTick + static_cast<uint32>( found - ( _tickStarts.begin() + 1 ) );
    }

    expected<optional<uint32>> ReplayPlayer::findFirstHashMismatch( const ReplayFile& left, const ReplayFile& right )
    {
        vector<HashEntry> leftList;
        vector<HashEntry> rightList;
        uint32            badTick = 0;
        if ( ReplayPlayerInternal::collectHashes( left, leftList, badTick ) == false || ReplayPlayerInternal::collectHashes( right, rightList, badTick ) == false )
        {
            StringBuilder<constant::buffer::kMax64> detail;
            detail.appendFormat( "tick %#", badTick );
            return unexpected( Error{ ErrorKind::InvalidArgument, "a state hash chunk is not 8 bytes", detail.c_str() } );
        }
        if ( leftList.empty() || rightList.empty() )
            return optional<uint32>{};
        const uint32 firstTick  = MathUtil::max( leftList.front()._tick, rightList.front()._tick );
        const uint32 lastTick   = MathUtil::min( leftList.back()._tick, rightList.back()._tick );
        size_t       leftIndex  = 0;
        size_t       rightIndex = 0;
        // 두 목록을 틱 순으로 함께 걷는다. 함께 덮는 구간 앞의 해시는 건너뛴다.
        while ( leftIndex < leftList.size() && leftList[leftIndex]._tick < firstTick )
        {
            ++leftIndex;
        }
        while ( rightIndex < rightList.size() && rightList[rightIndex]._tick < firstTick )
        {
            ++rightIndex;
        }
        while ( leftIndex < leftList.size() && rightIndex < rightList.size() )
        {
            const HashEntry& leftHash  = leftList[leftIndex];
            const HashEntry& rightHash = rightList[rightIndex];
            const uint32     tick      = MathUtil::min( leftHash._tick, rightHash._tick );
            if ( tick > lastTick )
                break;
            if ( leftHash._tick != rightHash._tick || leftHash._hash != rightHash._hash )
                return optional<uint32>{ tick };
            ++leftIndex;
            ++rightIndex;
        }
        return optional<uint32>{};
    }

    bool ReplayPlayer::stepVerified()
    {
        const uint32 tick = _pWorld->getTick();
        // 기록이 이 틱에 키로 돌아갔으면(로컬 킬캠 복귀) 재생도 같은 키로 돌아간다. 기록 밖에서 바뀐 상태와 복원이 남긴 차이가 그 키에 들어 있다.
        const KeyEntry* const pRestore = VectorUtil::findSortedBy<&KeyEntry::_tick>( _restores, tick );
        if ( pRestore != nullptr && _pWorld->restoreKey( tick, _pFile->getChunks()[pRestore->_chunkIndex]._bytes ) == false )
        {
            SW_LOG_ERROR_ID( "ReplayPlayer.KeyNotRestored", "Replay player: the world could not restore the key snapshot of tick %# where the recording returned to it - playback stops here", tick );
            _divergedTick = tick;
            _bDiverged    = SW_TRUE;
            _bSeeking     = SW_FALSE;
            return false;
        }
        // `open` 이 키를 기록한 틱 안으로 묶었으므로 `_firstTick <= tick` 이고, 부르는 쪽이 `tick < _endTick` 을 지킨다.
        SW_ASSERT( tick >= _firstTick && tick - _firstTick < _deltas.size() );
        const uint64           replayed  = _pWorld->stepReplayTick( _deltas[tick - _firstTick] );
        const HashEntry* const pRecorded = VectorUtil::findSortedBy<&HashEntry::_tick>( _hashes, tick );
        if ( pRecorded != nullptr && replayed != pRecorded->_hash )
        {
            describeDivergedObjects( tick );
            SW_LOG_ERROR_ID( "Replay.Diverged", "Replay diverged at tick %#: recorded state hash %# and replayed %#, differing objects: %# - playback stops here", tick, pRecorded->_hash, replayed,
                             _divergedObjects.c_str() );
            _divergedTick = tick;
            _bDiverged    = SW_TRUE;
            _bSeeking     = SW_FALSE;
            return false;
        }
        return true;
    }

    void ReplayPlayer::describeDivergedObjects( uint32 tick )
    {
        _divergedObjects.clear();
        const vector<GameObjectHash>* const pReplayedList = _pWorld->findTickObjectHashes();
        // 같은 틱의 요약이 여럿이면(기록 중 되감기) 해시와 같이 처음 것을 본다.
        const vector<ReplayChunk>& chunks    = _pFile->getChunks();
        const ReplayChunk* const   pRecorded = VectorUtil::findIf( chunks, [tick]( const ReplayChunk& chunk )
        { return chunk._track == ReplayTrack::ObjectHashes && chunk._tick == tick; } );
        vector<string>             names;
        if ( pReplayedList == nullptr || pRecorded == nullptr )
            _divergedObjects = "unknown (the record has no object hashes - a shipping record - or the world has no objects)";
        else if ( GameObjectHash::findDifferingFromDigest( pRecorded->_bytes, *pReplayedList, names ) == false )
            _divergedObjects = "unknown (the object hash chunk is malformed)";
        else if ( names.empty() )
            _divergedObjects = "none (the objects match in their low 32 hash bits)";
        else
            _divergedObjects = StringUtil::join( names, ", " );
    }
} // namespace sw
