#include "pch.h"

#include "Game/Framework/Runtime/Character/Replay/ReplayPlayer.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Replay/ReplayFile.h"
#include "Engine/Scene/SceneObjectHash.h"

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

            /** @brief 틱 하나의 기록 해시입니다. */
            struct TickHash
            {
                uint32 _tick{ 0 };
                uint64 _hash{ 0 };
            };

            /** @brief 상태 해시 덩이 하나(u64 하나)를 읽습니다. 8 바이트가 아니면 false 입니다. */
            static bool readHash( const ReplayChunk& chunk, uint64& outHash )
            {
                ByteReader reader( chunk._bytes.data(), chunk._bytes.size() );
                outHash = reader.readUint64();
                return reader.hasFailed() == false && reader.getRemainingByteCount() == 0;
            }

            /** @brief @p file 의 상태 해시를 틱 오름차순으로 모으고 같은 틱은 처음 것만 남깁니다. 깨진 덩이가 있으면 그 틱을 @p outBadTick 에 두고 false 입니다. */
            static bool collectHashes( const ReplayFile& file, vector<TickHash>& outListHash, uint32& outBadTick )
            {
                outListHash.clear();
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
                    outListHash.push_back( TickHash{ chunk._tick, hash } );
                }
                std::stable_sort( outListHash.begin(), outListHash.end(), []( const TickHash& lhs, const TickHash& rhs )
                { return lhs._tick < rhs._tick; } );
                outListHash.erase( std::unique( outListHash.begin(), outListHash.end(), []( const TickHash& lhs, const TickHash& rhs )
                { return lhs._tick == rhs._tick; } ),
                                   outListHash.end() );
                return true;
            }
        };
    } // namespace

    ReplayPlayer::ReplayPlayer()
        : _pFile{ nullptr }
        , _pWorld{ nullptr }
        , _listKey{}
        , _listRestore{}
        , _listHash{}
        , _listDelta{}
        , _listTickStart{}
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
        vector<KeyEntry>           listRestore; ///< 복원 표시의 틱과 그 틱에 돌아갈 키 덩이
        vector<HashEntry>          listHash;
        vector<DeltaEntry>         listDeltaEntry;
        const vector<ReplayChunk>& listChunk = file.getChunks();
        for ( size_t chunkIndex = 0; chunkIndex < listChunk.size(); ++chunkIndex )
        {
            const ReplayChunk& chunk = listChunk[chunkIndex];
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
                listDeltaEntry.push_back( DeltaEntry{ chunk._tick, seconds } );
            }
            else if ( chunk._track == ReplayTrack::KeySnapshot )
            {
                listKey.push_back( KeyEntry{ chunk._tick, chunkIndex } );
            }
            else if ( chunk._track == ReplayTrack::Restore )
            {
                // 복원 표시는 그 틱에 찍은 키(`ReplayRecorder::captureRestorePoint`, 표시 바로 앞 덩이)로 돌아간다. 아직 덩이 차례 그대로인 키 목록의 뒤에서 찾는다.
                ByteReader   reader( chunk._bytes.data(), chunk._bytes.size() );
                const uint32 keyTick     = reader.readUint32();
                const auto   found       = std::find_if( listKey.rbegin(), listKey.rend(), [&chunk]( const KeyEntry& key )
                        { return key._tick == chunk._tick; } );
                const bool   bWholeChunk = reader.hasFailed() == false && reader.getRemainingByteCount() == 0;
                const bool   bKeyFound   = keyTick == chunk._tick && found != listKey.rend();
                if ( bWholeChunk == false || bKeyFound == false )
                {
                    // shortcut: 앞 틱의 키로 되감는 표시(기록 중 되감기)는 같은 틱의 dt 를 두 번 적어 아래 dt 검사에서도 거절된다. 그런 기록을 만드는 기능이 생기면 Restore 뒤 구간을 따로 읽는다.
                    SW_LOG_ERROR_ID( "ReplayPlayer.RestoreUnsupported", "Replay player: refused to open - the restore chunk of tick %# does not return to a key captured at that tick", chunk._tick );
                    return false;
                }
                listRestore.push_back( KeyEntry{ chunk._tick, found->_chunkIndex } );
            }
            else if ( chunk._track == ReplayTrack::StateHash )
            {
                uint64 hash = 0;
                if ( ReplayPlayerInternal::readHash( chunk, hash ) == false )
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
        std::stable_sort( listRestore.begin(), listRestore.end(), []( const KeyEntry& lhs, const KeyEntry& rhs )
        { return lhs._tick < rhs._tick; } );
        std::stable_sort( listHash.begin(), listHash.end(), []( const HashEntry& lhs, const HashEntry& rhs )
        { return lhs._tick < rhs._tick; } );
        std::stable_sort( listDeltaEntry.begin(), listDeltaEntry.end(), []( const DeltaEntry& lhs, const DeltaEntry& rhs )
        { return lhs._tick < rhs._tick; } );
        // 기록기는 dt 가 있는 틱(시뮬레이션이 돈 틱)마다 dt 를 하나 적는다. 빠지거나 겹친 틱은 돌 시간을 모르는 틱이다.
        // 로컬 킬캠은 기록기를 떼고 지난 틱을 돌므로 같은 틱을 두 번 적지 않는다.
        if ( listDeltaEntry.empty() )
        {
            SW_LOG_ERROR_ID( "ReplayPlayer.FrameDeltaMissing", "Replay player: refused to open - the file has no frame delta chunk (an intent-only file plays through intent.play)" );
            return false;
        }
        vector<float32>  listDelta;
        vector<Duration> listTickStart;
        listDelta.reserve( listDeltaEntry.size() );
        listTickStart.reserve( listDeltaEntry.size() + 1 );
        listTickStart.push_back( Duration::zero() );
        const uint32 firstTick = listDeltaEntry.front()._tick;
        Duration     recorded  = Duration::zero();
        for ( const DeltaEntry& entry : listDeltaEntry )
        {
            if ( entry._tick != firstTick + static_cast<uint32>( listDelta.size() ) )
            {
                SW_LOG_ERROR_ID( "ReplayPlayer.FrameDeltaGap", "Replay player: refused to open - the frame delta of tick %# follows tick %# (each recorded tick needs exactly one)", entry._tick,
                                 firstTick + static_cast<uint32>( listDelta.size() ) - 1 );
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
            listDelta.push_back( entry._seconds );
            // 시간 찾기 둘(`findTimeAtTick` · `findTickAtTime`)이 읽는 합이다. 예전에 두 함수가 부를 때마다 더하던 차례 그대로 더해 짝이 어긋나지 않는다.
            listTickStart.push_back( listTickStart.back() + Duration::fromSeconds( entry._seconds ) );
        }
        // 키 · 복원 틱은 파일 값이다. 첫 dt 틱 앞의 키로 되돌리면 dt 목록 앞을, 끝 틱 뒤면 뒤를 읽는다 — 기록한 틱 [첫 틱, 끝 틱] 밖은 거절한다.
        const uint64 endTick       = uint64{ firstTick } + listDelta.size();
        const auto   isOutsideKeys = [firstTick, endTick]( const vector<KeyEntry>& list )
        { return std::any_of( list.begin(), list.end(), [firstTick, endTick]( const KeyEntry& key )
          { return key._tick < firstTick || key._tick > endTick; } ); };
        const bool bKeysOutside = isOutsideKeys( listKey ) || isOutsideKeys( listRestore );
        if ( endTick > std::numeric_limits<uint32>::max() || bKeysOutside )
        {
            SW_LOG_ERROR_ID( "ReplayPlayer.KeyOutsideRecording", "Replay player: refused to open - a key or restore chunk lies outside the recorded ticks %#..%#", firstTick, endTick );
            return false;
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
        _listRestore          = std::move( listRestore );
        _listHash             = std::move( listHash );
        _listDelta            = std::move( listDelta );
        _listTickStart        = std::move( listTickStart );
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
        if ( _listTickStart.empty() || tick <= _firstTick )
            return Duration::zero();
        const size_t index = MathUtil::min( static_cast<size_t>( tick - _firstTick ), _listDelta.size() );
        return _listTickStart[index];
    }

    uint32 ReplayPlayer::findTickBeforeEnd( Duration length ) const
    {
        if ( length <= Duration::zero() )
            return _endTick;
        return findTickAtTime( findTimeAtTick( _endTick ) - length );
    }

    uint32 ReplayPlayer::findTickAtTime( Duration elapsed ) const
    {
        // 틱 자리의 끝 시간(`_listTickStart[자리 + 1]`)이 @p elapsed 보다 큰 첫 틱이다. dt 가 양수라 합은 오름차순이다(`open` 이 거른다).
        if ( _listTickStart.size() < 2 )
            return _endTick;
        const auto found = std::upper_bound( _listTickStart.begin() + 1, _listTickStart.end(), elapsed );
        if ( found == _listTickStart.end() )
            return _endTick;
        return _firstTick + static_cast<uint32>( found - ( _listTickStart.begin() + 1 ) );
    }

    expected<optional<uint32>> ReplayPlayer::findFirstHashMismatch( const ReplayFile& left, const ReplayFile& right )
    {
        vector<ReplayPlayerInternal::TickHash> listLeft;
        vector<ReplayPlayerInternal::TickHash> listRight;
        uint32                                 badTick = 0;
        if ( ReplayPlayerInternal::collectHashes( left, listLeft, badTick ) == false || ReplayPlayerInternal::collectHashes( right, listRight, badTick ) == false )
        {
            StringBuilder<constant::buffer::kMax64> detail;
            detail.appendFormat( "tick %#", badTick );
            return unexpected( Error{ ErrorKind::InvalidArgument, "a state hash chunk is not 8 bytes", detail.c_str() } );
        }
        if ( listLeft.empty() || listRight.empty() )
            return optional<uint32>{};
        const uint32 firstTick  = MathUtil::max( listLeft.front()._tick, listRight.front()._tick );
        const uint32 lastTick   = MathUtil::min( listLeft.back()._tick, listRight.back()._tick );
        size_t       leftIndex  = 0;
        size_t       rightIndex = 0;
        // 두 목록을 틱 순으로 함께 걷는다. 함께 덮는 구간 앞의 해시는 건너뛴다.
        while ( leftIndex < listLeft.size() && listLeft[leftIndex]._tick < firstTick )
        {
            ++leftIndex;
        }
        while ( rightIndex < listRight.size() && listRight[rightIndex]._tick < firstTick )
        {
            ++rightIndex;
        }
        while ( leftIndex < listLeft.size() && rightIndex < listRight.size() )
        {
            const ReplayPlayerInternal::TickHash& leftHash  = listLeft[leftIndex];
            const ReplayPlayerInternal::TickHash& rightHash = listRight[rightIndex];
            const uint32                          tick      = MathUtil::min( leftHash._tick, rightHash._tick );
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
        const auto restore      = std::lower_bound( _listRestore.begin(), _listRestore.end(), tick, []( const KeyEntry& entry, uint32 value )
             { return entry._tick < value; } );
        const bool bRestoreTick = restore != _listRestore.end() && restore->_tick == tick;
        if ( bRestoreTick && _pWorld->restoreKey( tick, _pFile->getChunks()[restore->_chunkIndex]._bytes ) == false )
        {
            SW_LOG_ERROR_ID( "ReplayPlayer.KeyNotRestored", "Replay player: the world could not restore the key snapshot of tick %# where the recording returned to it - playback stops here", tick );
            _divergedTick = tick;
            _bDiverged    = SW_TRUE;
            _bSeeking     = SW_FALSE;
            return false;
        }
        // `open` 이 키를 기록한 틱 안으로 묶었으므로 `_firstTick <= tick` 이고, 부르는 쪽이 `tick < _endTick` 을 지킨다.
        SW_ASSERT( tick >= _firstTick && tick - _firstTick < _listDelta.size() );
        const uint64 replayed      = _pWorld->stepReplayTick( _listDelta[tick - _firstTick] );
        const auto   found         = std::lower_bound( _listHash.begin(), _listHash.end(), tick, []( const HashEntry& entry, uint32 value )
                  { return entry._tick < value; } );
        const bool   bHashRecorded = found != _listHash.end() && found->_tick == tick;
        if ( bHashRecorded && replayed != found->_hash )
        {
            describeDivergedObjects( tick );
            SW_LOG_ERROR_ID( "Replay.Diverged", "Replay diverged at tick %#: recorded state hash %# and replayed %#, differing objects: %# - playback stops here", tick, found->_hash, replayed,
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
        const vector<SceneObjectHash>* const pListReplayed = _pWorld->findTickObjectHashes();
        // 같은 틱의 요약이 여럿이면(기록 중 되감기) 해시와 같이 처음 것을 본다.
        const vector<ReplayChunk>& listChunk = _pFile->getChunks();
        const auto                 recorded  = std::find_if( listChunk.begin(), listChunk.end(), [tick]( const ReplayChunk& chunk )
                         { return chunk._track == ReplayTrack::ObjectHashes && chunk._tick == tick; } );
        vector<string>             listName;
        if ( pListReplayed == nullptr || recorded == listChunk.end() )
        {
            _divergedObjects = "unknown (the record has no object hashes - a shipping record - or the world has no objects)";
        }
        else if ( SceneObjectHash::findDifferingFromDigest( recorded->_bytes, *pListReplayed, listName ) == false )
        {
            _divergedObjects = "unknown (the object hash chunk is malformed)";
        }
        else if ( listName.empty() )
        {
            _divergedObjects = "none (the objects match in their low 32 hash bits)";
        }
        else
        {
            for ( const string& name : listName )
            {
                if ( _divergedObjects.empty() == false )
                    _divergedObjects += ", ";
                _divergedObjects += name;
            }
        }
    }
} // namespace sw
