#include "pch.h"

#include "Game/Framework/Runtime/Foundation/Save/SaveLock.h"

#include "Core/Delegate/SubscriptionList.h"

namespace sw
{
    SaveLock::SaveLock()
        : _listBlock{}
        , _pSubscriptions{ make_unique<SubscriptionList<>>( SW_DELEGATE_METHOD( SubscriptionList<>::ReleaseFunction, &SaveLock::releaseBlock, this ) ) }
    {
    }

    SaveLock::~SaveLock() = default;

    Subscription SaveLock::block( const hashed_string& reason )
    {
        // id 는 살아 있는 막기 사이에서만 겹치지 않으면 된다. 풀린 구독은 목록에서 빠져 다시 풀리지 않으므로, 끝 막기 id + 1 이면 카운터 없이 0 을 피하고 겹치지 않는다.
        const uint64 id = _listBlock.empty() ? 1u : _listBlock.back()._id + 1u;
        _listBlock.push_back( Block{ id, reason } );
        return _pSubscriptions->issue( id );
    }

    const hashed_string* SaveLock::findBlockReason() const
    {
        return _listBlock.empty() ? nullptr : &_listBlock.front()._reason;
    }

    void SaveLock::releaseBlock( uint64 id )
    {
        for ( size_t index = 0; index < _listBlock.size(); ++index )
        {
            if ( _listBlock[index]._id == id )
            {
                _listBlock.erase( _listBlock.begin() + static_cast<ptrdiff_t>( index ) );
                return;
            }
        }
    }
} // namespace sw
