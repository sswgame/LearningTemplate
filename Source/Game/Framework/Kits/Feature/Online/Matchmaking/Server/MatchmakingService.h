/**
 * @file MatchmakingService.h
 * @brief 매칭 서비스의 스트림 바인딩입니다. 프로토콜 표(`OnlineProtocolService`, 영역 `kMatchmaking`)로 섭니다.
 * @details 파티와 로비 요청은 `PartyLobbyLogic` 에, 대기열 요청은 `MatchQueueLogic` 에 호출 번호를 요청 태그로 삼아 맡긴다.
 *          완료는 응답(본문의 첫 값이 결과)으로, 알림은 멤버에게 보낸다. 이 프로세스에 접속하지 않은 멤버에게는 접속 상태 관리자(`AccountPresence`)로 넘긴다.
 *          - 서비스 틱은 대기열 틱과 게임 서버 에이전트 틱을 부른 뒤, 완료, 알림, 로비 시작(배정으로 이어짐), 깨진 파티 티켓(대기열에서 뺌), 버스 주제 변경(구독으로 이어짐)을 처리한다.
 *          - 버스 구독은 첫 서비스 틱부터 하며 이때는 호스트가 버스를 받은 뒤이다. 계정이 떠나면 대기열에서는 바로 빼고, 파티와 이 서버가 들여보낸 로비에서는
 *            재접속 유예(`setReconnectGrace`, 기본 60초)가 지난 뒤에 뺀다. 유예 안에 이 서버로 돌아오면 취소하고, 시한에 접속 상태로 물어 다른 서버에 붙어 있으면 남긴다.
 *            다른 서버로 돌아온 계정이 그 서버에서 떠나면 그 서버는 이 서버가 들여보낸 로비를 모르므로 로비 기록의 시한(2시간)까지 남는다.
 *          - 채팅 키트가 있으면(`setGroupChannels`) 파티 알림을 받는 이 서버의 계정을 파티 채널에 넣고 뺀다. 접속하면 파티를 찾아 다시 넣는다.
 *            다른 서버에 있는 멤버가 내보내지면 그 서버의 채널에는 다음 접속까지 남는다(중계된 알림은 그 서버의 바인딩을 거치지 않는다).
 *          - 호스트에 등록하는 일은 호출하는 쪽이 한다(`host.registerServerService( &server )`, 호스트 `initialize` 전에).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchmakingProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchQueueLogic.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/PartyLobbyLogic.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/AccountPresenceTracker.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProtocolService.h"
#include "Game/Framework/Runtime/Online/Service/Server/OnlineServiceHost.h"

namespace sw
{

    class AccountPresence;
    class IGroupChannelMembership;
    class MatchServerRoster;
    class MetricRegistry;

    /**
     * @class MatchmakingService
     * @brief 매칭 바인딩입니다. 호스트 `tick` 스레드에서 씁니다.
     */
    class SW_KIT_SERVER_API MatchmakingService final : public OnlineProtocolService<MatchmakingService, MatchmakingProtocol>
    {
    public:
        MatchmakingService();

        /** @brief 넘긴 객체는 빌려 씁니다. @p pAgent 는 게임 서버일 때만, @p pPresence 는 서버가 여러 대일 때만 넘기고 없으면 nullptr 입니다. */
        void initialize( PartyLobbyLogic* pPartyLobby, MatchQueueLogic* pQueue, MatchServerRoster* pAgent, AccountPresence* pPresence, MetricRegistry& metricRegistry );
        /** @brief 버스 구독을 해제하고 유예 중인 계정을 파티와 로비에서 뺍니다. 로직은 호출하는 쪽이 종료합니다. */
        void shutdown();
        /** @brief 떠난 계정을 파티와 로비에 남겨 둘 시간입니다. 0 이면 바로 뺍니다. */
        void setReconnectGrace( Duration grace ) { _reconnectGrace = grace; }
        /** @brief 파티 채널 멤버 창입니다(채팅 키트, 빌려 쓴다). 없으면 파티 채널을 쓰지 않습니다. */
        void setGroupChannels( IGroupChannelMembership* pGroupChannels ) { _pGroupChannels = pGroupChannels; }

        // 프로토콜 표의 메서드 - 결과는 호출 번호로 두 로직의 `takeCompletions` 에서 받는다.
        void handleCall( OnlineServerCall<MatchmakingMethod::PartyCreate> call, const OnlineCallContext& context, const OnlineNoBody& request );
        void handleCall( OnlineServerCall<MatchmakingMethod::PartyInvite> call, const OnlineCallContext& context, const MatchmakingIDRequest& request );
        void handleCall( OnlineServerCall<MatchmakingMethod::PartyAccept> call, const OnlineCallContext& context, const MatchmakingIDRequest& request );
        void handleCall( OnlineServerCall<MatchmakingMethod::PartyLeave> call, const OnlineCallContext& context, const OnlineNoBody& request );
        void handleCall( OnlineServerCall<MatchmakingMethod::PartyKick> call, const OnlineCallContext& context, const MatchmakingIDRequest& request );
        void handleCall( OnlineServerCall<MatchmakingMethod::LobbyCreate> call, const OnlineCallContext& context, const LobbySnapshot& request );
        void handleCall( OnlineServerCall<MatchmakingMethod::LobbyList> call, const OnlineCallContext& context, const MatchmakingModeRequest& request );
        void handleCall( OnlineServerCall<MatchmakingMethod::LobbyJoin> call, const OnlineCallContext& context, const MatchmakingIDRequest& request );
        void handleCall( OnlineServerCall<MatchmakingMethod::LobbyLeave> call, const OnlineCallContext& context, const MatchmakingIDRequest& request );
        void handleCall( OnlineServerCall<MatchmakingMethod::LobbyReady> call, const OnlineCallContext& context, const MatchmakingReadyRequest& request );
        void handleCall( OnlineServerCall<MatchmakingMethod::LobbyStart> call, const OnlineCallContext& context, const MatchmakingIDRequest& request );
        void handleCall( OnlineServerCall<MatchmakingMethod::LobbyKick> call, const OnlineCallContext& context, const MatchmakingKickRequest& request );
        void handleCall( OnlineServerCall<MatchmakingMethod::LobbyVoteKick> call, const OnlineCallContext& context, const MatchmakingKickRequest& request );
        void handleCall( OnlineServerCall<MatchmakingMethod::QueueJoin> call, const OnlineCallContext& context, const MatchmakingModeRequest& request );
        void handleCall( OnlineServerCall<MatchmakingMethod::QueueLeave> call, const OnlineCallContext& context, const OnlineNoBody& request );

        // IOnlineServerService
        void onServiceTick( OnlineServiceHost& host, UnixMilliseconds now ) override;
        void onHostShutdown( OnlineServiceHost& host ) override;
        void onAccountJoined( OnlineServiceHost& host, AccountID accountID ) override;
        void onAccountLeft( OnlineServiceHost& host, AccountID accountID ) override;
        void onServerBusMessage( OnlineServiceHost& host, const ServerBus& bus, const ServerBusMessage& message ) override;

        // 완료에서 응답으로 — 응답 타입은 호출의 메서드가 고른다(`OnlineProtocolService::completeByMethod`)
        void fillReply( MatchmakingPartyReply& reply, PartyLobbyCompletion& completion );
        void fillReply( MatchmakingLobbyReply& reply, PartyLobbyCompletion& completion );
        void fillReply( MatchmakingLobbyListReply& reply, PartyLobbyCompletion& completion );
        void fillReply( MatchmakingTicketReply& reply, MatchQueueCompletion& completion );

    private:
        void attachHost( OnlineServiceHost& host );
        /** @brief 유예가 끝난 계정을 접속 상태로 묻거나(서버 여러 대) 바로 뺍니다. */
        void expireGrace( UnixMilliseconds now );
        /** @brief 떠난 계정의 유예 끝을 적습니다. 가장 이른 끝(`_nextGraceEnd`)도 함께 앞당긴다. */
        void setGraceEnd( AccountID accountID, UnixMilliseconds graceEnd );
        /** @brief 유예가 끝난 계정 @p accountID 를 찾은 답입니다. 어느 서버에도 돌아오지 않았으면 파티 · 로비에서 뺀다. 서비스가 내려가 취소되면 유예를 지금 끝낸다. */
        void handleGracePresenceResult( AccountID accountID, const AccountPresenceResult& result, PendingRequestEndReason end );
        void onPartyFound( uint64 lookupTag, MatchmakingServiceResult result, const PartySnapshot& party );
        /** @brief 매칭 제한 확인을 기다리는 로비 만들기 · 들어가기입니다. */
        struct LobbyEntry
        {
            LobbySnapshot    _lobby{};      ///< 만들기의 요청이다
            uint64           _lobbyID{ 0 }; ///< 들어가기의 대상이다. 0 이면 만들기다
            AccountID        _accountID{ kInvalidAccountID };
            UnixMilliseconds _now{};
        };
        void requestLobbyEntry( uint64 callID, LobbyEntry entry );
        void onLobbyEntryBanRead( uint64 callID, MatchmakingServiceResult result );
        /** @brief 이 서버 계정 @p recipientID 가 받은 파티 스냅숏으로 파티 채널 멤버를 맞춥니다. 멤버가 비었으면 빠진 것이다. */
        void syncPartyChannel( AccountID recipientID, const PartySnapshot& party );
        /**
         * @brief 알림 @p pushName 을 한 번 인코딩해 받는 계정마다 이 서버면 B 로 보내고, 없으면 다른 서버로 중계합니다(`AccountPresence::sendRemotePushFrom`). 정의는 `.cpp` 에만 있습니다.
         * @details @p senderID 는 알림을 낳은 계정(파티 초대한 사람)이고 받는 계정이 막았으면 받는 서버가 거른다(`OnlineServiceHost::sendPushFrom`). 시스템 알림은 `kInvalidAccountID` 입니다.
         */
        template <typename TBody>
        void push( OnlineServiceHost& host, AccountID senderID, span<const AccountID> listRecipientID, MatchmakingPushID pushName, const TBody& message );

    private:
        vector<PartyLobbyCompletion>               _listPartyCompletionScratch;
        vector<PartyLobbyNotification>             _listPartyNotificationScratch;
        vector<LobbySnapshot>                      _listLobbyStartScratch; ///< 시작한 로비(`PartyLobbyLogic::pollLobbyStarts`)
        vector<uint64>                             _listBrokenTicketScratch;
        vector<MatchQueueCompletion>               _listQueueCompletionScratch;
        vector<MatchQueueNotification>             _listQueueNotificationScratch;
        vector<ServerBusTopicChange>               _listTopicChangeScratch;
        unordered_map<string, Subscription>        _mapTopicSubscription; ///< 버스 주제 → 그 구독(배정 주제와 큐가 고른 주제). 서버가 한 대면 비어 있다
        PartyLobbyLogic*                           _pPartyLobby;
        MatchQueueLogic*                           _pQueue;
        MatchServerRoster*                         _pAgent;
        unordered_map<uint64, LobbyEntry>          _mapCallToLobbyEntry;  ///< 호출 번호 → 제한 확인을 기다리는 로비 요청
        unordered_map<AccountID, UnixMilliseconds> _mapAccountToGraceEnd; ///< 떠났지만 파티와 로비에 남겨 둔 계정과 유예 끝 시각이다. `setGraceEnd` 로만 적는다
        UnixMilliseconds                           _nextGraceEnd;         ///< 유예 끝 가운데 가장 이른 것이거나 그보다 앞이다. 그 전의 틱은 남겨 둔 계정을 훑지 않는다
        AccountPresenceTracker                     _presenceFinds;        ///< 유예가 끝나 접속 상태를 묻는 계정 · 다른 서버로의 중계(서버 여러 대일 때만 묶인다)
        IGroupChannelMembership*                   _pGroupChannels;
        UnixMilliseconds                           _now;
        Duration                                   _reconnectGrace;
    };
} // namespace sw
