#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/UserContent/Runtime/UserContentClient.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Game/Framework/Runtime/Online/Service/OnlineClientFactory.h"

namespace sw
{
    UserContentClient::UserContentClient()
        : _listContent{}
    {
    }

    void UserContentClient::onCallSucceeded( NetMessageKey<UserContentListMethod>, const UserContentListRequest& request, const UserContentListReply& reply )
    {
        if ( request._cursor.empty() == false )
            return;
        _listContent = reply._listContent;
    }

    void UserContentClient::onCallSucceeded( NetMessageKey<UserContentDeleteMethod>, const UserContentKeyRequest& request, const UserContentResultReply& /*reply*/ )
    {
        const optional<int32> contentIndex = VectorUtil::findIndexBy<&UserContentView::_contentKey, int32>( _listContent, request._contentKey );
        if ( contentIndex.has_value() )
            VectorUtil::removeAt( _listContent, static_cast<size_t>( *contentIndex ) );
    }

    SW_GAME_REGISTER_ONLINE_CLIENT( UserContentClient );
} // namespace sw
