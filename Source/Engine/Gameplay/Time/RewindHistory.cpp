#include "pch.h"

#include "Engine/Gameplay/Time/RewindHistory.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    void RewindHistory::setLimits( Duration maxLength, size_t maxByteCount )
    {
        _maxLength    = maxLength;
        _maxByteCount = maxByteCount;
        trim();
    }

    void RewindHistory::record( vector<uint8>&& frame, Duration gap )
    {
        if ( _bHasNewest == SW_TRUE )
        {
            const size_t limit  = MathUtil::min( _newest.size(), frame.size() );
            size_t       prefix = 0;
            while ( prefix < limit && _newest[prefix] == frame[prefix] )
            {
                ++prefix;
            }
            size_t suffix = 0;
            while ( suffix < limit - prefix && _newest[_newest.size() - 1 - suffix] == frame[frame.size() - 1 - suffix] )
            {
                ++suffix;
            }
            Older older{};
            older._middle.assign( _newest.begin() + static_cast<ptrdiff_t>( prefix ), _newest.end() - static_cast<ptrdiff_t>( suffix ) );
            older._prefix = static_cast<uint32>( prefix );
            older._suffix = static_cast<uint32>( suffix );
            older._gap    = gap;
            _olderByteCount += older._middle.size() + sizeof( Older );
            _length += gap;
            _listOlder.push_back( std::move( older ) );
        }
        _newest     = std::move( frame );
        _bHasNewest = SW_TRUE;
        trim();
    }

    bool RewindHistory::stepBack()
    {
        if ( _listOlder.empty() )
            return false;
        const Older&  older = _listOlder.back();
        vector<uint8> frame;
        frame.reserve( older._prefix + older._middle.size() + older._suffix );
        frame.insert( frame.end(), _newest.begin(), _newest.begin() + static_cast<ptrdiff_t>( older._prefix ) );
        frame.insert( frame.end(), older._middle.begin(), older._middle.end() );
        frame.insert( frame.end(), _newest.end() - static_cast<ptrdiff_t>( older._suffix ), _newest.end() );
        _newest = std::move( frame );
        _olderByteCount -= older._middle.size() + sizeof( Older );
        _length -= older._gap;
        _listOlder.pop_back();
        return true;
    }

    Duration RewindHistory::getNewestGap() const
    {
        return _listOlder.empty() ? Duration::zero() : _listOlder.back()._gap;
    }

    void RewindHistory::clear()
    {
        _listOlder.clear();
        _newest.clear();
        _olderByteCount = 0;
        _length         = Duration::zero();
        _bHasNewest     = SW_FALSE;
    }

    void RewindHistory::trim()
    {
        while ( _listOlder.empty() == false )
        {
            const bool bOverLength = _length > _maxLength;
            const bool bOverBytes  = getByteCount() > _maxByteCount;
            if ( bOverLength == false && bOverBytes == false )
                break;
            const Older& oldest = _listOlder.front();
            _olderByteCount -= oldest._middle.size() + sizeof( Older );
            _length -= oldest._gap;
            _listOlder.pop_front();
        }
    }
} // namespace sw
