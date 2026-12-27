#include "pch.h"

#include "Game/Framework/Runtime/Character/Control/Intent/IntentRewindBuffer.h"

#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"

namespace sw
{
    IntentRewindBuffer::IntentRewindBuffer()
        : _snapshots{}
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
        if ( _snapshots.empty() == false && tick <= _snapshots.back()._tick )
        {
            SW_LOG_ERROR_ID( "IntentRewind.RewindKeyTickDoes", "Rewind key at tick %# does not follow tick %# - discard the future after a seek first", tick, _snapshots.back()._tick );
            return false;
        }
        if ( bytes.size() > _maxBytes )
        {
            SW_LOG_ERROR_ID( "IntentRewind.RewindKeyTickBytes", "Rewind key at tick %# is %# bytes, over the whole budget of %# bytes - it is not kept", tick, static_cast<uint64>( bytes.size() ),
                             static_cast<uint64>( _maxBytes ) );
            return false;
        }
        _byteCount += bytes.size();
        _snapshots.push_back( KeySnapshot{ std::move( bytes ), tick } );
        // 상한 — 가장 오래된 것부터 버린다(방금 넣은 것은 상한 안이라 남는다).
        size_t dropCount = 0;
        while ( _byteCount > _maxBytes && dropCount + 1 < _snapshots.size() )
        {
            _byteCount -= _snapshots[dropCount]._bytes.size();
            ++dropCount;
        }
        _snapshots.erase( _snapshots.begin(), _snapshots.begin() + static_cast<ptrdiff_t>( dropCount ) );
        return true;
    }

    const IntentRewindBuffer::KeySnapshot* IntentRewindBuffer::findAtOrBefore( uint32 tick ) const
    {
        const KeySnapshot* pFound = nullptr;
        for ( const KeySnapshot& snapshot : _snapshots )
        {
            if ( snapshot._tick > tick )
                break;
            pFound = &snapshot;
        }
        return pFound;
    }

    const IntentRewindBuffer::KeySnapshot* IntentRewindBuffer::findOldest() const
    {
        return _snapshots.empty() ? nullptr : &_snapshots.front();
    }

    void IntentRewindBuffer::discardAfter( uint32 tick )
    {
        while ( _snapshots.empty() == false && _snapshots.back()._tick > tick )
        {
            _byteCount -= _snapshots.back()._bytes.size();
            _snapshots.pop_back();
        }
    }

    void IntentRewindBuffer::clear()
    {
        _snapshots.clear();
        _byteCount = 0;
    }
} // namespace sw
