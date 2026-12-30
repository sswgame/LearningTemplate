/**
 * @file HubOnlineFlow.h
 * @brief Hub 의 온라인 흐름입니다. 온라인 키트의 화면 모델(로비 · 친구 · 길드 · 거래 · 우편 · 창고)과 매치 세션(`HubMatchSession`)을 세워 세션(`OnlineSessionSubsystem`)에 잇고 프레임마다 돌리는 게임 쪽 코드이자,
 *        게임이 온라인 키트를 어떻게 쓰는지 보여 주는 견본입니다.
 * @details 게임이 쓰는 것은 세션 하나와 키트 클라이언트의 `call<>`, 키트의 화면 모델뿐입니다. 연결 · 틱 · 키트 묶기는 세션이 맡습니다. 화면 · 개발 명령은 모델을 게터로 받아 바로 부릅니다(이 흐름을 거치는 전달 함수를 두지 않는다).
 *          키트끼리는 서로 모르므로 모델에 내 계정 번호를 넣는 일, 로비에서 내보내진 것을 허브의 글로 알리는 일은 여기서 한다.
 *          우편 수령으로 바뀐 잔액은 서버가 잔액 변경 알림으로 보내 지갑(`EconomyClient`)이 스스로 맞는다 — 게임은 응답의 잔액을 옮기지 않습니다.
 *          개발 명령(`hub.online.*`)과 감시 값(`Hub.Online*`)으로 시나리오가 끝단을 판정합니다(`automation/shooter_3d/shooter_3d_online_session.scenario.xml` · `shooter_3d_online_match.scenario.xml`).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountClient.h"
#include "Game/Framework/Kits/Feature/Online/Leaderboard/Runtime/LeaderboardProtocol.h"
#include "Game/Framework/Runtime/Online/Moderation/SessionKickServer.h"
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolClient.h"

namespace sw
{
    class EconomyShopPurchaseProvider;
    class FriendList;
    class GameInstance;
    class HubMatchSession;
    class JoinedGuild;
    class JoinedLobby;
    class MailboxRequestTracker;
    class OfferCatalog;
    class OnlineSessionSubsystem;
    class ServerList;
    class StashRequestTracker;
    class TradeRequestTracker;
    struct LedgerAssetAmount;

    /**
     * @class HubOnlineFlow
     * @brief 온라인 흐름 하나입니다. 게임이 멤버로 들고 게임 범위에 겁니다. 게임 스레드에서 씁니다.
     */
    class HubOnlineFlow final
    {
    public:
        static constexpr const utf8* kLobbyName = "hub"; ///< 허브 창구 · 개발 명령이 만드는 로비의 이름

        HubOnlineFlow();
        ~HubOnlineFlow();
        HubOnlineFlow( const HubOnlineFlow& )            = delete;
        HubOnlineFlow& operator=( const HubOnlineFlow& ) = delete;

        /** @brief 계정 응답을 꺼내 실패를 알리고, 화면 모델과 매치 세션의 걸음을 돌립니다. 게임이 프레임마다(틱 밖) 부릅니다. */
        void update( GameInstance& instance );

        /** @brief 매치 세션입니다 — 게임이 매치형 미니게임의 매칭 창구(`IMinigameMatchmaking`)로 게임 범위에 겁니다. */
        HubMatchSession&       getMatchSession() { return *_matchSession; }
        const HubMatchSession& getMatchSession() const { return *_matchSession; }
        /** @brief 지금 든 로비와 로비 요청입니다. */
        JoinedLobby&       getLobby() { return *_lobby; }
        const JoinedLobby& getLobby() const { return *_lobby; }
        /** @brief 친구 목록 모델입니다 — 게임이 게임 범위에 걸어 친구 화면(`social.friendlist`)이 빌린다. 세션의 친구 클라이언트가 서면 `update` 가 붙인다. */
        FriendList&       getFriends() { return *_friends; }
        const FriendList& getFriends() const { return *_friends; }
        /** @brief 길드 창의 모델입니다(`HubOnlineKioskComponent` 의 `Guild` 창구가 씁니다). */
        JoinedGuild&       getGuild() { return *_guild; }
        const JoinedGuild& getGuild() const { return *_guild; }
        /** @brief 거래 요청의 답입니다. 요청은 거래 클라이언트로 바로 낸다. */
        const TradeRequestTracker& getTrade() const { return *_trade; }
        /** @brief 우편 · 소포 요청과 그 답입니다. */
        MailboxRequestTracker&       getMailbox() { return *_mailbox; }
        const MailboxRequestTracker& getMailbox() const { return *_mailbox; }
        /** @brief 계정 공유 창고 요청과 그 답입니다. */
        StashRequestTracker&       getStash() { return *_stash; }
        const StashRequestTracker& getStash() const { return *_stash; }
        /** @brief 서버 목록 모델입니다 — 게임 범위에 걸어 서버 고르기 화면(`serverdirectory.browser`)이 빌린다. `update` 가 서버 디렉터리 클라이언트를 붙인다. */
        ServerList& getServerList() { return *_serverList; }
        /** @brief 게임 서버 세션의 명단 · 추방 투표(방장이면 바로) · 마지막으로 내보내진 사유입니다. 명단과 사유는 씬을 떠난 뒤에도 남는다. */
        SessionKickClient&       getSessionKick() { return _sessionKick; }
        const SessionKickClient& getSessionKick() const { return _sessionKick; }

        // 계정 요청의 답(`update` 가 꺼낸다). 요청은 계정 클라이언트로 바로 낸다(`Dev/HubOnlineDevCommands.cpp`).
        /** @brief 마지막 계정 요청(로그인 · 재접속 · 이의 신청 …)의 결과입니다. */
        const LoginServiceResult& getLastAccountResult() const { return _lastAccountResult; }
        /** @brief 마지막으로 답을 받은 계정 요청의 종류입니다. */
        string_view getLastAccountMethodName() const { return AccountProtocol::Table::findMethodName( _lastAccountMethod ); }
        /** @brief 마지막으로 세션에서 밀려난 까닭입니다(다른 곳에서 로그인 · 운영 조치 …). 밀려난 적이 없으면 None 입니다. */
        LoginRevokeReason getRevokeReason() const { return _revokeReason; }
        /** @brief 마지막으로 받은 걸린 제재입니다. */
        const vector<AccountSanctionView>& getSanctions() const { return _listSanction; }

        /** @brief gamesettings 의 온라인 칸 @p value(이름 @p pField)가 비었으면 오류(`Hub.OnlineSettingMissing`)를 남기고 false 입니다 — 빈 id 로 요청을 내지 않는다. */
        [[nodiscard]] static bool validateSetting( string_view value, const utf8* pField );
        /** @brief 소프트 재화(gamesettings `onlineSoftCurrency`) @p amount 입니다. 설정이 비었으면 오류를 남기고 값이 없습니다. */
        [[nodiscard]] static optional<LedgerAssetAmount> makeSoftCurrency( const OnlineSessionSubsystem& session, int64 amount );
        /** @brief 방(로비 · 세션)에서 내보내진 까닭을 플레이어에게 알립니다. UI 가 없는 프로세스는 건너뜁니다. */
        static void showRemovalNotification( KickReason reason );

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
        /** @brief 마지막으로 받은 순위표 상위 목록입니다. */
        const vector<LeaderboardEntry>& getTopKills() const { return _listTopKill; }
        /** @brief 서버가 적용했다고 답한 점수 제출 수입니다. */
        int32 getSubmittedScoreCount() const { return _submittedScoreCount; }
        /** @brief 순위표가 클라이언트 제출이라 거절한 수입니다. */
        int32 getRefusedScoreCount() const { return _refusedScoreCount; }

    private:
        void onScoreSubmitted( const OnlineResult<LeaderboardSubmitReply>& result );
        void onTopKills( const OnlineResult<LeaderboardEntriesReply>& result );
        /** @brief 친구 · 길드 · 거래 · 우편 모델을 돌립니다. 친구 클라이언트가 처음 서면 친구 목록에 붙입니다. */
        void updateModels( OnlineSessionSubsystem& session, AccountID accountID );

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
        unique_ptr<JoinedLobby>                 _lobby;
        unique_ptr<HubMatchSession>             _matchSession; ///< `_lobby` · `_sessionKick` 을 빌린다
        unique_ptr<FriendList>                  _friends;
        unique_ptr<JoinedGuild>                 _guild;
        unique_ptr<TradeRequestTracker>         _trade;
        unique_ptr<MailboxRequestTracker>       _mailbox;
        unique_ptr<StashRequestTracker>         _stash;
        unique_ptr<ServerList>                  _serverList;
        int32                                   _submittedScoreCount;
        int32                                   _refusedScoreCount;
        int32                                   _selfMailSentCount;
        uint16                                  _lastAccountMethod;
        LoginRevokeReason                       _revokeReason;
        uint8                                   _bFriendsBound : 1; ///< `_friends` 가 친구 클라이언트에 붙었다
    };
} // namespace sw
