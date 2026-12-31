#include "pch.h"

#include "Game/Framework/Runtime/Character/Control/Intent/IntentRewindSession.h"

#include "Core/Math/MathUtil.h"

#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"

namespace sw
{
    IntentRewindSession::IntentRewindSession()
        : _buffer{}
        , _pWorld{ nullptr }
        , _targetTick{ 0 }
        , _bSeeking{ SW_FALSE }
    {
    }

    bool IntentRewindSession::initialize( const IntentRewindDesc& config, IIntentRewindTarget* pWorld )
    {
        if ( pWorld == nullptr )
        {
            SW_LOG_ERROR_ID( "IntentRewindSession.IntentRewindSessionRefusedStartNo", "IntentRewindSession: refused to start - there is no world to rewind" );
            return false;
        }
        if ( _buffer.initialize( config ) == false )
            return false; // 이유는 버퍼가 남겼다. 이전 상태 그대로다
        _pWorld     = pWorld;
        _targetTick = 0;
        _bSeeking   = SW_FALSE;
        return true;
    }

    bool IntentRewindSession::captureIfDue()
    {
        if ( _pWorld == nullptr )
            return true;
        const uint32 tick = _pWorld->getTick();
        if ( _buffer.isKeyTick( tick ) == false )
            return true;
        const IntentRewindBuffer::KeySnapshot* pExisting = _buffer.findAtOrBefore( tick );
        if ( pExisting != nullptr && pExisting->_tick == tick )
            return true; // 되감은 자리를 다시 돌다 만난 키 — 이미 있다
        vector<uint8> bytes;
        if ( _pWorld->captureKey( bytes ) == false )
        {
            SW_LOG_ERROR_ID( "IntentRewindSession.IntentRewindSessionWorldCouldNot", "IntentRewindSession: the world could not capture the key at tick %#", tick );
            return false;
        }
        return _buffer.add( tick, std::move( bytes ) );
    }

    bool IntentRewindSession::beginSeek( uint32 targetTick )
    {
        if ( _pWorld == nullptr )
        {
            SW_LOG_ERROR_ID( "IntentRewindSession.IntentRewindSessionSeekBeforeInitialize", "IntentRewindSession: seek before initialize" );
            return false;
        }
        if ( targetTick < _pWorld->getTick() )
        {
            const IntentRewindBuffer::KeySnapshot* pKey = _buffer.findAtOrBefore( targetTick );
            if ( pKey == nullptr )
            {
                SW_LOG_ERROR_ID( "IntentRewindSession.IntentRewindSessionNoKeyBefore", "IntentRewindSession: no key at or before tick %# - it is older than the oldest kept key (memory cap or recording start)", targetTick );
                return false;
            }
            const uint32        keyTick = pKey->_tick;
            const vector<uint8> bytes   = pKey->_bytes; // 되돌리는 동안 버퍼를 건드리지 않도록 복사한다
            if ( _pWorld->restoreKey( keyTick, bytes ) == false )
            {
                SW_LOG_ERROR_ID( "IntentRewindSession.IntentRewindSessionWorldCouldNot2", "IntentRewindSession: the world could not restore the key at tick %#", keyTick );
                return false;
            }
            // 되돌린 자리에서 다시 돌면 미래가 갈라진다 — 목표 뒤의 키는 버린다(목표 앞의 키는 같은 궤적이라 남긴다).
            _buffer.discardAfter( targetTick );
        }
        _targetTick = targetTick;
        _bSeeking   = _pWorld->getTick() < targetTick ? SW_TRUE : SW_FALSE;
        return true;
    }

    uint32 IntentRewindSession::stepSeek( uint32 maxTickCount )
    {
        if ( isSeeking() == false || _pWorld == nullptr )
            return 0;
        uint32 stepped = 0;
        while ( stepped < maxTickCount && _pWorld->getTick() < _targetTick )
        {
            if ( captureIfDue() == false )
                SW_LOG_WARNING_ID( "IntentRewindSession.IntentRewindSessionKeyNotKept", "IntentRewindSession: a key was not kept at tick %# while seeking - the seek goes on", _pWorld->getTick() );
            _pWorld->stepTick();
            ++stepped;
        }
        const uint32 remaining = getRemainingTickCount();
        if ( remaining == 0 )
            _bSeeking = SW_FALSE;
        return remaining;
    }

