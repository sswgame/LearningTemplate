/**
 * @file HubOnlineFlow.h
 * @brief Hub 의 온라인 흐름입니다. 세션(`OnlineSessionSubsystem`)으로 로그인 → 우편 목록 → 모두 받기 → 지갑 맞추기, 그리고 로그인 → 매칭 → 순위표를 잇는 게임 쪽 코드이자,
 *        게임이 온라인 키트를 어떻게 쓰는지 보여 주는 견본입니다.
 * @details 게임이 쓰는 것은 세션 하나와 키트 클라이언트의 `call<>` 뿐입니다. 연결 · 틱 · 키트 묶기는 세션이 맡습니다.
 *          우편 수령으로 바뀐 잔액은 서버가 잔액 변경 알림으로 보내 지갑(`EconomyClient`)이 스스로 맞는다 — 게임은 응답의 잔액을 옮기지 않습니다.
 *          매치 세션: 매치형 미니게임(`hub.minigames.xml` 의 `shooter3d_match`)의 매칭 창구(`IMinigameMatchmaking`)다. 입구가 열면 정의의 매칭 모드(`hub.matchmodes.xml`)에 줄을 서고, 배정 알림
 *          (`MatchAssignment`)을 받으면 배정된 게임 서버의 접속 티켓을 청해 허브 세션을 떠나 그 서버에 붙은 뒤 그 미니게임으로 들어간다. 혼자 하는 허브도 같다 — 판은 늘 매치 서버가 돈다.
 *          붙지 못하거나 판 도중 서버를 잃으면 허브로 돌아온다. 판이 끝나면 점수는 매치 서버가 정의의 순위표에 내고(`ILeaderboardScoreSink` — 클라이언트 제출은 그 보드가 거절한다),
 *          접속했던 허브로 새 티켓을 받아 돌아온다. 줄 · 배정 · 접속 허가(티켓 · 명단) · 점수는 서버가 판정한다 — 이 흐름은 요청하고 옮길 뿐이다.
 *          화면은 아직 없고 개발 명령(`hub.online.*`)과 감시 값(`Hub.Online*`)으로 시나리오가 끝단을 판정합니다(`automation/shooter_3d/shooter_3d_online_session.scenario.xml` · `shooter_3d_online_match.scenario.xml`).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Network/Session/NetSessionSubsystem.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountClient.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Leaderboard/Runtime/LeaderboardProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Mailbox/Runtime/MailboxProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchmakingProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchmakingTypes.h"
#include "Game/Framework/Kits/Feature/Online/Social/Runtime/FriendList.h"
#include "Game/Framework/Kits/Feature/Online/Trade/Runtime/TradeClient.h"
#include "Game/Framework/Runtime/Base/Minigame/IMinigameMatchmaking.h"
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolClient.h"
#include "Game/Samples/Hub/Moderation/HubSessionKickServer.h"
#include "Game/Samples/Hub/Online/HubGuildModel.h"

#include "Foundation/Network/NetAddress.h"
#include "Foundation/Network/NetConnectionState.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class EconomyShopPurchaseProvider;
    class GameInstance;
    class OfferCatalog;
    class OnlineSessionSubsystem;

    /** @brief 매치 세션 하나의 걸음입니다. 매치는 한 번에 하나다. */
    ENUM()
    enum class HubMatchState : uint8
    {
        None = 0,     ///< 매치가 없다
        Queued,       ///< 줄에 섰다 — 배정을 기다린다(허브에 그대로 있다)
        MatchTicket,  ///< 배정됐다 — 매치 서버의 접속 티켓을 기다린다
        MatchConnect, ///< 허브 세션을 떠났다 — 매치 서버에 붙기를 기다린다
        Playing,      ///< 매치 미니게임 안이다
        Leaving,      ///< 판이 끝났다 — 허브 씬이 서기를 기다린다
        HubLost,      ///< 허브 서버를 잃었다 — 씬의 처리기가 내려간 다음 프레임에 다시 붙거나 세션 전 자리로 돌아간다
        HubTicket,    ///< 허브 씬이 섰다 — 허브 서버의 접속 티켓을 기다린다
        RoomQueued,   ///< 방 설정을 바꿔 로비를 만들었다 — 로비 경기의 배정을 기다린다(허브에 그대로 있다)
    };

    /**
     * @class HubOnlineFlow
     * @brief 온라인 흐름 하나입니다. 게임이 멤버로 들고 게임 범위에 겁니다. 게임 스레드에서 씁니다.
     */
    class HubOnlineFlow final : public IMinigameMatchmaking
    {
    public:
        static constexpr const utf8* kResultDisconnected = "disconnected"; ///< 판 도중 서버를 잃고 나온 결과 이름

        HubOnlineFlow();
        ~HubOnlineFlow() override;

        /** @brief 계정 응답을 꺼내 실패를 알리고, 매칭 배정과 매치 세션의 걸음을 돌립니다. 게임이 프레임마다(틱 밖) 부릅니다. */
        void update( GameInstance& instance );

        // IMinigameMatchmaking
        [[nodiscard]] bool requestMatch( const MinigameDef& definition ) override;
        [[nodiscard]] bool isLocalPlayer( const GameObject& activator ) const override;

        // 허브 사람들 — 친구(소셜 키트)와 거래(거래 키트). 개발 명령은 `Dev/OnlineSocialWatches.cpp` 다.
        /** @brief 길드 창의 모델입니다(`HubOnlineKioskComponent` 의 `Guild` 창구가 씁니다). */
        HubGuildModel&       getGuildModel() { return _guildModel; }
        const HubGuildModel& getGuildModel() const { return _guildModel; }
        /** @brief 친구 목록 모델입니다 — 게임이 게임 범위에 걸어 친구 화면(`social.friendlist`)이 빌린다. 세션의 친구 클라이언트가 서면 `update` 가 붙인다. */
        FriendList&       getFriends() { return _friends; }
        const FriendList& getFriends() const { return _friends; }
        /** @brief 표시 이름 @p displayName 에게 친구를 신청합니다. 이름은 서버가 찾는다 — 없으면 거절(`getSocialRefusedCount`). */
        void requestFriend( OnlineSessionSubsystem& session, string_view displayName );
        /** @brief 받은 친구 신청을 모두 받습니다. */
        void requestAcceptFriends( OnlineSessionSubsystem& session );
        /** @brief 친구 신청 · 거래 요청이 거절된 수입니다. */
        int32 getSocialRefusedCount() const { return _peopleRefusedCount; }
        /** @brief 마지막으로 거절된 거래 요청의 결과입니다(업무 결과 또는 공통 범주). 거절된 적이 없으면 Ok 입니다. */
        const TradeServiceResult& getLastTradeRefusal() const { return _lastTradeRefusal; }
        /** @brief 정산된 거래 수입니다(서버 원장이 한 번에 옮겼다). */
        int32 getTradeSettledCount() const { return _tradeSettledCount; }
        // 허브 로비(매칭 키트) — 만들기 · 들어가기 · 내보내기(방장, 투표) · 나가기. 개발 명령은 `Dev/OnlineSocialWatches.cpp` 다.
        /** @brief 매칭 모드 @p modeID 의 정원 @p maxMemberCount 로비를 만듭니다(모드 정원을 넘으면 서버가 거절한다). @p minigame 은 로비 경기가 배정되면 들어갈 매치형 미니게임입니다(비면 로비만). */
        void requestCreateLobby( OnlineSessionSubsystem& session, string_view modeID, int32 maxMemberCount, string_view minigame );
        /** @brief 모드 @p modeID 의 로비 목록에서 첫 로비에 들어갑니다. 목록이 비었으면 거절로 셉니다(`getLastLobbyResult`). @p minigame 은 만들기와 같습니다. */
        void requestJoinFirstLobby( OnlineSessionSubsystem& session, string_view modeID, string_view minigame );
        /** @brief 모드 @p modeID 의 로비 목록을 청합니다. 답은 `getOpenLobbies` 에 남습니다(방 목록 창구). */
        void requestLobbyList( OnlineSessionSubsystem& session, string_view modeID );
        /** @brief 로비 @p lobbyID 에 들어갑니다. @p minigame 은 만들기와 같습니다. */
        void requestJoinLobby( OnlineSessionSubsystem& session, uint64 lobbyID, string_view minigame );
        /** @brief 마지막으로 받은 로비 목록입니다. */
        const vector<LobbySnapshot>& getOpenLobbies() const { return _openLobbies; }
        /** @brief 지금 로비에서 준비를 알립니다. */
        void requestReadyLobby( OnlineSessionSubsystem& session );
        /** @brief 지금 로비를 시작합니다(방장). 배정은 멤버마다 알림으로 옵니다. */
        void requestStartLobby( OnlineSessionSubsystem& session );
        /** @brief 지금 로비의 멤버 @p memberIndex(0 이 방장)를 내보냅니다. @p bVote 면 투표 추방의 한 표입니다. 그 번호의 멤버가 없으면 false 입니다. */
        [[nodiscard]] bool requestKickMember( OnlineSessionSubsystem& session, int32 memberIndex, KickReason reason, bool bVote );
        void               requestLeaveLobby( OnlineSessionSubsystem& session );
        /** @brief 지금 든 로비입니다. 멤버가 비어 있으면 로비에 없습니다. */
        const LobbySnapshot& getLobby() const { return _lobby; }
        /** @brief 마지막으로 로비에서 빠지며 받은 사유입니다. 내보내진 것이 아니면 None 입니다. */
        KickReason getLobbyRemovedReason() const { return _lobbyRemovedReason; }
        /** @brief 마지막 로비 요청의 결과입니다(업무 결과 또는 공통 범주). */
        const MatchmakingServiceResult& getLastLobbyResult() const { return _lastLobbyResult; }

        /** @brief 마지막 줄 서기의 결과입니다(업무 결과 또는 공통 범주). */
        const MatchmakingServiceResult& getLastQueueResult() const { return _lastQueueResult; }

        // 제재 — 조회 · 이의 신청(계정 키트). 정지로 로그인을 거절당한 연결에서도 보낸다. 개발 명령은 `Dev/HubOnlineDevCommands.cpp` 다.
        void requestSanctions( OnlineSessionSubsystem& session );
        void requestSubmitAppeal( OnlineSessionSubsystem& session, ServiceSanctionType type, string_view text );
        /** @brief 마지막 계정 요청(로그인 · 재접속 · 이의 신청 …)의 결과입니다. */
        const LoginServiceResult& getLastAccountResult() const { return _lastAccountResult; }
        /** @brief 마지막으로 답을 받은 계정 요청의 종류입니다. */
        AccountMethodID getLastAccountMethod() const { return _lastAccountMethod; }
        /** @brief 마지막으로 세션에서 밀려난 까닭입니다(다른 곳에서 로그인 · 운영 조치 …). 밀려난 적이 없으면 None 입니다. */
        LoginRevokeReason getRevokeReason() const { return _revokeReason; }
        /** @brief 마지막으로 받은 걸린 제재입니다. */
        const vector<AccountSanctionView>& getSanctions() const { return _sanctions; }

        // 게임 서버 세션의 추방 — 투표(방장이면 바로). 명단과 내보낸 사유는 씬을 떠난 뒤에도 남는다. 개발 명령은 `Dev/HubOnlineDevCommands.cpp` 다.
        /** @brief 세션 명단(자기를 뺀 멤버, 계정 번호 차례)의 @p memberIndex 번째를 내보내 달라고 청합니다. 그런 멤버가 없으면 false 입니다. */
        [[nodiscard]] bool requestSessionKick( int32 memberIndex, KickReason reason );
        /** @brief 세션 명단과 마지막으로 내보내진 사유입니다. */
        const HubSessionKickClient& getSessionKick() const { return _sessionKick; }

        void requestMailList( OnlineSessionSubsystem& session );
        void requestClaimAll( OnlineSessionSubsystem& session );
        /** @brief 표시 이름 @p recipientName 의 계정에 소프트 재화 @p amount 를 소포로 보냅니다. 요금 · 도착 · 분실은 서버가 정한다. */
        void requestSendParcel( OnlineSessionSubsystem& session, string_view recipientName, int64 amount, bool bCashOnDelivery );
        /** @brief 첫 우편 목록의 첫 소포를 받습니다(모두 받기가 건너뛰는 착불 소포는 이 길이다). 소포가 없으면 거절로 센다. */
        void requestClaimParcel( OnlineSessionSubsystem& session );
        /** @brief 첫 우편 목록의 첫 소포를 보낸 계정에 돌려보냅니다. 소포가 없으면 거절로 센다. */
        void requestReturnParcel( OnlineSessionSubsystem& session );
        /** @brief 우편 @p mailKey 의 소포를 받습니다(화면은 보이는 줄의 키를 넘깁니다). 소유 · 요금 · 도착은 서버가 판정합니다. */
        void requestClaimParcel( OnlineSessionSubsystem& session, const string& mailKey, MailboxMailType type );
        /** @brief 우편 @p mailKey 의 소포를 보낸 계정에 돌려보냅니다. */
        void requestReturnParcel( OnlineSessionSubsystem& session, const string& mailKey, MailboxMailType type );
        /** @brief 우편 · 소포 · 창고 요청의 답을 받을 때마다 커지는 수입니다. 화면이 다시 그릴지 판단합니다. */
        uint64 computeReplyRevision() const;
        int32  getParcelSentCount() const { return _parcelSentCount; }
        int32  getParcelClaimedCount() const { return _parcelClaimedCount; }
        int32  getParcelReturnedCount() const { return _parcelReturnedCount; }
        /** @brief 서버가 거절했거나 대상 소포가 없던 소포 요청 수입니다. */
        int32 getParcelRefusedCount() const { return _parcelRefusedCount; }
        /** @brief 계정 공유 창고를 읽습니다. 창고 · 칸 수는 경제 클라이언트가 든다. */
        void requestStash( OnlineSessionSubsystem& session );
        /** @brief 소프트 재화 @p amount 를 창고에 넣거나(@p bDeposit) 뺍니다. 칸 · 잔액은 서버가 판정한다. */
        void requestStashMove( OnlineSessionSubsystem& session, int64 amount, bool bDeposit );
        /** @brief 창고 칸을 늘립니다. 값은 서버 설정이 정한다. */
        void requestStashExpand( OnlineSessionSubsystem& session );
        /** @brief 서버가 적용한 창고 요청 수입니다. */
        int32 getStashDoneCount() const { return _stashDoneCount; }
        /** @brief 서버가 거절한 창고 요청 수입니다. */
        int32 getStashRefusedCount() const { return _stashRefusedCount; }
        /** @brief 허브 서버 @p address 에 접속 티켓(gamesettings `onlineHubServerID`)으로 붙습니다 — 티켓을 청하고 답이 오면 세션을 엽니다. 허브 이름이 없거나 매치 중이면 알리고 false 입니다. */
        [[nodiscard]] bool requestJoinHub( OnlineSessionSubsystem& session, const NetAddress& address );
        /** @brief gamesettings 의 온라인 칸 @p value(이름 @p pField)가 비었으면 오류(`Hub.OnlineSettingMissing`)를 남기고 false 입니다 — 빈 id 로 요청을 내지 않는다. */
        [[nodiscard]] static bool validateSetting( string_view value, const utf8* pField );
        /** @brief 처치 수를 순위표(gamesettings `onlineLeaderboard`)에 클라이언트로서 냅니다 — 그 보드는 서버 제출만 받아 거절된다(거절을 보는 개발 명령이 부른다). */
        void requestSubmitKills( OnlineSessionSubsystem& session, int64 kills );
        /** @brief 보드 @p boardID(비면 gamesettings `onlineLeaderboard`)의 상위 줄을 받습니다. */
        void requestTopKills( OnlineSessionSubsystem& session, string_view boardID );
        /** @brief 열린 기간 이벤트를 받습니다(로그인 뒤 — 출시 비율이 계정을 본다). 목록은 세션의 라이브 운영 클라이언트가 든다. */
        static void requestLiveEvents( OnlineSessionSubsystem& session );
        /** @brief 서비스 공지와 점검 창을 받습니다(로그인 전에도 된다). 상태는 세션의 서버 디렉터리 클라이언트가 든다. */
        static void requestServiceStatus( OnlineSessionSubsystem& session );
        /** @brief 프로세스 안 서버의 저장소에 넣은 금화 우편이 끝났을 때 부릅니다. 넣기는 서버 개발 코드(`Server/Dev/OnlineSelfMailDevCommands.cpp`)의 명령이라 클라이언트 · 배포 구성에는 없습니다. */
        void  recordSelfMailSent() { ++_selfMailSentCount; }
        int32 getSelfMailSentCount() const { return _selfMailSentCount; }
        /**
         * @brief 상점 화면(`ShopScreen`)에 꽂을 온라인 구매 공급자입니다. 처음 부를 때 세션의 경제 클라이언트와 상품 카탈로그(gamesettings `onlineOfferCatalog`)로 세운다. 적지 않았거나 카탈로그를 읽지 못하면 nullptr 입니다.
         * @details 공급자는 이 흐름(게임 범위)이 든다 — 화면은 빌려 쓰고, 게임이 내려가면 늦게 온 답은 공급자의 약한 참조가 버린다.
         */
        EconomyShopPurchaseProvider* findShopProvider( OnlineSessionSubsystem& session );
        /** @brief 받은 배정의 경기 id 입니다. 아직 없으면 0 입니다. */
        uint64 getMatchID() const { return _assignment._matchID; }
        /** @brief 매치 세션의 걸음입니다. */
        HubMatchState getMatchState() const { return _matchState; }
        /** @brief 마지막으로 받은 순위표 상위 목록입니다. */
        const vector<LeaderboardEntry>& getTopKills() const { return _topKills; }
        /** @brief 서버가 적용했다고 답한 점수 제출 수입니다. */
        int32 getSubmittedScoreCount() const { return _submittedScoreCount; }
        /** @brief 순위표가 클라이언트 제출이라 거절한 수입니다. */
        int32 getRefusedScoreCount() const { return _refusedScoreCount; }

        /**
         * @brief 잃은 허브에 다시 붙을지입니다 — 시간 초과 · 줄 넘침(회선 · 서버가 죽음, 앱이 멈춘 동안 밀림)과 서버 재시작이면 붙고, 점검 · 운영자 종료 · 추방이면 붙지 않습니다.
         * @details 까닭 없이 서버가 닫은 것(`Remote`)은 추방이나 같은 계정의 다른 접속일 수 있다 — 저절로 다시 붙으면 두 쪽이 서로 밀어낸다.
         */
        static bool shouldReconnectHub( NetDisconnectReason reason, const optional<NetShutdownNotification>& notification );

    private:
        void onMailList( const OnlineResult<MailboxListReply>& result );
        void onClaimAll( const OnlineResult<MailboxClaimReply>& result );
        void onParcelSent( const OnlineResult<MailboxParcelReply>& result );
        void onParcelClaimed( const OnlineResult<MailboxClaimReply>& result );
        void onParcelReturned( const OnlineResult<MailboxResultReply>& result );
        void onStashReply( const OnlineResult<EconomyStashReply>& result );
        /** @brief 새 우편 알림이 왔으면 첫 목록을 다시 읽습니다. 처음 부를 때 알림 표를 받습니다. */
        void updateMail( OnlineSessionSubsystem& session );
        /** @brief 첫 우편 목록의 받지 않은 첫 소포입니다. 없으면 거절로 세고 nullptr 입니다. */
        const MailView* findCachedParcel( OnlineSessionSubsystem& session );
        void            onScoreSubmitted( const OnlineResult<LeaderboardSubmitReply>& result );
        void            onTopKills( const OnlineResult<LeaderboardEntriesReply>& result );
        void            onFriendRequested( const OnlineResult<SocialLinkReply>& result );
        void            onFriendAnswered( const OnlineResult<SocialLinkReply>& result );
        void            onLinksToAccept( const OnlineResult<SocialLinksReply>& result );
        /** @brief 친구 알림을 모델에 반영하고 거래의 답 · 알림을 꺼냅니다. */
        void updatePeople( OnlineSessionSubsystem& session );
        void onLobbyReply( const OnlineResult<MatchmakingLobbyReply>& result );
        void onLobbyList( const OnlineResult<MatchmakingLobbyListReply>& result );
        void onOpenLobbies( const OnlineResult<MatchmakingLobbyListReply>& result );
        /** @brief 로비 알림을 꺼냅니다. 처음 부를 때 알림 표를 받습니다. */
        void pollLobby( OnlineSessionSubsystem& session );
        /** @brief 서버가 보낸 로비 스냅샷(응답 · 알림)을 반영합니다. 내 계정이 빠졌으면 로비를 비우고 사유를 적습니다. */
        void applyLobby( const LobbySnapshot& lobby );
        void onQueueJoined( const OnlineResult<MatchmakingTicketReply>& result );
        /** @brief 지금 허브를 떠나 매치 @p minigame 에 갈 수 있는지입니다. 갈 수 없으면 까닭을 남기고 false 입니다. */
        [[nodiscard]] bool canLeaveForMatch( OnlineSessionSubsystem& session, string_view minigame ) const;
        /** @brief 방 설정을 바꾼 판의 걸음입니다 — 로비 만들기 → 시작(방장의 준비는 서버가 보지 않는다). 배정은 대기열과 같은 알림(`pollMatches`)으로 온다. */
        void onRoomLobbyCreated( const OnlineResult<MatchmakingLobbyReply>& result );
        void onRoomLobbyStarted( const OnlineResult<MatchmakingLobbyReply>& result );
        /** @brief 방을 만들거나 시작하지 못했습니다 — 알리고 방 대기를 끝냅니다. */
        void failRoomMatch( const OnlineResult<MatchmakingLobbyReply>& result );
        /** @brief 계정이 바뀌면 앞 계정의 로비 · 제재 · 대기를 버립니다(키트 클라이언트의 `onClientAccountChanged` 와 같은 때). */
        void clearAccountState();
        /** @brief 매칭 클라이언트의 배정 알림을 꺼냅니다. 처음 부를 때 알림 표를 받습니다. */
        void pollMatches( OnlineSessionSubsystem& session );
        /** @brief 배정된 매치로 옮기기 시작합니다 — 지금 허브를 적어 두고 매치 서버의 티켓을 청합니다. */
        void startMatch( OnlineSessionSubsystem& session );
        /** @brief 매치 서버에 붙었는지 봅니다 — 붙었으면 미니게임으로 들어가고, 붙지 못했으면 허브로 돌아갑니다. */
        void updateMatchConnect( OnlineSessionSubsystem& session );
        /** @brief 티켓이 왔습니다 — 씬의 링크를 떼고 티켓을 맡겨 둡니다(다음 `update` 가 연다). */
        void onGameTicket( const NetGameTicket& ticket );
        /** @brief 맡겨 둔 티켓으로 기다리던 세션(매치 · 허브)을 엽니다. */
        void openTicketSession( OnlineSessionSubsystem& session );
        /** @brief 티켓을 받지 못했습니다 — 매치 전이면 허브에 남고, 돌아오는 길이면 서버의 허브를 떠납니다. */
        void onGameTicketRefused();
        /** @brief 매치 미니게임에서 나왔는지 보고(판 도중 서버를 잃으면 나오게 하고) 허브 세션으로 돌아갑니다. */
        void updateMatchExit( OnlineSessionSubsystem& session );
        /** @brief 허브 서버를 잃었는지(거절당했는지) 봅니다 — 다시 붙거나(`shouldReconnectHub`) 세션 전 자리로 돌아갑니다(`GameInstance::leaveServerWorld`). */
        void updateHubLoss( OnlineSessionSubsystem& session, GameInstance& instance );
        /** @brief 떠나온 허브에 다시 붙을 수 있는지입니다 — 한도(`onlineHubReconnect`)가 있고, 티켓으로 붙었던 허브는 로그인과 허브 서버 이름이 있어야 새 티켓을 청한다. */
        [[nodiscard]] bool canReturnToHub( OnlineSessionSubsystem& session ) const;
        /** @brief 서버의 허브를 떠나기 시작합니다 — 링크를 먼저 떼고, 씬의 처리기가 내려간 다음 `update` 가 세션을 닫고 세션 전 자리로 보낸다. */
        void leaveHub();
        /** @brief 떠나온 허브에 다시 붙습니다(티켓으로 붙었던 허브면 새 티켓을 청한다). 떠나온 허브가 없으면 매치를 끝낸다. */
        void reconnectHub( OnlineSessionSubsystem& session );
        /** @brief 매치를 잊습니다(줄 · 배정 · 떠나온 허브). */
        void clearMatch();

    private:
        vector<AccountClientReply>              _replyScratchList;
        vector<AccountRevokedPush>              _revokedScratchList;
        vector<MatchAssignment>                 _assignmentScratchList;
        vector<LeaderboardEntry>                _topKills;
        vector<AccountSanctionView>             _sanctions;
        HubSessionKickClient                    _sessionKick; ///< 게임 서버 세션의 명단 · 내보낸 사유
        LoginServiceResult                      _lastAccountResult;
        shared_ptr<const OfferCatalog>          _offers;       ///< 상점 상품(처음 상점을 열 때 읽는다)
        unique_ptr<EconomyShopPurchaseProvider> _shopProvider; ///< 상점 화면의 온라인 공급자(`findShopProvider`)
        FriendList                              _friends;      ///< 친구 목록 모델(`update` 가 친구 클라이언트에 붙인다)
        HubGuildModel                           _guildModel;   ///< 길드 창의 모델
        vector<TradeClientReply>                _tradeReplyScratchList;
        vector<TradeClientUpdate>               _tradeUpdateScratchList;
        vector<MailboxNewMail>                  _newMailScratchList;
        ConsumerToken                           _mailToken;  ///< 우편 클라이언트의 새 우편 알림 표
        ConsumerToken                           _matchToken; ///< 매칭 클라이언트의 알림 표(세션의 클라이언트가 먼저 사라지면 게이트가 표를 놓는다)
        vector<LobbySnapshot>                   _lobbyScratchList;
        ConsumerToken                           _lobbyToken;    ///< 매칭 클라이언트의 로비 알림 표
        LobbySnapshot                           _lobby;         ///< 지금 든 로비(멤버가 비어 있으면 없다)
        vector<LobbySnapshot>                   _openLobbies;   ///< 마지막으로 받은 로비 목록
        uint64                                  _lobbyRevision; ///< 로비 · 로비 목록이 바뀔 때마다 커진다
        MatchmakingServiceResult                _lastLobbyResult;
        MatchmakingServiceResult                _lastQueueResult;
        KickReason                              _lobbyRemovedReason;
        MatchAssignment                         _assignment;          ///< 받은 배정(`_matchID` 가 0 이면 없다)
        optional<NetGameTicket>                 _pendingTicket;       ///< 받은 접속 티켓 — 앞 세션의 처리기가 내려간 다음 프레임에 연다
        hashed_string                           _matchMinigame;       ///< 줄에 선 매치형 미니게임
        hashed_string                           _lobbyMinigame;       ///< 만들거나 들어간 로비의 매치형 미니게임(로비 경기 배정이 오면 여기로 간다)
        NetAddress                              _hubAddress;          ///< 매치로 옮기며 떠나온 허브 서버(혼자 하는 허브면 빈 주소)
        MonotonicNanoseconds                    _reconnectDeadline;   ///< 허브에 다시 붙기를 그만둘 시각(엔진 시계). 다시 붙는 중이 아니면 기준점(틱 0)
        uint64                                  _shownFriendRevision; ///< 로그에 남긴 친구 목록의 판
        uint64                                  _queueTicketID;       ///< 기다리는 줄의 티켓(0 이면 응답 전이거나 줄에 없다)
        uint32                                  _accountRevision;     ///< 마지막으로 본 `AccountClient::getAccountRevision`
        int32                                   _submittedScoreCount;
        int32                                   _refusedScoreCount;
        int32                                   _peopleRefusedCount;
        int32                                   _tradeSettledCount;
        int32                                   _selfMailSentCount;
        int32                                   _parcelSentCount;
        int32                                   _parcelClaimedCount;
        int32                                   _parcelReturnedCount;
        int32                                   _parcelRefusedCount;
        int32                                   _stashDoneCount;
        int32                                   _stashRefusedCount;
        int32                                   _mailListCount; ///< 받은 우편 목록 답 수
        HubMatchState                           _matchState;
        AccountMethodID                         _lastAccountMethod;
        LoginRevokeReason                       _revokeReason;
        TradeServiceResult                      _lastTradeRefusal;
        uint8                                   _bHubTicket    : 1; ///< 떠나온 허브에 접속 티켓으로 붙어 있었다
        uint8                                   _bReconnectHub : 1; ///< 잃은 허브에 다시 붙는다(`HubLost`)
        uint8                                   _bFriendsBound : 1; ///< `_friends` 가 친구 클라이언트에 붙었다
    };
} // namespace sw
