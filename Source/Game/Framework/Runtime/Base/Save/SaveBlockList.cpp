#include "pch.h"

#include "Game/Framework/Runtime/Base/Save/SaveBlockList.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Delegate/SubscriptionList.h"

namespace sw
{
    SaveBlockList::SaveBlockList()
        : _listBlock{}
        , _pSubscriptions{ make_unique<SubscriptionList<>>( SW_DELEGATE_METHOD( SubscriptionList<>::ReleaseFunction, &SaveBlockList::releaseBlock, this ) ) }
    {
    }

    SaveBlockList::~SaveBlockList() = default;

    Subscription SaveBlockList::block( const hashed_string& reason )
    {
        // id 는 살아 있는 막기 사이에서만 겹치지 않으면 된다. 풀린 구독은 목록에서 빠져 다시 풀리지 않으므로, 끝 막기 id + 1 이면 카운터 없이 0 을 피하고 겹치지 않는다.
        const uint64 id = _listBlock.empty() ? 1u : _listBlock.back()._id + 1u;
        _listBlock.push_back( Block{ id, reason } );
        return _pSubscriptions->issue( id );
    }

    const hashed_string* SaveBlockList::findBlockReason() const
    {
        return _listBlock.empty() ? nullptr : &_listBlock.front()._reason;
    }

    void SaveBlockList::releaseBlock( uint64 id )
    {
        VectorUtil::removeSingleBy<&Block::_id>( _listBlock, id );
    }
} // namespace sw
