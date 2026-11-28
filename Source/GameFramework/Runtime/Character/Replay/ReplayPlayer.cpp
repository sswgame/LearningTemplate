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
        vector<KeyEntry>           listKey;
        vector<HashEntry>          listHash;
        uint32                     endTick   = 0;
        const vector<ReplayChunk>& listChunk = file.getChunks();
        for ( size_t chunkIndex = 0; chunkIndex < listChunk.size(); ++chunkIndex )
        {
            const ReplayChunk& chunk = listChunk[chunkIndex];
            endTick                  = MathUtil::max( endTick, chunk._tick + 1 );
            if ( chunk._track == ReplayTrack::KeySnapshot )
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

        _pFile                = &file;
        _pWorld               = pWorld;
        _listKey              = std::move( listKey );
        _listHash             = std::move( listHash );
        _endTick              = endTick;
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
        const uint32 tick  = _pWorld->getTick();
        const auto   found = std::lower_bound( _listHash.begin(), _listHash.end(), tick, []( const HashEntry& entry, uint32 value )
          { return entry._tick < value; } );
        if ( found != _listHash.end() && found->_tick == tick )
        {
            const uint64 replayed = _pWorld->computeStateHash();
            if ( replayed != found->_hash )
            {
                SW_LOG_ERROR_ID( "Replay.Diverged", "Replay diverged at tick %#: recorded state hash %# and replayed %# - playback stops here", tick, found->_hash, replayed );
                _divergedTick = tick;
                _bDiverged    = SW_TRUE;
                _bSeeking     = SW_FALSE;
                return false;
            }
        }
        _pWorld->stepTick();
        return true;
    }
} // namespace sw
