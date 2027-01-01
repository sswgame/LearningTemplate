#include "pch.h"

#include "Engine/Network/Session/NetStatePiece.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    NetStatePiece NetStatePiece::make( const vector<uint8>& state, uint32 offset )
    {
        SW_ASSERT( offset <= state.size() );
        const size_t  pieceBytes = MathUtil::min( state.size() - offset, static_cast<size_t>( NetStateDelta::getMaxStateBytes() ) );
        const auto    first      = state.begin() + static_cast<ptrdiff_t>( offset );
        NetStatePiece piece;
        piece._stateBytes = static_cast<uint32>( state.size() );
        piece._offset     = offset;
        piece._bytes.assign( first, first + static_cast<ptrdiff_t>( pieceBytes ) );
        return piece;
    }

    NetStateAssembly::NetStateAssembly()
        : _bytes{}
        , _stateBytes{ 0 }
        , _bStarted{ SW_FALSE }
    {
    }

    bool NetStateAssembly::tryAppend( const NetStatePiece& piece )
    {
        if ( piece._offset == 0 )
        {
            reset();
            _stateBytes = piece._stateBytes;
            _bStarted   = SW_TRUE;
        }
        const bool bContinues = _bStarted == SW_TRUE && piece._stateBytes == _stateBytes && piece._offset == _bytes.size();
        const bool bInLimit   = piece._stateBytes <= static_cast<uint32>( NetStateDelta::getMaxSplitStateBytes() ) && piece._bytes.size() <= _stateBytes - _bytes.size();
        const bool bEmpty     = piece._bytes.empty() && piece._stateBytes > 0; // 나아가지 않는 조각은 보내는 쪽이 만들지 않는다
        const bool bValid     = bContinues && bInLimit && bEmpty == false;
        if ( bValid == false )
        {
            reset();
            return false;
        }
        _bytes.insert( _bytes.end(), piece._bytes.begin(), piece._bytes.end() );
        return true;
    }

    bool NetStateAssembly::tryTake( vector<uint8>& outBytes )
    {
        if ( _bStarted == SW_FALSE || _bytes.size() != _stateBytes )
            return false;
        outBytes = std::move( _bytes );
        reset();
        return true;
    }

    void NetStateAssembly::reset()
    {
        _bytes.clear();
        _stateBytes = 0;
        _bStarted   = SW_FALSE;
    }

    bool NetStateSendQueue::tryPush( int32 connectionID, uint64 key, shared_ptr<const vector<uint8>> pBytes )
    {
        const int32 maxStateBytes = NetStateDelta::getMaxSplitStateBytes();
        if ( pBytes->size() > static_cast<size_t>( maxStateBytes ) )
        {
            SW_LOG_ERROR_ONCE_ID( "NetState.SplitStateTooLarge", "나누어 보낼 상태(열쇠 %#)가 %# 바이트라 상한 %# 바이트를 넘어 보내지 않습니다 - 서버 설정 _netLimit._maxSplitStateBytes 를 올립니다", key, pBytes->size(),
                                  maxStateBytes );
            return false;
        }
        for ( Entry& entry : _listEntry )
        {
            const bool bReplaceable = entry._offset == 0 && entry._connectionID == connectionID && entry._key == key;
            if ( bReplaceable == false )
                continue;
            entry._pBytes = std::move( pBytes );
            return true;
        }
        Entry entry;
        entry._pBytes       = std::move( pBytes );
        entry._connectionID = connectionID;
        entry._key          = key;
        _listEntry.push_back( std::move( entry ) );
        return true;
    }

    void NetStateSendQueue::remove( int32 connectionID )
    {
        (void)VectorUtil::removeIf( _listEntry, [connectionID]( const Entry& entry )
        { return entry._connectionID == connectionID; } );
    }

    bool NetStateSendQueue::isPending( int32 connectionID ) const
    {
        return VectorUtil::findBy<&Entry::_connectionID>( _listEntry, connectionID ) != nullptr;
    }

    bool NetStateSendQueue::isPending( int32 connectionID, uint64 key ) const
    {
        return ContainerUtil::containsIf( _listEntry, [connectionID, key]( const Entry& entry )
        { return entry._connectionID == connectionID && entry._key == key; } );
    }

    bool NetStateSendQueue::isBlocked( const vector<int32>& listBlocked, int32 connectionID )
    {
        return VectorUtil::contains( listBlocked, connectionID );
    }

    void NetStateSendQueue::advance( Entry& inoutEntry, uint32 pieceBytes )
    {
        inoutEntry._offset += pieceBytes;
        inoutEntry._bDone = inoutEntry._offset == inoutEntry._pBytes->size() ? SW_TRUE : SW_FALSE;
    }

    void NetStateSendQueue::removeDone()
    {
        (void)VectorUtil::removeIf( _listEntry, []( const Entry& entry )
        { return entry._bDone == SW_TRUE; } );
    }
} // namespace sw