    uint32 IntentRewindSession::getRemainingTickCount() const
    {
        if ( _bSeeking == SW_FALSE || _pWorld == nullptr )
            return 0;
        const uint32 tick = _pWorld->getTick();
        return tick < _targetTick ? _targetTick - tick : 0;
    }

    bool IntentRewindSession::tryGetEarliestSeekableTick( uint32& outTick ) const
    {
        const IntentRewindBuffer::KeySnapshot* pOldest = _buffer.findOldest();
        if ( pOldest == nullptr )
            return false;
        outTick = pOldest->_tick;
        return true;
    }

    IntentRewindBuffer::IntentRewindBuffer()
        : _listSnapshot{}
        , _byteCount{ 0 }
        , _maxBytes{ 0 }
        , _intervalTicks{ 0 }
    {
    }

    bool IntentRewindBuffer::initialize( const IntentRewindDesc& config )
    {
        if ( ConfigRangeUtil::validateRanges( config, "IntentRewindBuffer" ) == false )
            return false;
        _intervalTicks = static_cast<uint32>( config._intervalTicks );
        _maxBytes      = static_cast<size_t>( config._maxMegabytes ) * constant::memory::kBytesPerMegabyte;
        clear();
        return true;
    }

    bool IntentRewindBuffer::isKeyTick( uint32 tick ) const
    {
        return _intervalTicks > 0 && tick % _intervalTicks == 0;
    }

    bool IntentRewindBuffer::add( uint32 tick, vector<uint8> bytes )
    {
        if ( _listSnapshot.empty() == false && tick <= _listSnapshot.back()._tick )
        {
            SW_LOG_ERROR_ID( "IntentRewind.RewindKeyTickDoes", "Rewind key at tick %# does not follow tick %# - discard the future after a seek first", tick, _listSnapshot.back()._tick );
            return false;
        }
        if ( bytes.size() > _maxBytes )
        {
            SW_LOG_ERROR_ID( "IntentRewind.RewindKeyTickBytes", "Rewind key at tick %# is %# bytes, over the whole budget of %# bytes - it is not kept", tick, static_cast<uint64>( bytes.size() ),
                             static_cast<uint64>( _maxBytes ) );
            return false;
        }
        _byteCount += bytes.size();
        _listSnapshot.push_back( KeySnapshot{ std::move( bytes ), tick } );
        // 상한 — 가장 오래된 것부터 버린다(방금 넣은 것은 상한 안이라 남는다).
        size_t dropCount = 0;
        while ( _byteCount > _maxBytes && dropCount + 1 < _listSnapshot.size() )
        {
            _byteCount -= _listSnapshot[dropCount]._bytes.size();
            ++dropCount;
        }
        _listSnapshot.erase( _listSnapshot.begin(), _listSnapshot.begin() + static_cast<ptrdiff_t>( dropCount ) );
        return true;
    }

    const IntentRewindBuffer::KeySnapshot* IntentRewindBuffer::findAtOrBefore( uint32 tick ) const
    {
        const KeySnapshot* pFound = nullptr;
        for ( const KeySnapshot& snapshot : _listSnapshot )
        {
            if ( snapshot._tick > tick )
                break;
            pFound = &snapshot;
        }
        return pFound;
    }

    const IntentRewindBuffer::KeySnapshot* IntentRewindBuffer::findOldest() const
    {
        return _listSnapshot.empty() ? nullptr : &_listSnapshot.front();
    }

    void IntentRewindBuffer::discardAfter( uint32 tick )
    {
        while ( _listSnapshot.empty() == false && _listSnapshot.back()._tick > tick )
        {
            _byteCount -= _listSnapshot.back()._bytes.size();
            _listSnapshot.pop_back();
        }
    }

    void IntentRewindBuffer::clear()
    {
        _listSnapshot.clear();
        _byteCount = 0;
    }
} // namespace sw
