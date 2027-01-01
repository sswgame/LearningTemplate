/**
 * @file LiveOpsClient.h
 * @brief 라이브 운영 클라이언트입니다. 열린 이벤트를 받아 보관하고 변경 알림(`LiveOpsLiveStatePush`)이 오면 스스로 다시 받습니다. 기기 등록 · 해제는 `call<LiveOpsRegisterDeviceMethod>( request, onReply )` 입니다.
 * @details - 게임은 `hasEventType` 만 본다. 이벤트 종류를 해석하는 것은 게임이며 경험치 2배나 상점 할인이 예이다.
 *          - 요청 · 응답 규칙은 `OnlineProtocolClient` 에 있다. 기기 등록 · 해제의 응답은 본문이 없고, 전송 오류와 공통 오류는 `_errorCode` 에 있다.
 *
 *          PlayFab 의 타이틀 데이터와 Unity Remote Config 클라이언트처럼 "알림을 받으면 다시 받는" 방식이다. 사람마다 대상이 다르므로 알림에는 내용을 싣지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Runtime/LiveOpsProtocol.h"
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolClient.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class LiveOpsClient
     * @brief 연결 하나의 라이브 운영 클라이언트입니다.
     */
    REFLECT( DevReflect )
    class SW_KIT_API LiveOpsClient final : public OnlineProtocolClient<LiveOpsClient, LiveOpsProtocol>
    {
    public:
        REFLECT_BODY( DevReflect );

        LiveOpsClient();

        /** @brief 열린 이벤트를 받습니다. 로그인한 뒤에 부릅니다. 지역과 빌드 버전은 보관했다가 변경 알림이 올 때 다시 씁니다. @p onReply 는 첫 쪽의 답을 받고, 나머지 쪽은 스스로 청합니다. */
        uint64 requestLiveState( string_view region, uint32 buildVersion, const OnlineReplyDelegate<LiveOpsStateReply>& onReply );

        bool hasEventType( string_view type ) const;

        // OnlineProtocolClient 의 훅 - 이벤트 목록을 싣는 메서드만 캐시를 고친다
        using OnlineProtocolClient::onCallSucceeded;
        /** @brief 이벤트 응답을 끝 쪽까지 모아 한 번에 캐시를 바꿉니다. */
        void onCallSucceeded( NetMessageKey<LiveOpsGetLiveStateMethod>, const LiveOpsStateRequest& request, const LiveOpsStateReply& reply );
        void onPush( NetMessageKey<LiveOpsLiveStatePush>, const OnlineNoBody& body );
        // OnlineClientService
        void onClientAccountChanged( OnlineServiceClient& /*client*/ ) override
        {
            _listEvent.clear(); // 이벤트 대상이 계정마다 다르다
            _statePages = LiveOpsStateReply{};
            _bRequested = SW_FALSE;
            ++_revision;
        }

    private:
        /** @brief 둘째 쪽부터 실패하면 모으던 목록을 버립니다. 성공한 쪽은 `onCallSucceeded` 가 이미 모았습니다. */
        void onStatePageReplied( const OnlineResult<LiveOpsStateReply>& result );

    private:
        vector<LiveEventState> _listEvent;
        LiveOpsStateReply      _statePages; ///< 모으는 중인 목록. `_nextEventID` 가 비면 모으는 중이 아니다
        string                 _region;
        PROPERTY( NoSave )
        uint64 _revision; ///< 받을 때마다 올라가는 수입니다(테스트가 반사 칸으로 읽는다)
        uint32 _buildVersion;
        uint8  _bRequested; ///< 한 번이라도 받았다. 알림이 오면 다시 받는다
    };
} // namespace sw
