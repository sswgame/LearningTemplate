#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/ServerList.h"

namespace sw
{
    ServerList::ServerList()
        : _listEntry{}
        , _pClient{ nullptr }
        , _status{}
    {
    }

    bool ServerList::refresh( string_view kind )
    {
        if ( _status.isPending() )
            return false;
        if ( _pClient == nullptr )
        {
            _listEntry.clear();
            _status.fail( OnlineError::kUnavailable );
            return false;
        }
        _status.begin();
        // 범위 밖 종류는 보내지 않고 이 호출 안에서 바로 onServerList(kInvalidRequest)로 끝난다.
        ServerListRequest request;
        request._kind = string( kind );
        (void)_pClient->call<ServerDirectoryMethod::ListServers>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<ServerDirectoryMethod::ListServers>, &ServerList::onServerList, this ) );
        return _status._state != AsyncLoadState::Failed;
    }

    void ServerList::onServerList( const OnlineResult<ServerListReply>& result )
    {
        if ( result._errorCode != OnlineError::kOk )
        {
            _listEntry.clear(); // 낡은 목록을 새것처럼 남기지 않는다
            _status.fail( result._errorCode );
            return;
        }
        _listEntry = result._reply._listEntry;
        _status.finish();
    }
} // namespace sw
