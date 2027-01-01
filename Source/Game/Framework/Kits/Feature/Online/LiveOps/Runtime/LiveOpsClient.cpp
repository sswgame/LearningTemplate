#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Runtime/LiveOpsClient.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"

#include "Game/Framework/Runtime/Online/Service/OnlineClientFactory.h"

namespace sw
{
    LiveOpsClient::LiveOpsClient()
        : _listEvent{}
        , _statePages{}
        , _region{}
        , _revision{ 0 }
        , _buildVersion{ 0 }
        , _bRequested{ SW_FALSE }
    {
    }

    uint64 LiveOpsClient::requestLiveState( string_view region, uint32 buildVersion, const OnlineReplyDelegate<LiveOpsStateReply>& onReply )
    {
        // onPush 가 _region 자신을 region 으로 넘기므로, 옮김 대입으로 옛 버퍼가 풀리기 전에 요청부터 채운다
        LiveOpsStateRequest request;
        request._region       = string( region );
        request._buildVersion = buildVersion;
        _region               = request._region;
        _buildVersion         = buildVersion;
        _bRequested           = SW_TRUE;
        return call<LiveOpsGetLiveStateMethod>( request, onReply );
    }

    bool LiveOpsClient::hasEventType( string_view type ) const
    {
        return VectorUtil::containsBy<&LiveEventState::_type>( _listEvent, type );
    }

    void LiveOpsClient::onPush( NetMessageKey<LiveOpsLiveStatePush>, const OnlineNoBody& /*body*/ )
    {
        if ( _bRequested == SW_FALSE )
            return;
        (void)requestLiveState( _region, _buildVersion, OnlineReplyDelegate<LiveOpsStateReply>{} ); // 알림에는 내용이 없으므로 이 계정의 대상에 맞는 이벤트를 다시 받는다
    }

    void LiveOpsClient::onCallSucceeded( NetMessageKey<LiveOpsGetLiveStateMethod>, const LiveOpsStateRequest& request, const LiveOpsStateReply& reply )
    {
        if ( request._afterEventID.empty() )
        {
            _statePages = reply;
        }
        else if ( request._afterEventID == _statePages._nextEventID )
        {
            _statePages._listEvent.insert( _statePages._listEvent.end(), reply._listEvent.begin(), reply._listEvent.end() );
            _statePages._nextEventID = reply._nextEventID;
        }
        else
        {
            return; // 그사이 첫 쪽부터 다시 받았거나 계정이 바뀌었다
        }
        if ( _statePages._nextEventID.empty() == false )
        {
            LiveOpsStateRequest next = request;
            next._afterEventID       = _statePages._nextEventID;
            (void)call<LiveOpsGetLiveStateMethod>( next, SW_DELEGATE_METHOD( OnlineReplyDelegate<LiveOpsStateReply>, &LiveOpsClient::onStatePageReplied, this ) );
            return;
        }
        // 다 모은 뒤에 한 번에 바꾼다 — 앞 쪽만 넣으면 뒤 쪽의 이벤트가 끝난 것으로 보인다
        _listEvent  = std::move( _statePages._listEvent );
        _statePages = LiveOpsStateReply{};
        ++_revision;
    }

    void LiveOpsClient::onStatePageReplied( const OnlineResult<LiveOpsStateReply>& result )
    {
        if ( result.isOk() || _statePages._nextEventID.empty() )
            return;
        SW_LOG_WARNING_ID( "LiveOpsClient.StatePageFailed", "열린 이벤트의 다음 쪽을 받지 못해 이전 목록을 둡니다(오류 %#)", result._errorCode );
        _statePages = LiveOpsStateReply{};
    }

    SW_GAME_REGISTER_ONLINE_CLIENT( LiveOpsClient );
} // namespace sw
