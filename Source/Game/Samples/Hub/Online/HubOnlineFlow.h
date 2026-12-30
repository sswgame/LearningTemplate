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
#include "Core/Memory/Memory.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountClient.h"
#include "Game/Framework/Kits/Feature/Online/Leaderboard/Runtime/LeaderboardProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchmakingTypes.h"
#include "Game/Framework/Kits/Feature/Online/Trade/Runtime/TradeTypes.h"
#include "Game/Framework/Runtime/Base/Minigame/IMinigameMatchmaking.h"
#include "Game/Framework/Runtime/Online/Moderation/SessionKickServer.h"
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolClient.h"

#include "Foundation/Network/NetConnectionState.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class EconomyShopPurchaseProvider;
    class FriendList;
    class GameInstance;
    class HubGuildModel;
    class OfferCatalog;
    class OnlineSessionSubsystem;
    class ServerList;
    struct NetAddress;

    enum class MailboxMailType : uint8;
    enum class NetShutdownReason : uint8;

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
    REFLECT( DevReflect )
    class HubOnlineFlow final : public IMinigameMatchmaking
    {
    public:
        REFLECT_BODY( DevReflect );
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
        HubGuildModel&       getGuildModel();
        const HubGuildModel& getGuildModel() const;
        /** @brief 친구 목록 모델입니다 — 게임이 게임 범위에 걸어 친구 화면(`social.friendlist`)이 빌린다. 세션의 친구 클라이언트가 서면 `update` 가 붙인다. */
        FriendList&       getFriends();
        const FriendList& getFriends() const;
        /** @brief 서버 목록 모델입니다 — 게임 범위에 걸어 서버 고르기 화면(`serverdirectory.browser`)이 빌린다. `update` 가 서버 디렉터리 클라이언트를 붙인다. */
        ServerList& getServerList();
        /** @brief 표시 이름 @p displayName 에게 친구를 신청합니다. 이름은 서버가 찾는다 — 없으면 거절(`getSocialRefusedCount`). */
        void requestFriend( OnlineSessionSubsystem& session, string_view displayName );
        /** @brief 받은 친구 신청을 모두 받습니다. */
        void requestAcceptFriends( OnlineSessionSubsystem& session );
        /** @brief 친구 신청 · 거래 요청이 거절된 수입니다. */
        int32 getSocialRefusedCount() const;
        /** @brief 마지막으로 거절된 거래 요청의 결과입니다(업무 결과 또는 공통 범주). 거절된 적이 없으면 Ok 입니다. */
        const TradeServiceResult& getLastTradeRefusal() const;
        /** @brief 정산된 거래 수입니다(서버 원장이 한 번에 옮겼다). */
        int32 getTradeSettledCount() const;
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
        const vector<LobbySnapshot>& getOpenLobbies() const;
        /** @brief 지금 로비에서 준비를 알립니다. */
        void requestReadyLobby( OnlineSessionSubsystem& session );
        /** @brief 지금 로비를 시작합니다(방장). 배정은 멤버마다 알림으로 옵니다. */
        void requestStartLobby( OnlineSessionSubsystem& session );
        /** @brief 지금 로비의 멤버 @p memberIndex(0 이 방장)를 내보냅니다. @p bVote 면 투표 추방의 한 표입니다. 그 번호의 멤버가 없으면 false 입니다. */
        [[nodiscard]] bool requestKickMember( OnlineSessionSubsystem& session, int32 memberIndex, KickReason reason, bool bVote );
        void               requestLeaveLobby( OnlineSessionSubsystem& session );
        /** @brief 지금 든 로비입니다. 멤버가 비어 있으면 로비에 없습니다. */
        const LobbySnapshot& getLobby() const;
        /** @brief 마지막으로 로비에서 빠지며 받은 사유입니다. 내보내진 것이 아니면 None 입니다. */
        KickReason getLobbyRemovedReason() const;
        /** @brief 마지막 로비 요청의 결과입니다(업무 결과 또는 공통 범주). */
        const MatchmakingServiceResult& getLastLobbyResult() const;

        /** @brief 마지막 줄 서기의 결과입니다(업무 결과 또는 공통 범주). */
        const MatchmakingServiceResult& getLastQueueResult() const;

        // 계정 요청의 답(`update` 가 꺼낸다). 요청은 계정 클라이언트로 바로 낸다(`Dev/HubOnlineDevCommands.cpp`).
        /** @brief 마지막 계정 요청(로그인 · 재접속 · 이의 신청 …)의 결과입니다. */
        const LoginServiceResult& getLastAccountResult() const { return _lastAccountResult; }
        /** @brief 마지막으로 답을 받은 계정 요청의 종류입니다. */
        string_view getLastAccountMethodName() const { return AccountProtocol::Table::findMethodName( _lastAccountMethod ); }
        /** @brief 마지막으로 세션에서 밀려난 까닭입니다(다른 곳에서 로그인 · 운영 조치 …). 밀려난 적이 없으면 None 입니다. */
        LoginRevokeReason getRevokeReason() const { return _revokeReason; }
        /** @brief 마지막으로 받은 걸린 제재입니다. */
        const vector<AccountSanctionView>& getSanctions() const { return _listSanction; }

        // 게임 서버 세션의 추방 — 투표(방장이면 바로). 명단과 내보낸 사유는 씬을 떠난 뒤에도 남는다. 개발 명령은 `Dev/HubOnlineDevCommands.cpp` 다.
        /** @brief 세션 명단(자기를 뺀 멤버, 계정 번호 차례)의 @p memberIndex 번째를 내보내 달라고 청합니다. 그런 멤버가 없으면 false 입니다. */
        [[nodiscard]] bool requestSessionKick( int32 memberIndex, KickReason reason );
        /** @brief 세션 명단과 마지막으로 내보내진 사유입니다. */
        const SessionKickClient& getSessionKick() const { return _sessionKick; }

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
        int32  getParcelSentCount() const;
        int32  getParcelClaimedCount() const;
        int32  getParcelReturnedCount() const;
        /** @brief 서버가 거절했거나 대상 소포가 없던 소포 요청 수입니다. */
        int32 getParcelRefusedCount() const;
        /** @brief 계정 공유 창고를 읽습니다. 창고 · 칸 수는 경제 클라이언트가 든다. */
        void requestStash( OnlineSessionSubsystem& session );
        /** @brief 소프트 재화 @p amount 를 창고에 넣거나(@p bDeposit) 뺍니다. 칸 · 잔액은 서버가 판정한다. */
        void requestStashMove( OnlineSessionSubsystem& session, int64 amount, bool bDeposit );
        /** @brief 창고 칸을 늘립니다. 값은 서버 설정이 정한다. */
        void requestStashExpand( OnlineSessionSubsystem& session );
        /** @brief 서버가 적용한 창고 요청 수입니다. */
        int32 getStashDoneCount() const;
        /** @brief 서버가 거절한 창고 요청 수입니다. */
        int32 getStashRefusedCount() const;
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
        uint64 getMatchID() const;
        /** @brief 매치 세션의 걸음입니다. */
        HubMatchState getMatchState() const;
        /** @brief 마지막으로 받은 순위표 상위 목록입니다. */
        const vector<LeaderboardEntry>& getTopKills() const { return _listTopKill; }
        /** @brief 서버가 적용했다고 답한 점수 제출 수입니다. */
        int32 getSubmittedScoreCount() const { return _submittedScoreCount; }
        /** @brief 순위표가 클라이언트 제출이라 거절한 수입니다. */
        int32 getRefusedScoreCount() const { return _refusedScoreCount; }

    private:
        class Lobby;
        class MatchSession;
        class Social;
        class Mailbox;

        void onScoreSubmitted( const OnlineResult<LeaderboardSubmitReply>& result );
        void onTopKills( const OnlineResult<LeaderboardEntriesReply>& result );
        /** @brief 계정이 바뀌면 앞 계정의 로비 · 제재 · 대기를 버립니다(키트 클라이언트의 `onClientAccountChanged` 와 같은 때). */
        void clearAccountState();
        /**
         * @brief 잃은 허브에 다시 붙을지입니다 — 시간 초과 · 줄 넘침(회선 · 서버가 죽음, 앱이 멈춘 동안 밀림)과 서버 재시작이면 붙고, 점검 · 운영자 종료 · 추방이면 붙지 않습니다. @p shutdownReason 은 서버가 닫기 전에 알린 까닭입니다(알리지 않았으면 비어 있다).
         * @details 까닭 없이 서버가 닫은 것(`Remote`)은 추방이나 같은 계정의 다른 접속일 수 있다 — 저절로 다시 붙으면 두 쪽이 서로 밀어낸다.
         *          상태 없는 판정이라 `MatchSession`(.cpp) 대신 여기 둔다 — 단위 테스트가 부른다.
         */
        FUNCTION( TestCallable )
        static bool shouldReconnectHub( NetDisconnectReason reason, optional<NetShutdownReason> shutdownReason );

    private:
        vector<AccountClientReply>              _listReplyScratch;
        vector<AccountRevokedPush>              _listRevokedScratch;
        vector<LeaderboardEntry>                _listTopKill;
        vector<AccountSanctionView>             _listSanction;
        SessionKickClient                       _sessionKick; ///< 게임 서버 세션의 명단 · 내보낸 사유
        LoginServiceResult                      _lastAccountResult;
        uint32                                  _accountRevision; ///< 마지막으로 본 `AccountClient::getAccountRevision`
        shared_ptr<const OfferCatalog>          _offers;          ///< 상점 상품(처음 상점을 열 때 읽는다)
        unique_ptr<EconomyShopPurchaseProvider> _shopProvider;    ///< 상점 화면의 온라인 공급자(`findShopProvider`)
        unique_ptr<Lobby>                       _pLobby;          ///< 든 로비와 로비 요청
        unique_ptr<MatchSession>                _pMatchSession;   ///< 매치 세션의 걸음(`_pLobby` · `_sessionKick` 을 빌린다)
        unique_ptr<Social>                      _pSocial;         ///< 친구 · 길드 · 거래
        unique_ptr<Mailbox>                     _pMailbox;        ///< 우편 · 소포 · 창고
        unique_ptr<ServerList>                  _pServerList;     ///< 서버 목록 화면의 모델
        int32                                   _submittedScoreCount;
        int32                                   _refusedScoreCount;
        int32                                   _selfMailSentCount;
        uint16                                  _lastAccountMethod;
        LoginRevokeReason                       _revokeReason;
    };
} // namespace sw
