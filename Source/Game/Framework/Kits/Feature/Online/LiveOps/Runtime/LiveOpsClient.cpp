#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Runtime/LiveOpsClient.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Game/Framework/Runtime/Online/Service/OnlineClientFactory.h"

namespace sw
{
    LiveOpsClient::LiveOpsClient()
        : _listEvent{}
        , _region{}
        , _revision{ 0 }
        , _buildVersion{ 0 }
        , _bRequested{ SW_FALSE }
    {
    }

    uint64 LiveOpsClient::requestLiveState( string_view region, uint32 buildVersion, const OnlineReplyDelegate<LiveOpsMethod::GetLiveState>& onReply )
    {
        // onPush 가 _region 자신을 region 으로 넘기므로, 옮김 대입으로 옛 버퍼가 풀리기 전에 요청부터 채운다
        LiveOpsStateRequest request;
        request._region       = string( region );
        request._buildVersion = buildVersion;
        _region               = request._region;
        _buildVersion         = buildVersion;
        _bRequested           = SW_TRUE;
        return call<LiveOpsMethod::GetLiveState>( request, onReply );
    }

    bool LiveOpsClient::hasEventKind( string_view kind ) const
    {
        return VectorUtil::containsBy<&LiveEventState::_kind>( _listEvent, kind );
    }

    void LiveOpsClient::onPush( LiveOpsMethod::LiveState, const OnlineNoBody& body )
    {
        (void)body;
        if ( _bRequested == SW_FALSE )
            return;
        (void)requestLiveState( _region, _buildVersion, OnlineReplyDelegate<LiveOpsMethod::GetLiveState>{} ); // 알림에는 내용이 없으므로 이 계정의 대상에 맞는 이벤트를 다시 받는다
    }

    void LiveOpsClient::onCallSucceeded( LiveOpsMethod::GetLiveState, const LiveOpsStateRequest& request, const LiveOpsStateReply& reply )
    {
        (void)request;
        _listEvent = reply._listEvent;
        ++_revision;
    }
} // namespace sw

namespace sw
{
    SW_REGISTER_ONLINE_CLIENT( LiveOpsClient );
} // namespace sw
