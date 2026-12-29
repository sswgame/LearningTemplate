/**
 * @file MatchmakingClient.h
 * @brief 매칭 클라이언트입니다. 요청은 `call<MatchmakingQueueJoinMethod>( request, onReply )` 이고, 이 클래스는 알림(파티, 초대, 로비, 매칭 결과)을 모아 둡니다.
 * @details - 요청 · 응답 규칙은 `OnlineProtocolClient` 에 있다. 응답은 메서드마다 따로이고 업무 결과는 `_reply._result`(도메인 값만), 전송 오류와 공통 범주는 `_errorCode` 로 온다.
 *          - 매칭 결과가 `Found` 이면 게임은 계정 클라이언트로 그 서버(`_serverID`, 16진)의 접속 티켓을 받아 `_address:_port` 에 UDP 로 접속한다.
 *          - 파티 · 로비의 지금 상태는 두지 않는다. 응답은 호출의 콜백이, 바뀜은 알림 버퍼가 받는다. 파티 알림의 멤버가 비었으면 파티가 없는 것이다.
 *
 *          언리얼 Online Services 의 비동기 호출과 완료 델리게이트와 같은 구조이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchmakingProtocol.h"
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolClient.h"

namespace sw
{
    /**
     * @class MatchmakingClient
     * @brief 연결 하나의 매칭 클라이언트입니다.
     */
    class SW_KIT_API MatchmakingClient final : public OnlineProtocolClient<MatchmakingClient, MatchmakingProtocol>
    {
    public:
        MatchmakingClient();

        /** @brief 파티 · 초대 · 로비 · 매칭 결과를 꺼내는 창구입니다. 버퍼마다 표가 따로이고, 한 버퍼는 클라이언트마다 한 곳만 받을 수 있습니다. */
        NotificationPoller<PartySnapshot>   makePartyPoller() { return NotificationPoller<PartySnapshot>{ _partyBuffer }; }
        NotificationPoller<PartyInvite>     makeInvitePoller() { return NotificationPoller<PartyInvite>{ _inviteBuffer }; }
        NotificationPoller<LobbySnapshot>   makeLobbyPoller() { return NotificationPoller<LobbySnapshot>{ _lobbyBuffer }; }
        NotificationPoller<MatchAssignment> makeMatchPoller() { return NotificationPoller<MatchAssignment>{ _matchBuffer }; }

        // OnlineProtocolClient 의 훅
        void onPush( NetMessageKey<MatchmakingPartyPush>, const PartySnapshot& body );
        void onPush( NetMessageKey<MatchmakingPartyInvitePush>, const PartyInvite& body );
        void onPush( NetMessageKey<MatchmakingLobbyPush>, const LobbySnapshot& body );
        void onPush( NetMessageKey<MatchmakingMatchPush>, const MatchAssignment& body );
        // OnlineClientService
        void onClientAccountChanged( OnlineServiceClient& /*client*/ ) override
        {
            _partyBuffer.clear();
            _inviteBuffer.clear();
            _lobbyBuffer.clear();
            _matchBuffer.clear();
        }

    private:
        // 넷 다 서버 푸시라 게임이 꺼내지 않으면 최근 것만 남긴다.
        NotificationBuffer<PartySnapshot>   _partyBuffer;
        NotificationBuffer<PartyInvite>     _inviteBuffer;
        NotificationBuffer<LobbySnapshot>   _lobbyBuffer;
        NotificationBuffer<MatchAssignment> _matchBuffer;
    };
} // namespace sw
