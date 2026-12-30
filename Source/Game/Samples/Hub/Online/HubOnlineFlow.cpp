#include "pch.h"

#include "Game/Samples/Hub/Online/HubOnlineFlow.h"

#include "Core/Container/EnumArray.h"
#include "Core/Event/EventBuffer.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/IClock.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/Interface/IPlayerNotificationSink.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyClient.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyShopPurchaseProvider.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/OfferCatalog.h"
#include "Game/Framework/Kits/Feature/Online/Leaderboard/Runtime/LeaderboardClient.h"
#include "Game/Framework/Kits/Feature/Online/LiveOps/Runtime/LiveOpsClient.h"
#include "Game/Framework/Kits/Feature/Online/Mailbox/Runtime/MailboxClient.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchmakingClient.h"
#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/ServerDirectoryClient.h"
#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/ServerList.h"
#include "Game/Framework/Kits/Feature/Online/Social/Runtime/FriendList.h"
#include "Game/Framework/Kits/Feature/Online/Social/Runtime/SocialClient.h"
#include "Game/Framework/Kits/Feature/Online/Trade/Runtime/TradeClient.h"
#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"
#include "Game/Framework/Runtime/Base/Flow/GameSceneSubsystem.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Instance/GameInstance.h"
#include "Game/Framework/Runtime/Online/Service/OnlineSessionSubsystem.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"
#include "Game/Samples/Hub/Online/HubGuildModel.h"

#include "Foundation/Network/Connection/NetSecurityDesc.h"
#include "Foundation/Network/NetAddress.h"
#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        /** @brief 흐름의 도우미입니다 — 씬 링크 떼기 · 내보냄 알림 · 방 설정 읽기 · 인스턴스 없이 받는 답(개발 명령 · 감시 값은 `Dev/HubOnlineDevCommands.cpp`). */
        struct HubOnlineFlowInternal
        {
            /** @brief 씬의 넷 링크를 뗍니다. 씬의 처리기는 다음 프레임에 내려가므로 세션은 그 뒤에 닫거나 연다. */
            static void detachSceneNetLink() { GameInstanceSubsystem::getSubsystem<SceneSubsystem>().setNetContext( SceneNetContext{} ); }

            /** @brief 방(로비 · 세션)에서 내보내진 까닭을 플레이어에게 알립니다. UI 가 없는 프로세스는 건너뜁니다. */
            static void showRemovalNotification( KickReason reason )
            {
                static constexpr auto          kArrNotificationKey = EnumArray<KickReason, const utf8*>::makeKeyed( {
                    { KickReason::None, nullptr },
                    { KickReason::Abuse, SW_LOCKEYREF( "Hub", "RemovedForAbuse" ) },
                    { KickReason::Cheating, SW_LOCKEYREF( "Hub", "RemovedForCheating" ) },
                    { KickReason::Idle, SW_LOCKEYREF( "Hub", "RemovedForIdling" ) },
                    { KickReason::Other, SW_LOCKEYREF( "Hub", "RemovedForOther" ) },
                } );
                IPlayerNotificationSink* const pNotifications      = GameInstanceSubsystem::findSubsystem<IPlayerNotificationSink>();
                const utf8* const              pKey                = reason < KickReason::Count ? kArrNotificationKey[reason] : nullptr;
                if ( pNotifications != nullptr && pKey != nullptr )
                    pNotifications->postNotification( pKey, Duration::fromSeconds( 6 ), UINotificationType::Info );
            }

            /** @brief 활성 씬의 방 설정 초안(`ContentRulesComponent::isRoomDraft`)에서 선언 기본값과 다르게 고른 값을 로비 설정으로 옮깁니다. 범위 검사는 매치 서버가 다시 한다. */
            static vector<LobbySetting> readRoomSettings()
            {
                vector<LobbySetting>           listSetting;
                const GameObjectManager* const pManager = Scene::findObjectManager( GameInstanceSubsystem::getSubsystem<SceneSubsystem>().getActiveScene() );
                if ( pManager == nullptr )
                    return listSetting;
                for ( const ContentRulesComponent* const pRules : pManager->getComponentRegistry().getAll<ContentRulesComponent>() )
                {
                    if ( pRules->isRoomDraft() == false )
                        continue;
                    for ( const ContentRuleDef& rule : pRules->getRules() )
                    {
                        const int32 value = pRules->getChosenValue( rule );
                        if ( value == rule._defaultValue )
                            continue;
                        StringBuilder<constant::buffer::kMax64> builder;
                        builder.appendFormat( "%#", value );
                        listSetting.push_back( LobbySetting{ string( rule._id.view() ), builder.toString() } );
                    }
                }
                return listSetting;
            }

            static void onLiveEvents( const OnlineResult<LiveOpsStateReply>& result )
            {
                if ( result.isOk() )
                    SW_LOG_INFO_ID( "Hub.OnlineLiveEvents", "[Hub] online live events: %# events", static_cast<uint32>( result._reply._listEvent.size() ) );
                else
                    SW_LOG_WARNING_ID( "Hub.OnlineLiveEventsFailed", "[Hub] online live events failed (error %#)", result._errorCode );
            }

            /** @brief 로그인하면 열려 있고 붐비지 않는 첫 채널에 들어갑니다(상용 게임의 자동 배정). 이미 채널에 있거나 채널이 없으면 아무것도 하지 않습니다. 다른 채널은 플레이어가 옮깁니다. */
            static void onChannelList( const OnlineResult<ChannelListReply>& result )
            {
                OnlineSessionSubsystem* const pSession = GameInstanceSubsystem::findSubsystem<OnlineSessionSubsystem>();
                const bool                    bSeated  = result.isOk() && result._reply._currentNumber != 0;
                const bool                    bSkip    = bSeated || pSession == nullptr;
                if ( result.isOk() == false || bSkip )
                    return;
                for ( const ChannelEntry& entry : result._reply._listChannel )
                {
                    if ( entry._bOpen == SW_FALSE || entry._crowdLevel == ChannelCrowdLevel::Crowded )
                        continue;
                    ChannelRequest request;
                    request._number      = entry._number;
                    request._bAutoAssign = SW_TRUE; // 목록을 기다리는 사이 플레이어가 고른 채널을 서버가 지킨다
                    (void)pSession->get<ServerDirectoryClient>().call<ServerDirectoryEnterChannelMethod>( request, OnlineReplyDelegate<ChannelReply>{} );
                    return;
                }
            }

            static void onServiceStatus( const OnlineResult<ServerDirectoryStatus>& result )
            {
                if ( result.isOk() )
                {
                    SW_LOG_INFO_ID( "Hub.OnlineServiceStatus", "[Hub] online service status: %# announcements, %# maintenance windows", static_cast<uint32>( result._reply._listAnnouncement.size() ),
                                    static_cast<uint32>( result._reply._listMaintenance.size() ) );
                }
                else
                {
                    SW_LOG_WARNING_ID( "Hub.OnlineServiceStatusFailed", "[Hub] online service status failed (error %#)", result._errorCode );
                }
            }
        };
    } // namespace

    /** @brief 지금 든 로비와 로비 요청 · 알림입니다. 로비 경기가 배정되면 들어갈 미니게임도 여기가 든다. */
    class HubOnlineFlow::Lobby
    {
    public:
        Lobby()
            : _listLobbyScratch{}
            , _lobbyToken{}
            , _lobby{}
            , _listOpenLobby{}
            , _lobbyRevision{ 0 }
            , _lastLobbyResult{ MatchmakingResult::Ok }
            , _lobbyMinigame{}
            , _lobbyRemovedReason{ KickReason::None }
        {
        }

        void               requestCreateLobby( OnlineSessionSubsystem& session, string_view modeID, int32 maxMemberCount, string_view minigame );
        void               requestJoinFirstLobby( OnlineSessionSubsystem& session, string_view modeID, string_view minigame );
        void               requestLobbyList( OnlineSessionSubsystem& session, string_view modeID );
        void               requestJoinLobby( OnlineSessionSubsystem& session, uint64 lobbyID, string_view minigame );
        void               requestReadyLobby( OnlineSessionSubsystem& session );
        void               requestStartLobby( OnlineSessionSubsystem& session );
        [[nodiscard]] bool requestKickMember( OnlineSessionSubsystem& session, int32 memberIndex, KickReason reason, bool bVote );
        void               requestLeaveLobby( OnlineSessionSubsystem& session );
        /** @brief 로비를 돌려주는 요청의 답입니다. 방 설정을 바꾼 판(`MatchSession`)의 방도 이 답으로 든 로비가 된다. */
        void onLobbyReply( const OnlineResult<MatchmakingLobbyReply>& result );
        /** @brief 로비 알림을 꺼냅니다. 처음 부를 때 알림 표를 받습니다. */
        void pollLobby( OnlineSessionSubsystem& session );
        /** @brief 계정이 바뀌었습니다 — 앞 계정의 로비를 버립니다. */
        void clear();

        const hashed_string&            getMinigame() const { return _lobbyMinigame; }
        void                            clearMinigame() { _lobbyMinigame = hashed_string{}; }
        const LobbySnapshot&            getLobby() const { return _lobby; }
        const vector<LobbySnapshot>&    getOpenLobbies() const { return _listOpenLobby; }
        const MatchmakingServiceResult& getLastLobbyResult() const { return _lastLobbyResult; }
        KickReason                      getRemovedReason() const { return _lobbyRemovedReason; }
        uint64                          getRevision() const { return _lobbyRevision; }

    private:
        void onLobbyList( const OnlineResult<MatchmakingLobbyListReply>& result );
        void onOpenLobbies( const OnlineResult<MatchmakingLobbyListReply>& result );
        /** @brief 서버가 보낸 로비 스냅샷(응답 · 알림)을 반영합니다. 내 계정이 빠졌으면 로비를 비우고 사유를 적습니다. */
        void applyLobby( const LobbySnapshot& lobby );

    private:
        vector<LobbySnapshot>    _listLobbyScratch;
        ConsumerToken            _lobbyToken;    ///< 매칭 클라이언트의 로비 알림 표
        LobbySnapshot            _lobby;         ///< 지금 든 로비(멤버가 비어 있으면 없다)
        vector<LobbySnapshot>    _listOpenLobby; ///< 마지막으로 받은 로비 목록
        uint64                   _lobbyRevision; ///< 로비 · 로비 목록이 바뀔 때마다 커진다
        MatchmakingServiceResult _lastLobbyResult;
        hashed_string            _lobbyMinigame; ///< 만들거나 들어간 로비의 매치형 미니게임(로비 경기 배정이 오면 여기로 간다)
        KickReason               _lobbyRemovedReason;
    };

    /** @brief 매치 세션 하나입니다 — 줄 서기 · 배정 · 접속 티켓 · 매치 서버 접속 · 허브로 돌아오기의 걸음(`HubMatchState`)과 떠나온 허브를 든다. */
    class HubOnlineFlow::MatchSession
    {
    public:
        /** @param lobby 방 설정을 바꾼 판의 방과 로비 경기의 미니게임입니다. @param sessionKick 내보내진 까닭을 읽습니다. 둘 다 이 객체보다 오래 산다. */
        MatchSession( Lobby& lobby, SessionKickClient& sessionKick )
            : _lobby{ lobby }
            , _sessionKick{ sessionKick }
            , _listAssignmentScratch{}
            , _matchToken{}
            , _assignment{}
            , _pendingTicket{}
            , _matchMinigame{}
            , _hubAddress{}
            , _lastQueueResult{ MatchmakingResult::Ok }
            , _reconnectDeadline{}
            , _queueTicketID{ 0 }
            , _matchRetryCount{ 0 }
            , _matchState{ HubMatchState::None }
            , _bHubTicket{ SW_FALSE }
            , _bReconnectHub{ SW_FALSE }
        {
        }

        [[nodiscard]] bool requestMatch( const MinigameDef& definition );
        [[nodiscard]] bool requestJoinHub( OnlineSessionSubsystem& session, const NetAddress& address );
        /** @brief 티켓이 왔습니다 — 씬의 링크를 떼고 티켓을 맡겨 둡니다(다음 `update` 가 연다). */
        void onGameTicket( const NetGameTicket& ticket );
        /** @brief 티켓을 받지 못했습니다 — 허브를 떠나기 전이면 남고, 매치 접속을 다시 하던 중이면 허브로 돌아가고, 돌아오는 길이면 서버의 허브를 떠납니다. */
        void onGameTicketRefused( OnlineSessionSubsystem& session );
        /** @brief 맡겨 둔 티켓으로 기다리던 세션(매치 · 허브)을 엽니다. */
        void openTicketSession( OnlineSessionSubsystem& session );
        /** @brief 매칭 클라이언트의 배정 알림을 꺼냅니다. 처음 부를 때 알림 표를 받습니다. */
        void pollMatches( OnlineSessionSubsystem& session );
        /** @brief 매치 서버에 붙었는지 봅니다 — 붙었으면 미니게임으로 들어가고, 거절당했으면 새 티켓으로 한도까지 다시 붙고, 그래도 붙지 못했으면 허브로 돌아갑니다. */
        void updateMatchConnect( OnlineSessionSubsystem& session );
        /** @brief 매치 미니게임에서 나왔는지 보고(판 도중 서버를 잃으면 나오게 하고) 허브 세션으로 돌아갑니다. */
        void updateMatchExit( OnlineSessionSubsystem& session );
        /** @brief 허브 서버를 잃었는지(거절당했는지) 봅니다 — 다시 붙거나(`shouldReconnectHub`) 세션 전 자리로 돌아갑니다(`GameInstance::leaveServerWorld`). */
        void updateHubLoss( OnlineSessionSubsystem& session, GameInstance& instance );
        /** @brief 계정이 바뀌었습니다 — 배정을 기다리던 줄 · 방을 잊습니다. */
        void clearWaiting();

        uint64                          getMatchID() const { return _assignment._matchID; }
        HubMatchState                   getMatchState() const { return _matchState; }
        const MatchmakingServiceResult& getLastQueueResult() const { return _lastQueueResult; }

    private:
        /** @brief 지금 허브를 떠나 매치 @p minigame 에 갈 수 있는지입니다. 갈 수 없으면 까닭을 남기고 false 입니다. */
        [[nodiscard]] bool canLeaveForMatch( OnlineSessionSubsystem& session, string_view minigame ) const;
        void               onQueueJoined( const OnlineResult<MatchmakingTicketReply>& result );
        /** @brief 방 설정을 바꾼 판의 걸음입니다 — 로비 만들기 → 시작(방장의 준비는 서버가 보지 않는다). 배정은 대기열과 같은 알림(`pollMatches`)으로 온다. */
        void onRoomLobbyCreated( const OnlineResult<MatchmakingLobbyReply>& result );
        void onRoomLobbyStarted( const OnlineResult<MatchmakingLobbyReply>& result );
        /** @brief 방을 만들거나 시작하지 못했습니다 — 알리고 방 대기를 끝냅니다. */
        void failRoomMatch( const OnlineResult<MatchmakingLobbyReply>& result );
        /** @brief 배정된 매치로 옮기기 시작합니다 — 지금 허브를 적어 두고 매치 서버의 티켓을 청합니다. */
        void startMatch( OnlineSessionSubsystem& session );
        /** @brief 배정된 매치 서버의 접속 티켓을 청합니다(답은 `update` 가 받는다). */
        void requestMatchTicket( OnlineSessionSubsystem& session );
        /** @brief 떠나온 허브에 다시 붙을 수 있는지입니다 — 한도(`onlineHubReconnect`)가 있고, 티켓으로 붙었던 허브는 로그인과 허브 서버 이름이 있어야 새 티켓을 청한다. */
        [[nodiscard]] bool canReturnToHub( OnlineSessionSubsystem& session ) const;
        /** @brief 서버의 허브를 떠나기 시작합니다 — 링크를 먼저 떼고, 씬의 처리기가 내려간 다음 `update` 가 세션을 닫고 세션 전 자리로 보낸다. */
        void leaveHub();
        /** @brief 떠나온 허브에 다시 붙습니다(티켓으로 붙었던 허브면 새 티켓을 청한다). 떠나온 허브가 없으면 매치를 끝낸다. */
        void reconnectHub( OnlineSessionSubsystem& session );
        /** @brief 매치를 잊습니다(줄 · 배정 · 떠나온 허브). */
        void clearMatch();

    private:
        Lobby&                   _lobby;
        SessionKickClient&       _sessionKick;
        vector<MatchAssignment>  _listAssignmentScratch;
        ConsumerToken            _matchToken;    ///< 매칭 클라이언트의 알림 표(세션의 클라이언트가 먼저 사라지면 게이트가 표를 놓는다)
        MatchAssignment          _assignment;    ///< 받은 배정(`_matchID` 가 0 이면 없다)
        optional<NetGameTicket>  _pendingTicket; ///< 받은 접속 티켓 — 앞 세션의 처리기가 내려간 다음 프레임에 연다
        hashed_string            _matchMinigame; ///< 줄에 선 매치형 미니게임
        NetAddress               _hubAddress;    ///< 매치로 옮기며 떠나온 허브 서버(혼자 하는 허브면 빈 주소)
        MatchmakingServiceResult _lastQueueResult;
        MonotonicNanoseconds     _reconnectDeadline; ///< 허브에 다시 붙기를 그만둘 시각(엔진 시계). 다시 붙는 중이 아니면 기준점(틱 0)
        uint64                   _queueTicketID;     ///< 기다리는 줄의 티켓(0 이면 응답 전이거나 줄에 없다)
        int32                    _matchRetryCount;   ///< 배정된 매치 서버가 거절해 새 티켓을 청한 횟수. 0 보다 크면 허브 세션은 이미 닫혔다
        HubMatchState            _matchState;
        uint8                    _bHubTicket    : 1; ///< 떠나온 허브에 접속 티켓으로 붙어 있었다
        uint8                    _bReconnectHub : 1; ///< 잃은 허브에 다시 붙는다(`HubLost`)
    };

    /** @brief 허브 사람들입니다 — 친구 목록 · 길드 창의 모델과 거래의 답 · 알림을 든다. */
    class HubOnlineFlow::Social
    {
    public:
        Social()
            : _friends{}
            , _guildModel{}
            , _listTradeReplyScratch{}
            , _listTradeUpdateScratch{}
            , _shownFriendRevision{ 0 }
            , _socialRefusedCount{ 0 }
            , _tradeSettledCount{ 0 }
            , _lastTradeRefusal{ TradeResult::Ok }
            , _bFriendsBound{ SW_FALSE }
        {
        }

        void requestFriend( OnlineSessionSubsystem& session, string_view displayName );
        void requestAcceptFriends( OnlineSessionSubsystem& session );
        /** @brief 친구 알림을 모델에 반영하고 거래의 답 · 알림을 꺼냅니다. */
        void updatePeople( OnlineSessionSubsystem& session );

        FriendList&               getFriends() { return _friends; }
        HubGuildModel&            getGuildModel() { return _guildModel; }
        const TradeServiceResult& getLastTradeRefusal() const { return _lastTradeRefusal; }
        int32                     getSocialRefusedCount() const { return _socialRefusedCount; }
        int32                     getTradeSettledCount() const { return _tradeSettledCount; }

    private:
        void onFriendRequested( const OnlineResult<SocialLinkReply>& result );
        void onFriendAnswered( const OnlineResult<SocialLinkReply>& result );
        void onLinksToAccept( const OnlineResult<SocialLinksReply>& result );

    private:
        FriendList                _friends; ///< 친구 목록 모델(`updatePeople` 이 친구 클라이언트에 붙인다)
        HubGuildModel             _guildModel;
        vector<TradeClientReply>  _listTradeReplyScratch;
        vector<TradeClientUpdate> _listTradeUpdateScratch;
        uint64                    _shownFriendRevision; ///< 로그에 남긴 친구 목록의 판
        int32                     _socialRefusedCount;
        int32                     _tradeSettledCount;
        TradeServiceResult        _lastTradeRefusal;
        uint8                     _bFriendsBound : 1; ///< `_friends` 가 친구 클라이언트에 붙었다
    };

    /** @brief 우편 · 소포 · 공유 창고 요청과 그 답의 수입니다. 화면은 답의 수(`computeReplyRevision`)로 다시 그릴지 정한다. */
    class HubOnlineFlow::Mailbox
    {
    public:
        Mailbox()
            : _listNewMailScratch{}
            , _mailToken{}
            , _parcelSentCount{ 0 }
            , _parcelClaimedCount{ 0 }
            , _parcelReturnedCount{ 0 }
            , _parcelRefusedCount{ 0 }
            , _stashDoneCount{ 0 }
            , _stashRefusedCount{ 0 }
            , _mailListCount{ 0 }
        {
        }

        void requestMailList( OnlineSessionSubsystem& session );
        void requestClaimAll( OnlineSessionSubsystem& session );
        void requestSendParcel( OnlineSessionSubsystem& session, string_view recipientName, int64 amount, bool bCashOnDelivery );
        void requestClaimParcel( OnlineSessionSubsystem& session );
        void requestClaimParcel( OnlineSessionSubsystem& session, const string& mailKey, MailboxMailType type );
        void requestReturnParcel( OnlineSessionSubsystem& session );
        void requestReturnParcel( OnlineSessionSubsystem& session, const string& mailKey, MailboxMailType type );
        void requestStash( OnlineSessionSubsystem& session );
        void requestStashMove( OnlineSessionSubsystem& session, int64 amount, bool bDeposit );
        void requestStashExpand( OnlineSessionSubsystem& session );
        /** @brief 새 우편 알림이 왔으면 첫 목록을 다시 읽습니다. 처음 부를 때 알림 표를 받습니다. */
        void updateMail( OnlineSessionSubsystem& session );

        uint64 computeReplyRevision() const;
        int32  getParcelSentCount() const { return _parcelSentCount; }
        int32  getParcelClaimedCount() const { return _parcelClaimedCount; }
        int32  getParcelReturnedCount() const { return _parcelReturnedCount; }
        int32  getParcelRefusedCount() const { return _parcelRefusedCount; }
        int32  getStashDoneCount() const { return _stashDoneCount; }
        int32  getStashRefusedCount() const { return _stashRefusedCount; }

    private:
        void onMailList( const OnlineResult<MailboxListReply>& result );
        void onClaimAll( const OnlineResult<MailboxClaimReply>& result );
        void onParcelSent( const OnlineResult<MailboxParcelReply>& result );
        void onParcelClaimed( const OnlineResult<MailboxClaimReply>& result );
        void onParcelReturned( const OnlineResult<MailboxResultReply>& result );
        void onStashReply( const OnlineResult<EconomyStashReply>& result );
        /** @brief 첫 우편 목록의 받지 않은 첫 소포입니다. 없으면 거절로 세고 nullptr 입니다. */
        const MailView* findCachedParcel( OnlineSessionSubsystem& session );

    private:
        vector<MailboxNewMail> _listNewMailScratch;
        ConsumerToken          _mailToken; ///< 우편 클라이언트의 새 우편 알림 표
        int32                  _parcelSentCount;
        int32                  _parcelClaimedCount;
        int32                  _parcelReturnedCount;
        int32                  _parcelRefusedCount;
        int32                  _stashDoneCount;
        int32                  _stashRefusedCount;
        int32                  _mailListCount; ///< 받은 우편 목록 답 수
    };

    HubOnlineFlow::HubOnlineFlow()
        : _listReplyScratch{}
        , _listRevokedScratch{}
        , _listTopKill{}
        , _listSanction{}
        , _sessionKick{}
        , _lastAccountResult{ LoginResult::Ok }
        , _accountRevision{ 0 }
        , _offers{}
        , _shopProvider{}
        , _pLobby{ make_unique<Lobby>() }
        , _pMatchSession{ make_unique<MatchSession>( *_pLobby, _sessionKick ) }
        , _pSocial{ make_unique<Social>() }
        , _pMailbox{ make_unique<Mailbox>() }
        , _pServerList{ make_unique<ServerList>() }
        , _submittedScoreCount{ 0 }
        , _refusedScoreCount{ 0 }
        , _selfMailSentCount{ 0 }
        , _lastAccountMethod{ AccountProtocol::Table::getIDOf<AccountLoginMethod>() }
        , _revokeReason{ LoginRevokeReason::None }
    {
    }

    HubOnlineFlow::~HubOnlineFlow() = default;

    bool HubOnlineFlow::isLocalPlayer( const GameObject& activator ) const
    {
        const PawnComponent* const     pPawn    = activator.getComponent<PawnComponent>();
        const GameObjectManager* const pManager = activator.getManager();
        return pPawn != nullptr && pManager != nullptr && ControlSystem::isLocallyControlled( *pManager, *pPawn );
    }

    void HubOnlineFlow::clearAccountState()
    {
        _listSanction.clear();
        _pLobby->clear();
        _pMatchSession->clearWaiting();
    }

    bool HubOnlineFlow::validateSetting( string_view value, const utf8* pField )
    {
        if ( value.empty() == false )
            return true;
        SW_LOG_ERROR_ID( "Hub.OnlineSettingMissing", "[Hub] GameSettings %# is empty - the request is not sent", pField );
        return false;
    }

    EconomyShopPurchaseProvider* HubOnlineFlow::findShopProvider( OnlineSessionSubsystem& session )
    {
        if ( _shopProvider != nullptr )
            return _shopProvider.get();
        const DataPath& offerCatalog = session.getGameSettings()._onlineOfferCatalog;
        if ( validateSetting( offerCatalog.isSet() ? string_view( offerCatalog.get() ) : string_view{}, "onlineOfferCatalog" ) == false )
            return nullptr;
        _offers = SharedAssetCache<OfferCatalog>::load( offerCatalog.get() ).snapshot();
        if ( _offers == nullptr )
        {
            SW_LOG_ERROR_ID( "Hub.OnlineShopNoOffers", "[Hub] the shop offer catalog '%#' could not be read", offerCatalog.c_str() );
            return nullptr;
        }
        _shopProvider = make_unique<EconomyShopPurchaseProvider>( session.get<EconomyClient>(), *_offers );
        return _shopProvider.get();
    }

    void HubOnlineFlow::update( GameInstance& instance )
    {
        OnlineSessionSubsystem& session  = instance.getSubsystem<OnlineSessionSubsystem>();
        AccountClient* const    pAccount = session.find<AccountClient>();
        // 전용 서버도 이 흐름을 돌린다. 서버의 같은 라우터는 `SessionKickServer` 가 같은 메시지 영역을 쥐므로 클라이언트 역할에만 단다.
        NetSessionSubsystem& netSession = GameInstanceSubsystem::getSubsystem<NetSessionSubsystem>();
        if ( netSession.getRole() == NetSessionRole::Client )
            _sessionKick.open( netSession.getRouter() ); // 처리기가 내려갔으면 다시 단다
        else if ( netSession.getRole() == NetSessionRole::Server )
            _sessionKick.close();
        if ( netSession.getConnectedCount() == 0 )
            _sessionKick.clearRoster();
        _pMatchSession->updateHubLoss( session, instance );                // 계정 없이 붙은 허브(실행 인자 · 개발 명령)도 잃는다
        _pServerList->initialize( session.find<ServerDirectoryClient>() ); // 목록 요청은 로그인 없이 낸다
        if ( pAccount == nullptr )
            return;
        if ( _accountRevision != pAccount->getAccountRevision() )
        {
            _accountRevision = pAccount->getAccountRevision();
            clearAccountState();
        }
        _pMatchSession->openTicketSession( session ); // 앞 프레임에 받은 티켓
        _pSocial->updatePeople( session );
        _pMailbox->updateMail( session );
        _listReplyScratch.clear();
        (void)pAccount->pollReplies( _listReplyScratch );
        for ( const AccountClientReply& reply : _listReplyScratch )
        {
            _lastAccountResult           = reply._result;
            _lastAccountMethod           = reply._operation;
            const bool bSanctionReply    = reply.isReplyOf<AccountReadSanctionsMethod>() || reply.isReplyOf<AccountSubmitAppealMethod>();
            const bool bSuspendedRefusal = reply._result == LoginResult::AccountSuspended;
            if ( bSuspendedRefusal )
            {
                // 정지는 오류가 아니라 사유를 보일 결과다
                SW_LOG_INFO_ID( "Hub.AccountSuspended", "[Hub] the account is suspended (reason '%#') - only the sanction list and an appeal are open", reply._grant._sanctionReasonCode.c_str() );
            }
            else if ( bSanctionReply )
            {
                if ( reply.isOk() )
                    _listSanction = reply._listSanction;
                SW_LOG_INFO_ID( "Hub.SanctionReply", "[Hub] sanction request answered (error %#, result %#, %# sanctions)", reply._errorCode, static_cast<int32>( reply._result._result ),
                                static_cast<uint32>( reply._listSanction.size() ) );
            }
            else if ( reply._errorCode != OnlineError::kOk || reply._result != LoginResult::Ok )
            {
                SW_LOG_WARNING_ID( "Hub.OnlineAccountFailed", "[Hub] online account call failed (error %#, result %#)", reply._errorCode, static_cast<int32>( reply._result._result ) );
                if ( reply.isReplyOf<AccountIssueGameTicketMethod>() )
                    _pMatchSession->onGameTicketRefused( session );
            }
            else if ( reply.isReplyOf<AccountLoginMethod>() )
            {
                SW_LOG_INFO_ID( "Hub.OnlineLoggedIn", "[Hub] online login done" );
                (void)session.get<ServerDirectoryClient>().call<ServerDirectoryListChannelsMethod>( SW_DELEGATE_FUNCTION( OnlineReplyDelegate<ChannelListReply>, &HubOnlineFlowInternal::onChannelList ) );
            }
            else if ( reply.isReplyOf<AccountIssueGameTicketMethod>() )
            {
                _pMatchSession->onGameTicket( reply._ticket );
            }
        }
        _listRevokedScratch.clear();
        (void)pAccount->pollEvents( _listRevokedScratch );
        for ( const AccountRevokedPush& revoked : _listRevokedScratch )
        {
            // 서버가 곧 연결을 닫는다. 까닭을 남겨 화면이 "다른 곳에서 로그인했다" 와 회선 끊김을 가른다
            _revokeReason = revoked._reason;
            SW_LOG_INFO_ID( "Hub.OnlineRevoked", "[Hub] 온라인 세션에서 밀려났다(까닭 %#, 사유 코드 '%#')", EnumNameCache::getEnumName( revoked._reason ), revoked._reasonCode.c_str() );
        }
        _pLobby->pollLobby( session );
        _pMatchSession->pollMatches( session );
        _pMatchSession->updateMatchConnect( session );
        _pMatchSession->updateMatchExit( session );
    }

    bool HubOnlineFlow::requestSessionKick( int32 memberIndex, KickReason reason )
    {
        return _sessionKick.request( GameInstanceSubsystem::getSubsystem<NetSessionSubsystem>().getPeers(), memberIndex, reason );
    }

    bool HubOnlineFlow::shouldReconnectHub( NetDisconnectReason reason, optional<NetShutdownReason> shutdownReason )
    {
        if ( shutdownReason.has_value() )
            return *shutdownReason == NetShutdownReason::ServerRestart;
        return reason == NetDisconnectReason::Timeout || reason == NetDisconnectReason::ReceiveOverflow || reason == NetDisconnectReason::ReliableOverflow ||
               reason == NetDisconnectReason::ReliableTimeout;
    }

    void HubOnlineFlow::requestSubmitKills( OnlineSessionSubsystem& session, int64 kills )
    {
        const string& board = session.getGameSettings()._onlineLeaderboard;
        if ( validateSetting( board, "onlineLeaderboard" ) == false )
            return;
        LeaderboardSubmitRequest request;
        request._boardID = board;
        request._score   = kills;
        (void)session.get<LeaderboardClient>().call<LeaderboardSubmitScoreMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<LeaderboardSubmitReply>, &HubOnlineFlow::onScoreSubmitted, this ) );
    }

    void HubOnlineFlow::onScoreSubmitted( const OnlineResult<LeaderboardSubmitReply>& result )
    {
        if ( result._errorCode == OnlineError::kOk && result._reply._result == LeaderboardResult::NotAllowed )
        {
            ++_refusedScoreCount;
            SW_LOG_INFO_ID( "Hub.OnlineScoreRefused", "[Hub] online score refused - the board takes scores from the game server only" );
            return;
        }
        if ( result.isOk() == false )
        {
            SW_LOG_WARNING_ID( "Hub.OnlineScoreFailed", "[Hub] online score submit failed (error %#, result %#)", result._errorCode, static_cast<int32>( result._reply._result ) );
            return;
        }
        ++_submittedScoreCount;
        SW_LOG_INFO_ID( "Hub.OnlineScoreSubmitted", "[Hub] online score submitted - best %#", result._reply._score );
    }

    void HubOnlineFlow::requestTopKills( OnlineSessionSubsystem& session, string_view boardID )
    {
        const GameSettings& settings = session.getGameSettings();
        const string_view   board    = boardID.empty() ? string_view{ settings._onlineLeaderboard } : boardID;
        if ( validateSetting( board, "onlineLeaderboard" ) == false )
            return;
        if ( settings._onlineLeaderboardTopCount <= 0 )
        {
            SW_LOG_ERROR_ID( "Hub.OnlineSettingMissing", "[Hub] GameSettings onlineLeaderboardTopCount is %# - the request is not sent", settings._onlineLeaderboardTopCount );
            return;
        }
        LeaderboardTopRequest request;
        request._boardID = string( board );
        request._offset  = 0;
        request._count   = settings._onlineLeaderboardTopCount;
        (void)session.get<LeaderboardClient>().call<LeaderboardGetTopMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<LeaderboardEntriesReply>, &HubOnlineFlow::onTopKills, this ) );
    }

    void HubOnlineFlow::onTopKills( const OnlineResult<LeaderboardEntriesReply>& result )
    {
        if ( result.isOk() == false )
        {
            SW_LOG_WARNING_ID( "Hub.OnlineTopFailed", "[Hub] online top scores failed (error %#, result %#)", result._errorCode, static_cast<int32>( result._reply._result ) );
            return;
        }
        _listTopKill = result._reply._listEntry;
        SW_LOG_INFO_ID( "Hub.OnlineTopScores", "[Hub] online top scores: %# entries", static_cast<uint32>( _listTopKill.size() ) );
    }

    void HubOnlineFlow::requestLiveEvents( OnlineSessionSubsystem& session )
    {
        const string& region = session.getGameSettings()._onlineRegion;
        if ( validateSetting( region, "onlineRegion" ) == false )
            return;
        (void)session.get<LiveOpsClient>().requestLiveState( region, 0, SW_DELEGATE_FUNCTION( OnlineReplyDelegate<LiveOpsStateReply>, &HubOnlineFlowInternal::onLiveEvents ) );
    }

    void HubOnlineFlow::requestServiceStatus( OnlineSessionSubsystem& session )
    {
        (void)session.get<ServerDirectoryClient>().call<ServerDirectoryGetStatusMethod>( SW_DELEGATE_FUNCTION( OnlineReplyDelegate<ServerDirectoryStatus>, &HubOnlineFlowInternal::onServiceStatus ) );
    }

    void HubOnlineFlow::requestCreateLobby( OnlineSessionSubsystem& session, string_view modeID, int32 maxMemberCount, string_view minigame )
    {
        _pLobby->requestCreateLobby( session, modeID, maxMemberCount, minigame );
    }

    void HubOnlineFlow::requestJoinFirstLobby( OnlineSessionSubsystem& session, string_view modeID, string_view minigame )
    {
        _pLobby->requestJoinFirstLobby( session, modeID, minigame );
    }

    void HubOnlineFlow::requestLobbyList( OnlineSessionSubsystem& session, string_view modeID )
    {
        _pLobby->requestLobbyList( session, modeID );
    }

    void HubOnlineFlow::requestJoinLobby( OnlineSessionSubsystem& session, uint64 lobbyID, string_view minigame )
    {
        _pLobby->requestJoinLobby( session, lobbyID, minigame );
    }

    const vector<LobbySnapshot>& HubOnlineFlow::getOpenLobbies() const
    {
        return _pLobby->getOpenLobbies();
    }

    void HubOnlineFlow::requestReadyLobby( OnlineSessionSubsystem& session )
    {
        _pLobby->requestReadyLobby( session );
    }

    void HubOnlineFlow::requestStartLobby( OnlineSessionSubsystem& session )
    {
        _pLobby->requestStartLobby( session );
    }

    bool HubOnlineFlow::requestKickMember( OnlineSessionSubsystem& session, int32 memberIndex, KickReason reason, bool bVote )
    {
        return _pLobby->requestKickMember( session, memberIndex, reason, bVote );
    }

    void HubOnlineFlow::requestLeaveLobby( OnlineSessionSubsystem& session )
    {
        _pLobby->requestLeaveLobby( session );
    }

    const LobbySnapshot& HubOnlineFlow::getLobby() const
    {
        return _pLobby->getLobby();
    }

    KickReason HubOnlineFlow::getLobbyRemovedReason() const
    {
        return _pLobby->getRemovedReason();
    }

    const MatchmakingServiceResult& HubOnlineFlow::getLastLobbyResult() const
    {
        return _pLobby->getLastLobbyResult();
    }

    bool HubOnlineFlow::requestMatch( const MinigameDef& definition )
    {
        return _pMatchSession->requestMatch( definition );
    }

    const MatchmakingServiceResult& HubOnlineFlow::getLastQueueResult() const
    {
        return _pMatchSession->getLastQueueResult();
    }

    bool HubOnlineFlow::requestJoinHub( OnlineSessionSubsystem& session, const NetAddress& address )
    {
        return _pMatchSession->requestJoinHub( session, address );
    }

    uint64 HubOnlineFlow::getMatchID() const
    {
        return _pMatchSession->getMatchID();
    }

    HubMatchState HubOnlineFlow::getMatchState() const
    {
        return _pMatchSession->getMatchState();
    }

    HubGuildModel& HubOnlineFlow::getGuildModel()
    {
        return _pSocial->getGuildModel();
    }

    const HubGuildModel& HubOnlineFlow::getGuildModel() const
    {
        return _pSocial->getGuildModel();
    }

    FriendList& HubOnlineFlow::getFriends()
    {
        return _pSocial->getFriends();
    }

    const FriendList& HubOnlineFlow::getFriends() const
    {
        return _pSocial->getFriends();
    }

    ServerList& HubOnlineFlow::getServerList()
    {
        return *_pServerList;
    }

    void HubOnlineFlow::requestFriend( OnlineSessionSubsystem& session, string_view displayName )
    {
        _pSocial->requestFriend( session, displayName );
    }

    void HubOnlineFlow::requestAcceptFriends( OnlineSessionSubsystem& session )
    {
        _pSocial->requestAcceptFriends( session );
    }

    int32 HubOnlineFlow::getSocialRefusedCount() const
    {
        return _pSocial->getSocialRefusedCount();
    }

    const TradeServiceResult& HubOnlineFlow::getLastTradeRefusal() const
    {
        return _pSocial->getLastTradeRefusal();
    }

    int32 HubOnlineFlow::getTradeSettledCount() const
    {
        return _pSocial->getTradeSettledCount();
    }

    void HubOnlineFlow::requestMailList( OnlineSessionSubsystem& session )
    {
        _pMailbox->requestMailList( session );
    }

    void HubOnlineFlow::requestClaimAll( OnlineSessionSubsystem& session )
    {
        _pMailbox->requestClaimAll( session );
    }

    void HubOnlineFlow::requestSendParcel( OnlineSessionSubsystem& session, string_view recipientName, int64 amount, bool bCashOnDelivery )
    {
        _pMailbox->requestSendParcel( session, recipientName, amount, bCashOnDelivery );
    }

    void HubOnlineFlow::requestClaimParcel( OnlineSessionSubsystem& session )
    {
        _pMailbox->requestClaimParcel( session );
    }

    void HubOnlineFlow::requestReturnParcel( OnlineSessionSubsystem& session )
    {
        _pMailbox->requestReturnParcel( session );
    }

    void HubOnlineFlow::requestClaimParcel( OnlineSessionSubsystem& session, const string& mailKey, MailboxMailType type )
    {
        _pMailbox->requestClaimParcel( session, mailKey, type );
    }

    void HubOnlineFlow::requestReturnParcel( OnlineSessionSubsystem& session, const string& mailKey, MailboxMailType type )
    {
        _pMailbox->requestReturnParcel( session, mailKey, type );
    }

    int32 HubOnlineFlow::getParcelSentCount() const
    {
        return _pMailbox->getParcelSentCount();
    }

    int32 HubOnlineFlow::getParcelClaimedCount() const
    {
        return _pMailbox->getParcelClaimedCount();
    }

    int32 HubOnlineFlow::getParcelReturnedCount() const
    {
        return _pMailbox->getParcelReturnedCount();
    }

    int32 HubOnlineFlow::getParcelRefusedCount() const
    {
        return _pMailbox->getParcelRefusedCount();
    }

    void HubOnlineFlow::requestStash( OnlineSessionSubsystem& session )
    {
        _pMailbox->requestStash( session );
    }

    void HubOnlineFlow::requestStashMove( OnlineSessionSubsystem& session, int64 amount, bool bDeposit )
    {
        _pMailbox->requestStashMove( session, amount, bDeposit );
    }

    void HubOnlineFlow::requestStashExpand( OnlineSessionSubsystem& session )
    {
        _pMailbox->requestStashExpand( session );
    }

    int32 HubOnlineFlow::getStashDoneCount() const
    {
        return _pMailbox->getStashDoneCount();
    }

    int32 HubOnlineFlow::getStashRefusedCount() const
    {
        return _pMailbox->getStashRefusedCount();
    }

    uint64 HubOnlineFlow::computeReplyRevision() const
    {
        return _pMailbox->computeReplyRevision() + _pSocial->getGuildModel().getRevision() + _pLobby->getRevision();
    }

    void HubOnlineFlow::Lobby::requestCreateLobby( OnlineSessionSubsystem& session, string_view modeID, int32 maxMemberCount, string_view minigame )
    {
        _lobbyMinigame = hashed_string( minigame );
        LobbySnapshot request;
        request._name           = "hub";
        request._modeID         = string( modeID );
        request._maxMemberCount = maxMemberCount;
        (void)session.get<MatchmakingClient>().call<MatchmakingLobbyCreateMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingLobbyReply>, &Lobby::onLobbyReply, this ),
                                                                                   NetIdempotencyKey::create() );
    }

    void HubOnlineFlow::Lobby::requestJoinFirstLobby( OnlineSessionSubsystem& session, string_view modeID, string_view minigame )
    {
        _lobbyMinigame = hashed_string( minigame );
        MatchmakingModeRequest request;
        request._modeID = string( modeID );
        (void)session.get<MatchmakingClient>().call<MatchmakingLobbyListMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingLobbyListReply>, &Lobby::onLobbyList, this ) );
    }

    bool HubOnlineFlow::Lobby::requestKickMember( OnlineSessionSubsystem& session, int32 memberIndex, KickReason reason, bool bVote )
    {
        if ( memberIndex < 0 || static_cast<int32>( _lobby._listMember.size() ) <= memberIndex )
            return false;
        MatchmakingKickRequest request;
        request._lobbyID          = _lobby._lobbyID;
        request._targetID         = _lobby._listMember[memberIndex]._accountID;
        request._reason           = reason;
        MatchmakingClient& client = session.get<MatchmakingClient>();
        if ( bVote )
            (void)client.call<MatchmakingLobbyVoteKickMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingLobbyReply>, &Lobby::onLobbyReply, this ), NetIdempotencyKey::create() );
        else
            (void)client.call<MatchmakingLobbyKickMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingLobbyReply>, &Lobby::onLobbyReply, this ), NetIdempotencyKey::create() );
        return true;
    }

    void HubOnlineFlow::Lobby::requestReadyLobby( OnlineSessionSubsystem& session )
    {
        MatchmakingReadyRequest request;
        request._lobbyID = _lobby._lobbyID;
        request._bReady  = SW_TRUE;
        (void)session.get<MatchmakingClient>().call<MatchmakingLobbyReadyMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingLobbyReply>, &Lobby::onLobbyReply, this ),
                                                                                  NetIdempotencyKey::create() );
    }

    void HubOnlineFlow::Lobby::requestStartLobby( OnlineSessionSubsystem& session )
    {
        MatchmakingIDRequest request;
        request._id = _lobby._lobbyID;
        (void)session.get<MatchmakingClient>().call<MatchmakingLobbyStartMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingLobbyReply>, &Lobby::onLobbyReply, this ),
                                                                                  NetIdempotencyKey::create() );
    }

    void HubOnlineFlow::Lobby::requestLeaveLobby( OnlineSessionSubsystem& session )
    {
        _lobbyMinigame = hashed_string{};
        MatchmakingIDRequest request;
        request._id = _lobby._lobbyID;
        (void)session.get<MatchmakingClient>().call<MatchmakingLobbyLeaveMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingLobbyReply>, &Lobby::onLobbyReply, this ),
                                                                                  NetIdempotencyKey::create() );
    }

    void HubOnlineFlow::Lobby::onLobbyList( const OnlineResult<MatchmakingLobbyListReply>& result )
    {
        OnlineSessionSubsystem* const pSession  = GameInstanceSubsystem::findSubsystem<OnlineSessionSubsystem>();
        const bool                    bHasLobby = result.isOk() && result._reply._listLobby.empty() == false;
        if ( bHasLobby == false || pSession == nullptr )
        {
            _lastLobbyResult = MatchmakingServiceResult::fromReply( result._errorCode, MatchmakingResult::NotInLobby );
            SW_LOG_WARNING_ID( "Hub.LobbyNotFound", "[Hub] no lobby to join (error %#)", result._errorCode );
            return;
        }
        requestJoinLobby( *pSession, result._reply._listLobby.front()._lobbyID, _lobbyMinigame.view() );
    }

    void HubOnlineFlow::Lobby::requestJoinLobby( OnlineSessionSubsystem& session, uint64 lobbyID, string_view minigame )
    {
        _lobbyMinigame = hashed_string( minigame );
        MatchmakingIDRequest request;
        request._id = lobbyID;
        (void)session.get<MatchmakingClient>().call<MatchmakingLobbyJoinMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingLobbyReply>, &Lobby::onLobbyReply, this ),
                                                                                 NetIdempotencyKey::create() );
    }

    void HubOnlineFlow::Lobby::requestLobbyList( OnlineSessionSubsystem& session, string_view modeID )
    {
        MatchmakingModeRequest request;
        request._modeID = string( modeID );
        (void)session.get<MatchmakingClient>().call<MatchmakingLobbyListMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingLobbyListReply>, &Lobby::onOpenLobbies, this ) );
    }

    void HubOnlineFlow::Lobby::onOpenLobbies( const OnlineResult<MatchmakingLobbyListReply>& result )
    {
        // 받지 못하면 낡은 목록을 새것처럼 보이지 않게 비운다
        _listOpenLobby = result.isOk() ? result._reply._listLobby : vector<LobbySnapshot>{};
        ++_lobbyRevision;
    }

    void HubOnlineFlow::Lobby::onLobbyReply( const OnlineResult<MatchmakingLobbyReply>& result )
    {
        _lastLobbyResult = MatchmakingServiceResult::fromReply( result._errorCode, result._reply._result );
        ++_lobbyRevision; // 거절도 창구가 다시 그린다
        if ( result.isOk() == false )
        {
            SW_LOG_INFO_ID( "Hub.LobbyRefused", "[Hub] lobby call refused (error %#, result %#)", result._errorCode, static_cast<int32>( result._reply._result ) );
            return;
        }
        applyLobby( result._reply._lobby );
    }

    void HubOnlineFlow::Lobby::pollLobby( OnlineSessionSubsystem& session )
    {
        MatchmakingClient* const pMatchmaking = session.find<MatchmakingClient>();
        if ( pMatchmaking == nullptr || pMatchmaking->makeLobbyPoller().claim( _lobbyToken ) == false )
            return;
        _listLobbyScratch.clear();
        pMatchmaking->makeLobbyPoller().takeAll( _lobbyToken, _listLobbyScratch );
        for ( const LobbySnapshot& lobby : _listLobbyScratch )
        {
            applyLobby( lobby );
        }
    }

    void HubOnlineFlow::Lobby::applyLobby( const LobbySnapshot& lobby )
    {
        const OnlineSessionSubsystem* const pSession = GameInstanceSubsystem::findSubsystem<OnlineSessionSubsystem>();
        const AccountClient* const          pAccount = pSession != nullptr ? pSession->find<AccountClient>() : nullptr;
        if ( pAccount == nullptr )
            return;
        ++_lobbyRevision;
        if ( lobby.hasMember( pAccount->getIdentity()._accountID ) )
        {
            const bool bEntered = _lobby._lobbyID != lobby._lobbyID;
            _lobby              = lobby;
            if ( bEntered )
            {
                _lobbyRemovedReason = KickReason::None;
                SW_LOG_INFO_ID( "Hub.LobbyEntered", "[Hub] entered lobby %#", lobby._lobbyID );
            }
            return;
        }
        if ( _lobby._lobbyID != lobby._lobbyID )
            return; // 앞서 떠난 로비의 늦은 알림
        _lobby              = LobbySnapshot{};
        _lobbyRemovedReason = lobby._removedReason;
        if ( lobby._removedReason != KickReason::None )
        {
            _lobbyMinigame = hashed_string{}; // 내보내진 로비의 경기로 옮기지 않는다
            HubOnlineFlowInternal::showRemovalNotification( lobby._removedReason );
        }
        SW_LOG_INFO_ID( "Hub.LobbyRemoved", "[Hub] removed from lobby %# (reason %#)", lobby._lobbyID, EnumNameCache::getEnumName( lobby._removedReason ) );
    }

    void HubOnlineFlow::Lobby::clear()
    {
        _lobby              = LobbySnapshot{};
        _lobbyRemovedReason = KickReason::None;
        _lastLobbyResult    = MatchmakingServiceResult{ MatchmakingResult::Ok };
        _listOpenLobby.clear();
        ++_lobbyRevision;
        clearMinigame();
    }

    bool HubOnlineFlow::MatchSession::requestMatch( const MinigameDef& definition )
    {
        OnlineSessionSubsystem* const pSession = GameInstanceSubsystem::findSubsystem<OnlineSessionSubsystem>();
        const AccountClient* const    pAccount = pSession != nullptr ? pSession->find<AccountClient>() : nullptr;
        if ( pAccount == nullptr || pAccount->isLoggedIn() == false )
        {
            SW_LOG_WARNING_ID( "Hub.MatchNeedsLogin", "[Hub] match '%#' needs an online login - the player stays in the hub", definition._name.c_str() );
            return false;
        }
        if ( canLeaveForMatch( *pSession, definition._name.c_str() ) == false )
            return false;
        const string& region = pSession->getGameSettings()._onlineRegion;
        if ( validateSetting( region, "onlineRegion" ) == false )
            return false;
        _matchMinigame = definition._name;
        // 방 설정을 바꿨으면 대기열 대신 방(로비)을 만든다 — 설정 없는 판은 남과 섞는 대기열 그대로다.
        const vector<LobbySetting> listSetting = definition._roomMode.empty() ? vector<LobbySetting>{} : HubOnlineFlowInternal::readRoomSettings();
        if ( listSetting.empty() == false )
        {
            _matchState = HubMatchState::RoomQueued;
            _lobby.clearMinigame(); // 새 방이 앞서 든 로비를 대신한다
            LobbySnapshot lobby;
            lobby._name           = string( definition._name.view() );
            lobby._modeID         = definition._roomMode;
            lobby._maxMemberCount = PartyLobbyLimit::kMinLobbySize;
            lobby._listSetting    = listSetting;
            (void)pSession->get<MatchmakingClient>().call<MatchmakingLobbyCreateMethod>( lobby, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingLobbyReply>, &MatchSession::onRoomLobbyCreated, this ) );
            return true;
        }
        _matchState = HubMatchState::Queued;
        MatchmakingModeRequest request;
        request._modeID = definition._matchMode;
        request._region = region;
        (void)pSession->get<MatchmakingClient>().call<MatchmakingQueueJoinMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingTicketReply>, &MatchSession::onQueueJoined, this ) );
        return true;
    }

    bool HubOnlineFlow::MatchSession::canLeaveForMatch( OnlineSessionSubsystem& session, string_view minigame ) const
    {
        const string minigameName{ minigame };
        if ( _matchState != HubMatchState::None )
        {
            SW_LOG_WARNING_ID( "Hub.MatchBusy", "[Hub] match '%#' is refused - another match is queued or running (step %#)", minigameName.c_str(), static_cast<int32>( _matchState ) );
            return false;
        }
        const NetSessionSubsystem& netSession = GameInstanceSubsystem::getSubsystem<NetSessionSubsystem>();
        if ( netSession.getRole() == NetSessionRole::Server )
        {
            SW_LOG_WARNING_ID( "Hub.MatchHostCannotLeave", "[Hub] match '%#' is refused - this process hosts the session its players are in", minigameName.c_str() );
            return false;
        }
        const bool bTicketHub = netSession.getRole() == NetSessionRole::Client && netSession.isTicketBound();
        if ( bTicketHub && session.getGameSettings()._onlineHubServerID.empty() )
        {
            // 돌아올 길 없이 허브를 떠나지 않는다 — 티켓은 되쓰지 않으므로 허브 서버 이름이 있어야 새 티켓을 청한다.
            SW_LOG_ERROR_ID( "Hub.MatchNoHubServerID", "[Hub] match '%#' is refused - GameSettings onlineHubServerID is empty, the client could not return to the hub server", minigameName.c_str() );
            return false;
        }
        return true;
    }

    void HubOnlineFlow::MatchSession::onRoomLobbyCreated( const OnlineResult<MatchmakingLobbyReply>& result )
    {
        _lobby.onLobbyReply( result ); // 든 로비가 만든 방이 된다
        OnlineSessionSubsystem* const pSession = GameInstanceSubsystem::findSubsystem<OnlineSessionSubsystem>();
        if ( result.isOk() == false || pSession == nullptr )
        {
            failRoomMatch( result );
            return;
        }
        MatchmakingIDRequest request;
        request._id = result._reply._lobby._lobbyID;
        (void)pSession->get<MatchmakingClient>().call<MatchmakingLobbyStartMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingLobbyReply>, &MatchSession::onRoomLobbyStarted, this ) );
    }

    void HubOnlineFlow::MatchSession::onRoomLobbyStarted( const OnlineResult<MatchmakingLobbyReply>& result )
    {
        _lobby.onLobbyReply( result );
        if ( result.isOk() )
        {
            SW_LOG_INFO_ID( "Hub.OnlineRoomStarted", "[Hub] online room started (lobby %#)", result._reply._lobby._lobbyID );
            return;
        }
        if ( OnlineSessionSubsystem* const pSession = GameInstanceSubsystem::findSubsystem<OnlineSessionSubsystem>() )
            _lobby.requestLeaveLobby( *pSession ); // 시작하지 못한 방을 남기지 않는다
        failRoomMatch( result );
    }

    void HubOnlineFlow::MatchSession::failRoomMatch( const OnlineResult<MatchmakingLobbyReply>& result )
    {
        SW_LOG_WARNING_ID( "Hub.OnlineRoomFailed", "[Hub] online room failed (error %#, result %#)", result._errorCode, static_cast<int32>( result._reply._result ) );
        if ( _matchState == HubMatchState::RoomQueued )
            clearMatch();
    }

    void HubOnlineFlow::MatchSession::onQueueJoined( const OnlineResult<MatchmakingTicketReply>& result )
    {
        _lastQueueResult = MatchmakingServiceResult::fromReply( result._errorCode, result._reply._result );
        if ( result._errorCode == OnlineError::kOk && result._reply._result == MatchmakingResult::ModeClosed )
        {
            SW_LOG_INFO_ID( "Hub.OnlineQueueClosed", "[Hub] 일정 이벤트가 열려 있지 않아 이 매칭 모드는 줄을 받지 않는다" );
            if ( _matchState == HubMatchState::Queued )
                clearMatch();
            return;
        }
        if ( result.isOk() )
        {
            SW_LOG_INFO_ID( "Hub.OnlineQueued", "[Hub] online queue joined (ticket %#)", result._reply._ticketID );
            if ( _matchState == HubMatchState::Queued )
                _queueTicketID = result._reply._ticketID;
            return;
        }
        SW_LOG_WARNING_ID( "Hub.OnlineQueueFailed", "[Hub] online queue join failed (error %#, result %#)", result._errorCode, static_cast<int32>( result._reply._result ) );
        if ( _matchState == HubMatchState::Queued )
            clearMatch();
    }

    void HubOnlineFlow::MatchSession::pollMatches( OnlineSessionSubsystem& session )
    {
        MatchmakingClient* const pMatchmaking = session.find<MatchmakingClient>();
        if ( pMatchmaking == nullptr || pMatchmaking->makeMatchPoller().claim( _matchToken ) == false )
            return;
        _listAssignmentScratch.clear();
        pMatchmaking->makeMatchPoller().takeAll( _matchToken, _listAssignmentScratch );
        for ( const MatchAssignment& assignment : _listAssignmentScratch )
        {
            // 로비 경기의 배정은 티켓이 없다. 기다리는 배정은 줄 서기면 지금 줄의 티켓이고 방 설정 판이면 로비 경기다 — 서로의 것이나 지난 줄의 늦은 결과로 읽지 않는다
            const bool bLobbyMatch = assignment._ticketID == 0;
            const bool bAwaited    = bLobbyMatch ? _matchState == HubMatchState::RoomQueued : _matchState == HubMatchState::Queued && assignment.isForTicket( _queueTicketID );
            if ( bAwaited && bLobbyMatch )
                _lobby.requestLeaveLobby( session ); // 방 설정 판의 방은 배정 결과가 오면 일이 끝난다
            if ( assignment._result == MatchQueueResult::Cancelled )
            {
                // 본인이 줄에서 빠졌거나 파티가 바뀌었다 — 매칭 실패가 아니다
                SW_LOG_INFO_ID( "Hub.OnlineQueueLeft", "[Hub] 매칭 대기열에서 빠졌다(티켓 %#)", assignment._ticketID );
                if ( bAwaited )
                    clearMatch();
                continue;
            }
            if ( assignment._result != MatchQueueResult::Found )
            {
                SW_LOG_WARNING_ID( "Hub.OnlineMatchNotFound", "[Hub] online match not found (result %#)", static_cast<int32>( assignment._result ) );
                if ( bAwaited )
                    clearMatch();
                continue;
            }
            SW_LOG_INFO_ID( "Hub.OnlineMatchFound", "[Hub] online match found (match %#, mode %#, server %#:%#)", assignment._matchID, assignment._modeID.c_str(),
                            assignment._address.c_str(), assignment._port );
            if ( bAwaited == false )
            {
                // 기다리지 않은 배정은 손으로 만들거나 들어간 로비의 경기만 그 로비의 미니게임으로 옮긴다. 줄 배정(다시 연결 뒤 늦게 온 것)은 옮기지 않는다
                const bool bFromMyLobby = bLobbyMatch && _lobby.getMinigame().empty() == false;
                if ( bFromMyLobby == false || canLeaveForMatch( session, _lobby.getMinigame().c_str() ) == false )
                    continue;
                _matchMinigame = _lobby.getMinigame();
                _lobby.clearMinigame();
            }
            _assignment = assignment;
            startMatch( session );
        }
    }

    void HubOnlineFlow::MatchSession::startMatch( OnlineSessionSubsystem& session )
    {
        const NetSessionSubsystem& netSession = GameInstanceSubsystem::getSubsystem<NetSessionSubsystem>();
        const bool                 bInHub     = netSession.getRole() == NetSessionRole::Client;
        _hubAddress                           = bInHub ? netSession.getServerAddress() : NetAddress{}; // 혼자 하는 허브면 돌아갈 세션이 없다
        _bHubTicket                           = bInHub && netSession.isTicketBound() ? SW_TRUE : SW_FALSE;
        _matchRetryCount                      = 0;
        requestMatchTicket( session );
    }

    void HubOnlineFlow::MatchSession::requestMatchTicket( OnlineSessionSubsystem& session )
    {
        _matchState = HubMatchState::MatchTicket;
        (void)session.get<AccountClient>().issueGameTicket( ServiceKeyUtil::makeHex64( _assignment._serverID ) );
    }

    bool HubOnlineFlow::MatchSession::requestJoinHub( OnlineSessionSubsystem& session, const NetAddress& address )
    {
        const bool bCanJoin = session.getGameSettings()._onlineHubServerID.empty() == false && _matchState == HubMatchState::None;
        if ( bCanJoin == false || address.isValid() == false )
        {
            SW_LOG_WARNING_ID( "Hub.JoinRefused", "[Hub] joining the hub %# is refused - it needs GameSettings onlineHubServerID, a valid address and no running match", address.toString() );
            return false;
        }
        _hubAddress = address;
        _bHubTicket = SW_TRUE;
        _matchState = HubMatchState::HubTicket;
        (void)session.get<AccountClient>().issueGameTicket( session.getGameSettings()._onlineHubServerID );
        return true;
    }

    void HubOnlineFlow::MatchSession::onGameTicket( const NetGameTicket& ticket )
    {
        const bool bMatch = _matchState == HubMatchState::MatchTicket;
        if ( bMatch == false && _matchState != HubMatchState::HubTicket )
            return; // 매치와 상관없는 티켓(개발 명령)이다
        // 세션을 여는 것은 앞 세션(허브)을 닫는 일이다 — 링크를 먼저 떼고 한 프레임을 돌려, 씬의 컴포넌트가 앞 세션의 처리기를 내린 뒤에 연다(`update`).
        HubOnlineFlowInternal::detachSceneNetLink();
        _pendingTicket = ticket;
    }

    void HubOnlineFlow::MatchSession::openTicketSession( OnlineSessionSubsystem& session )
    {
        if ( _pendingTicket.has_value() == false )
            return;
        const bool bMatch = _matchState == HubMatchState::MatchTicket;
        // 허브 세션은 지금 씬에 걸린다. 씬을 옮기는 중(잃은 서버의 월드에서 세션 전 자리로 돌아가는 길)이면 그 씬이 선 뒤에 연다 —
        // 먼저 열면 돌아갈 자리의 복원이 열린 세션 때문에 거절돼 혼자 하던 진행을 잃는다(`SaveGameSubsystem.LoadInNetSession`).
        if ( bMatch == false && GameInstanceSubsystem::getSubsystem<GameSceneSubsystem>().isTraveling() )
            return;
        const NetGameTicket ticket = std::move( *_pendingTicket );
        _pendingTicket             = nullopt;
        NetAddress address         = _hubAddress;
        if ( bMatch && NetAddress::parse( _assignment._address, _assignment._port, address ) == false )
        {
            SW_LOG_ERROR_ID( "Hub.MatchAddressInvalid", "[Hub] match %# names the server '%#:%#', which is not an address - returning to the hub", _assignment._matchID,
                             _assignment._address.c_str(), _assignment._port );
            reconnectHub( session );
            return;
        }
        NetSessionSubsystem&  netSession = GameInstanceSubsystem::getSubsystem<NetSessionSubsystem>();
        NetConnectCredentials credentials;
        AccountClient::makeConnectCredentials( ticket, credentials );
        const optional<NetSessionParams> params  = NetSessionParams::tryMakeTicketClient( address, credentials, netSession.getConnectSecurity() );
        const bool                       bOpened = params.has_value() && netSession.initialize( *params );
        if ( bOpened == false )
            SW_LOG_ERROR_ID( "Hub.SessionNotOpened", "[Hub] the session with %# could not be opened (see the messages above)", address.toString() );
        if ( bMatch )
        {
            // 매치 서버에 붙은 뒤에 허브 씬을 떠난다 — 링크는 그때 다음 씬에만 건다(허브 씬의 컴포넌트가 매치 세션에 붙지 않는다).
            if ( bOpened )
                _matchState = HubMatchState::MatchConnect;
            else
                reconnectHub( session );
            return;
        }
        if ( bOpened == false )
        {
            leaveHub();
            return;
        }
        GameInstanceSubsystem::getSubsystem<SceneSubsystem>().setNetContext( netSession.makeNetLink() );
        clearMatch(); // 허브로 돌아왔다
    }

    void HubOnlineFlow::MatchSession::onGameTicketRefused( OnlineSessionSubsystem& session )
    {
        if ( _matchState == HubMatchState::MatchTicket )
        {
            if ( _matchRetryCount == 0 )
                clearMatch(); // 아직 허브를 떠나지 않았다
            else
                reconnectHub( session );
        }
        else if ( _matchState == HubMatchState::HubTicket )
        {
            SW_LOG_ERROR_ID( "Hub.TicketRefused", "[Hub] the hub server ticket was refused - the player leaves the server's hub" );
            leaveHub();
        }
    }

    void HubOnlineFlow::MatchSession::updateMatchConnect( OnlineSessionSubsystem& session )
    {
        if ( _matchState != HubMatchState::MatchConnect )
            return;
        NetSessionSubsystem& netSession = GameInstanceSubsystem::getSubsystem<NetSessionSubsystem>();
        if ( netSession.getConnectedCount() == 0 )
        {
            if ( netSession.hasConnectFailed() == false )
                return; // 붙는 중이다
            // 배정 알림은 매치 서버가 명단을 읽기 전에 올 수 있다. 서버는 모르는 계정을 거절하고 그때 명단을 읽으므로(`MatchServerRoster::isAccepted`) 다시 붙는다. 티켓은 되쓰지 않는다.
            const bool bRefused = netSession.getLostReason().value_or( NetDisconnectReason::Timeout ) == NetDisconnectReason::AuthenticationFailed;
            if ( bRefused && _matchRetryCount < session.getGameSettings()._onlineRequestRetryLimit )
            {
                ++_matchRetryCount;
                SW_LOG_INFO_ID( "Hub.MatchConnectRetried", "[Hub] the server of match %# refused the ticket - asking for a new one (retry %#)", _assignment._matchID, _matchRetryCount );
                requestMatchTicket( session );
                return;
            }
            SW_LOG_WARNING_ID( "Hub.MatchNotConnected", "[Hub] the server of match %# could not be reached - returning to the hub", _assignment._matchID );
            reconnectHub( session );
            return;
        }
        GameInstanceSubsystem::getSubsystem<SceneSubsystem>().setNextSceneNetLink( netSession.makeNetLink() ); // 매치 씬이 받는다
        _matchState = HubMatchState::Playing;
        if ( GameInstanceSubsystem::getSubsystem<MinigameSubsystem>().enterMatch( _matchMinigame.view(), _assignment._matchID ) )
            return;
        SW_LOG_ERROR_ID( "Hub.MatchNotEntered", "[Hub] match %# could not be entered (see the messages above) - returning to the hub session", _assignment._matchID );
        reconnectHub( session );
    }

    void HubOnlineFlow::MatchSession::updateMatchExit( OnlineSessionSubsystem& session )
    {
        MinigameSubsystem& minigames = GameInstanceSubsystem::getSubsystem<MinigameSubsystem>();
        const bool         bPlaying  = _matchState == HubMatchState::Playing;
        // 판 도중 서버를 잃었다(서버가 내려감 · 시간 초과) — 남은 화면에 세워 두지 않고 나온다. 들어가는 · 나오는 중이면 끝난 뒤에 본다.
        const bool bLost = bPlaying && minigames.getStack().findMatchID() != 0 && minigames.isEntering() == false && minigames.isLeaving() == false &&
                           GameInstanceSubsystem::getSubsystem<NetSessionSubsystem>().getConnectedCount() == 0;
        if ( bLost )
            (void)minigames.leave( hashed_string( kResultDisconnected ) ); // 실패는 leave 가 알렸다
        if ( bPlaying && minigames.getStack().findMatchID() == 0 )
        {
            // 나갔다(판 끝 · 나가기 · 장치 밖 씬 이동). 곧 서는 허브 씬이 매치 세션에 붙지 않게 링크를 먼저 뗀다 — 세션은 매치 씬이 내려간 뒤에 닫는다.
            HubOnlineFlowInternal::detachSceneNetLink();
            _matchState = HubMatchState::Leaving;
        }
        if ( _matchState == HubMatchState::Leaving && minigames.isLeaving() == false )
        {
            if ( _sessionKick.consumeRemoval() ) // 매치에서 내보내진 것은 허브 접속을 막지 않는다
                HubOnlineFlowInternal::showRemovalNotification( _sessionKick.getRemovedReason() );
            reconnectHub( session );
        }
    }

    bool HubOnlineFlow::MatchSession::canReturnToHub( OnlineSessionSubsystem& session ) const
    {
        const AccountClient* const pAccount = session.find<AccountClient>();
        const GameSettings&        settings = session.getGameSettings();
        return settings._onlineHubReconnect > Duration::zero() &&
               ( _bHubTicket == SW_FALSE || ( pAccount != nullptr && pAccount->isLoggedIn() && settings._onlineHubServerID.empty() == false ) );
    }

    void HubOnlineFlow::MatchSession::leaveHub()
    {
        HubOnlineFlowInternal::detachSceneNetLink();
        _bReconnectHub     = SW_FALSE;
        _reconnectDeadline = MonotonicNanoseconds{};
        _matchState        = HubMatchState::HubLost;
    }

    void HubOnlineFlow::MatchSession::updateHubLoss( OnlineSessionSubsystem& session, GameInstance& instance )
    {
        NetSessionSubsystem& netSession = GameInstanceSubsystem::getSubsystem<NetSessionSubsystem>();
        if ( _matchState == HubMatchState::HubLost )
        {
            if ( _bReconnectHub == SW_TRUE )
            {
                reconnectHub( session );
                return;
            }
            netSession.shutdown();
            clearMatch();
            instance.leaveServerWorld(); // 서버의 사본에 남지 않는다 — 혼자 하던 자리(없으면 입구)로
            return;
        }
        // 미니게임 안이면 허브 씬으로 돌아온 뒤에 본다 — 다시 건 링크가 혼자 하는 미니게임 씬에 닿지 않게.
        const MinigameSubsystem& minigames    = GameInstanceSubsystem::getSubsystem<MinigameSubsystem>();
        const bool               bInHub       = _matchState == HubMatchState::None && minigames.getStack().isEmpty() && minigames.isEntering() == false && minigames.isLeaving() == false;
        const bool               bSessionLeft = netSession.getRole() == NetSessionRole::None && _matchState == HubMatchState::None;
        if ( netSession.getConnectedCount() > 0 || bSessionLeft )
            _reconnectDeadline = MonotonicNanoseconds{}; // 다시 붙었거나 세션을 떠났다
        if ( bInHub == false || netSession.getRole() != NetSessionRole::Client )
            return;
        // 시간 초과는 세션이 되풀이해 시도한다 — 다시 붙는 길에는 한도가 있다(서버의 사본에 끝없이 세워 두지 않는다).
        const bool bReconnectExpired = _reconnectDeadline != MonotonicNanoseconds{} && GameInstanceSubsystem::getSubsystem<DeterministicRunSubsystem>().getClock().now() >= _reconnectDeadline;
        if ( netSession.getLostReason().has_value() == false && bReconnectExpired == false )
            return;
        if ( _sessionKick.consumeRemoval() )
        {
            SW_LOG_INFO_ID( "Hub.RemovedFromServer", "[Hub] removed from the hub server session - it is not joined again and the player leaves the server's hub" );
            HubOnlineFlowInternal::showRemovalNotification( _sessionKick.getRemovedReason() );
            leaveHub();
            return;
        }
        const NetDisconnectReason   reason = netSession.getLostReason().value_or( NetDisconnectReason::Timeout );
        NetShutdownNotification     received;
        optional<NetShutdownReason> shutdownReason;
        if ( netSession.tryGetShutdownNotification( received ) )
            shutdownReason = received._reason;
        _hubAddress    = netSession.getServerAddress();
        _bHubTicket    = netSession.isTicketBound() ? SW_TRUE : SW_FALSE;
        _bReconnectHub = bReconnectExpired == false && shouldReconnectHub( reason, shutdownReason ) && canReturnToHub( session ) ? SW_TRUE : SW_FALSE;
        SW_LOG_WARNING_ID( "Hub.ServerLost", "[Hub] lost the hub server (%#) - %#", EnumNameCache::getEnumName( reason ),
                           _bReconnectHub == SW_TRUE ? "joining it again" : "the player leaves the server's hub" );
        if ( _bReconnectHub == SW_FALSE )
        {
            leaveHub();
            return;
        }
        _matchState = HubMatchState::HubLost;
        HubOnlineFlowInternal::detachSceneNetLink(); // 씬의 처리기가 내려간 뒤(다음 프레임)에 세션을 닫는다
    }

    void HubOnlineFlow::MatchSession::reconnectHub( OnlineSessionSubsystem& session )
    {
        NetSessionSubsystem& netSession = GameInstanceSubsystem::getSubsystem<NetSessionSubsystem>();
        HubOnlineFlowInternal::detachSceneNetLink();
        netSession.shutdown();
        if ( _hubAddress.isValid() == false )
        {
            clearMatch(); // 혼자 하는 허브다
            return;
        }
        if ( canReturnToHub( session ) == false )
        {
            SW_LOG_WARNING_ID( "Hub.RejoinNoAccount", "[Hub] the hub server is not joined again (no login for its ticket, or GameSettings onlineHubServerID / onlineHubReconnect is not set) - the player leaves the server's hub" );
            leaveHub();
            return;
        }
        if ( _reconnectDeadline == MonotonicNanoseconds{} )
            _reconnectDeadline = GameInstanceSubsystem::getSubsystem<DeterministicRunSubsystem>().getClock().now() + session.getGameSettings()._onlineHubReconnect;
        if ( _bHubTicket == SW_TRUE )
        {
            _matchState = HubMatchState::HubTicket;
            (void)session.get<AccountClient>().issueGameTicket( session.getGameSettings()._onlineHubServerID );
            return;
        }
        NetSessionParams params;
        params._role          = NetSessionRole::Client;
        params._serverAddress = _hubAddress;
        if ( netSession.initialize( params ) == false )
        {
            SW_LOG_ERROR_ID( "Hub.SessionNotOpened", "[Hub] the session with %# could not be opened (see the messages above)", _hubAddress.toString() );
            leaveHub();
            return;
        }
        GameInstanceSubsystem::getSubsystem<SceneSubsystem>().setNetContext( netSession.makeNetLink() );
        clearMatch();
    }

    void HubOnlineFlow::MatchSession::clearWaiting()
    {
        const bool bWaiting = _matchState == HubMatchState::Queued || _matchState == HubMatchState::RoomQueued;
        if ( bWaiting )
            clearMatch(); // 앞 계정의 줄 · 방의 배정은 오지 않는다
    }

    void HubOnlineFlow::MatchSession::clearMatch()
    {
        _matchState      = HubMatchState::None;
        _pendingTicket   = nullopt;
        _queueTicketID   = 0;
        _matchRetryCount = 0;
        _matchMinigame   = hashed_string{};
        _hubAddress      = NetAddress{};
        _bHubTicket      = SW_FALSE;
        _bReconnectHub   = SW_FALSE;
    }

    void HubOnlineFlow::Social::requestFriend( OnlineSessionSubsystem& session, string_view displayName )
    {
        SocialTextRequest request;
        request._text = string( displayName );
        (void)session.get<SocialClient>().call<SocialRequestFriendByNameMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<SocialLinkReply>, &Social::onFriendRequested, this ),
                                                                                 NetIdempotencyKey::create() );
    }

    void HubOnlineFlow::Social::requestAcceptFriends( OnlineSessionSubsystem& session )
    {
        (void)session.get<SocialClient>().call<SocialListLinksMethod>( SW_DELEGATE_METHOD( OnlineReplyDelegate<SocialLinksReply>, &Social::onLinksToAccept, this ) );
    }

    void HubOnlineFlow::Social::onFriendRequested( const OnlineResult<SocialLinkReply>& result )
    {
        if ( result.isOk() )
        {
            SW_LOG_INFO_ID( "Hub.FriendRequested", "[Hub] friend request sent" );
            return;
        }
        ++_socialRefusedCount;
        SW_LOG_INFO_ID( "Hub.FriendRefused", "[Hub] friend request refused (error %#, result %#)", result._errorCode, static_cast<int32>( result._reply._result ) );
    }

    void HubOnlineFlow::Social::onLinksToAccept( const OnlineResult<SocialLinksReply>& result )
    {
        OnlineSessionSubsystem* const pSession = GameInstanceSubsystem::findSubsystem<OnlineSessionSubsystem>();
        if ( result.isOk() == false || pSession == nullptr )
            return;
        for ( const SocialLink& link : result._reply._listLink )
        {
            if ( link._state != SocialLinkState::Incoming )
                continue;
            SocialRespondRequest request;
            request._otherID = link._otherID;
            request._bAccept = SW_TRUE;
            (void)pSession->get<SocialClient>().call<SocialRespondFriendMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<SocialLinkReply>, &Social::onFriendAnswered, this ),
                                                                                 NetIdempotencyKey::create() );
        }
    }

    void HubOnlineFlow::Social::onFriendAnswered( const OnlineResult<SocialLinkReply>& result )
    {
        if ( result.isOk() )
            SW_LOG_INFO_ID( "Hub.FriendAccepted", "[Hub] friend request accepted" );
        else
            SW_LOG_WARNING_ID( "Hub.FriendAcceptFailed", "[Hub] accepting a friend failed (error %#, result %#)", result._errorCode, static_cast<int32>( result._reply._result ) );
    }

    void HubOnlineFlow::Social::updatePeople( OnlineSessionSubsystem& session )
    {
        SocialClient* const pSocial = session.find<SocialClient>();
        if ( pSocial == nullptr )
            return;
        if ( _bFriendsBound == SW_FALSE )
            _bFriendsBound = _friends.initialize( pSocial ) ? SW_TRUE : SW_FALSE;
        if ( _bFriendsBound == SW_TRUE )
            _friends.update();
        if ( _friends.getState() == AsyncLoadState::Ready && _friends.getRevision() != _shownFriendRevision )
        {
            _shownFriendRevision = _friends.getRevision();
            SW_LOG_INFO_ID( "Hub.FriendList", "[Hub] friend list: %# friends, %# pending requests", static_cast<uint32>( _friends.getEntries().size() ), _friends.getPendingRequestCount() );
        }
        _guildModel.setAccountID( session.get<AccountClient>().getIdentity()._accountID );
        TradeClient* const pTrade = session.find<TradeClient>();
        if ( pTrade == nullptr )
            return;
        pTrade->setAccountID( session.get<AccountClient>().getIdentity()._accountID );
        _listTradeReplyScratch.clear();
        _listTradeUpdateScratch.clear();
        (void)pTrade->pollReplies( _listTradeReplyScratch );
        (void)pTrade->pollUpdates( _listTradeUpdateScratch );
        for ( const TradeClientReply& reply : _listTradeReplyScratch )
        {
            if ( reply._errorCode == OnlineError::kOk && reply._result == TradeResult::Ok )
                continue;
            ++_socialRefusedCount;
            _lastTradeRefusal = TradeServiceResult::fromReply( reply._errorCode, reply._result );
            SW_LOG_INFO_ID( "Hub.TradeRefused", "[Hub] trade call refused (error %#, result %#)", reply._errorCode, static_cast<int32>( reply._result ) );
        }
        for ( const TradeClientUpdate& update : _listTradeUpdateScratch )
        {
            SW_LOG_INFO_ID( "Hub.TradeChanged", "[Hub] trade %# is %#", update._snapshot._tradeID, EnumNameCache::getEnumName( update._snapshot._state ) );
            if ( update._snapshot._state == TradeState::Settled )
                ++_tradeSettledCount;
        }
    }

    void HubOnlineFlow::Mailbox::requestMailList( OnlineSessionSubsystem& session )
    {
        (void)session.get<MailboxClient>().call<MailboxListMethod>( MailboxListRequest{}, SW_DELEGATE_METHOD( OnlineReplyDelegate<MailboxListReply>, &Mailbox::onMailList, this ) );
    }

    void HubOnlineFlow::Mailbox::onMailList( const OnlineResult<MailboxListReply>& result )
    {
        ++_mailListCount;
        if ( result.isOk() )
            SW_LOG_INFO_ID( "Hub.OnlineMailList", "[Hub] online mail list: %# mails", result._reply._listMail.size() );
        else if ( result._bConnectionLost == SW_FALSE ) // 새 우편마다 스스로 다시 읽는 목록이다. 로그아웃이 날아가던 읽기를 끊는 것은 정상이다
            SW_LOG_WARNING_ID( "Hub.OnlineMailListFailed", "[Hub] online mail list failed (error %#)", result._errorCode );
    }

    uint64 HubOnlineFlow::Mailbox::computeReplyRevision() const
    {
        const int32 parcel = _parcelSentCount + _parcelClaimedCount + _parcelReturnedCount + _parcelRefusedCount;
        const int32 other  = _stashDoneCount + _stashRefusedCount + _mailListCount;
        return static_cast<uint64>( parcel ) + static_cast<uint64>( other );
    }

    void HubOnlineFlow::Mailbox::requestClaimAll( OnlineSessionSubsystem& session )
    {
        (void)session.get<MailboxClient>().call<MailboxClaimAllMethod>( SW_DELEGATE_METHOD( OnlineReplyDelegate<MailboxClaimReply>, &Mailbox::onClaimAll, this ) );
    }

    void HubOnlineFlow::Mailbox::onClaimAll( const OnlineResult<MailboxClaimReply>& result )
    {
        if ( result.isOk() == false )
            SW_LOG_WARNING_ID( "Hub.OnlineClaimFailed", "[Hub] online mail claim failed (error %#, result %#)", result._errorCode, static_cast<int32>( result._reply._result ) );
    }

    void HubOnlineFlow::Mailbox::updateMail( OnlineSessionSubsystem& session )
    {
        MailboxClient* const pMailbox = session.find<MailboxClient>();
        if ( pMailbox == nullptr || pMailbox->makeNewMailPoller().claim( _mailToken ) == false )
            return;
        _listNewMailScratch.clear();
        pMailbox->makeNewMailPoller().takeAll( _mailToken, _listNewMailScratch );
        if ( _listNewMailScratch.empty() == false )
            requestMailList( session );
    }

    void HubOnlineFlow::Mailbox::requestSendParcel( OnlineSessionSubsystem& session, string_view recipientName, int64 amount, bool bCashOnDelivery )
    {
        const string& currency = session.getGameSettings()._onlineSoftCurrency;
        if ( validateSetting( currency, "onlineSoftCurrency" ) == false )
            return;
        MailboxParcelRequest request;
        request._recipientName = string( recipientName );
        request._listAttachment.push_back( LedgerAssetAmount{ LedgerAssetID::parseOrEmpty( currency ), amount } ); // 규칙 밖 설정은 서버가 거절한다
        request._bCashOnDelivery = bCashOnDelivery ? SW_TRUE : SW_FALSE;
        (void)session.get<MailboxClient>().call<MailboxSendParcelMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MailboxParcelReply>, &Mailbox::onParcelSent, this ) );
    }

    void HubOnlineFlow::Mailbox::onParcelSent( const OnlineResult<MailboxParcelReply>& result )
    {
        if ( result.isOk() && result._reply._result == MailboxResult::Ok )
        {
            ++_parcelSentCount;
            return;
        }
        ++_parcelRefusedCount;
        SW_LOG_INFO_ID( "Hub.OnlineParcelRefused", "[Hub] parcel refused (error %#, result %#)", result._errorCode, static_cast<int32>( result._reply._result ) );
    }

    const MailView* HubOnlineFlow::Mailbox::findCachedParcel( OnlineSessionSubsystem& session )
    {
        for ( const MailView& mail : session.get<MailboxClient>().getMails() )
        {
            if ( mail._titleKey == MailboxProtocol::kParcelTitleKey && mail._state != ServiceMailState::Claimed )
                return &mail;
        }
        ++_parcelRefusedCount;
        SW_LOG_INFO_ID( "Hub.OnlineParcelMissing", "[Hub] the mail list has no unclaimed parcel" );
        return nullptr;
    }

    void HubOnlineFlow::Mailbox::requestClaimParcel( OnlineSessionSubsystem& session )
    {
        const MailView* const pParcel = findCachedParcel( session );
        if ( pParcel == nullptr )
            return;
        requestClaimParcel( session, pParcel->_mailKey, pParcel->_type );
    }

    void HubOnlineFlow::Mailbox::requestClaimParcel( OnlineSessionSubsystem& session, const string& mailKey, MailboxMailType type )
    {
        (void)session.get<MailboxClient>().call<MailboxClaimMethod>( MailboxMailRequest{ mailKey, type },
                                                                     SW_DELEGATE_METHOD( OnlineReplyDelegate<MailboxClaimReply>, &Mailbox::onParcelClaimed, this ) );
    }

    void HubOnlineFlow::Mailbox::onParcelClaimed( const OnlineResult<MailboxClaimReply>& result )
    {
        if ( result.isOk() && result._reply._result == MailboxResult::Ok )
        {
            ++_parcelClaimedCount;
            return;
        }
        ++_parcelRefusedCount;
        SW_LOG_INFO_ID( "Hub.OnlineParcelClaimRefused", "[Hub] parcel claim refused (error %#, result %#)", result._errorCode, static_cast<int32>( result._reply._result ) );
    }

    void HubOnlineFlow::Mailbox::requestReturnParcel( OnlineSessionSubsystem& session )
    {
        const MailView* const pParcel = findCachedParcel( session );
        if ( pParcel == nullptr )
            return;
        requestReturnParcel( session, pParcel->_mailKey, pParcel->_type );
    }

    void HubOnlineFlow::Mailbox::requestReturnParcel( OnlineSessionSubsystem& session, const string& mailKey, MailboxMailType type )
    {
        (void)session.get<MailboxClient>().call<MailboxReturnParcelMethod>( MailboxMailRequest{ mailKey, type },
                                                                            SW_DELEGATE_METHOD( OnlineReplyDelegate<MailboxResultReply>, &Mailbox::onParcelReturned, this ) );
    }

    void HubOnlineFlow::Mailbox::onParcelReturned( const OnlineResult<MailboxResultReply>& result )
    {
        if ( result.isOk() && result._reply._result == MailboxResult::Ok )
        {
            ++_parcelReturnedCount;
            // 반송은 클라이언트 목록 캐시를 고치지 않는다 — 다시 읽어 화면에서 뺀다
            if ( OnlineSessionSubsystem* const pSession = GameInstanceSubsystem::findSubsystem<OnlineSessionSubsystem>() )
                requestMailList( *pSession );
            return;
        }
        ++_parcelRefusedCount;
        SW_LOG_INFO_ID( "Hub.OnlineParcelReturnRefused", "[Hub] parcel return refused (error %#, result %#)", result._errorCode, static_cast<int32>( result._reply._result ) );
    }

    void HubOnlineFlow::Mailbox::requestStash( OnlineSessionSubsystem& session )
    {
        (void)session.get<EconomyClient>().call<EconomyGetStashMethod>( OnlineNoBody{}, SW_DELEGATE_METHOD( OnlineReplyDelegate<EconomyStashReply>, &Mailbox::onStashReply, this ) );
    }

    void HubOnlineFlow::Mailbox::requestStashMove( OnlineSessionSubsystem& session, int64 amount, bool bDeposit )
    {
        const string& currency = session.getGameSettings()._onlineSoftCurrency;
        if ( validateSetting( currency, "onlineSoftCurrency" ) == false )
            return;
        const EconomyStashMoveRequest request{ LedgerAssetID::parseOrEmpty( currency ), amount }; // 규칙 밖 설정은 서버가 거절한다
        if ( bDeposit )
            (void)session.get<EconomyClient>().call<EconomyStashDepositMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<EconomyStashReply>, &Mailbox::onStashReply, this ) );
        else
            (void)session.get<EconomyClient>().call<EconomyStashWithdrawMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<EconomyStashReply>, &Mailbox::onStashReply, this ) );
    }

    void HubOnlineFlow::Mailbox::requestStashExpand( OnlineSessionSubsystem& session )
    {
        (void)session.get<EconomyClient>().call<EconomyStashExpandMethod>( OnlineNoBody{}, SW_DELEGATE_METHOD( OnlineReplyDelegate<EconomyStashReply>, &Mailbox::onStashReply, this ) );
    }

    void HubOnlineFlow::Mailbox::onStashReply( const OnlineResult<EconomyStashReply>& result )
    {
        if ( result.isOk() && result._reply._result == EconomyResult::Ok )
        {
            ++_stashDoneCount;
            return;
        }
        ++_stashRefusedCount;
        SW_LOG_INFO_ID( "Hub.OnlineStashRefused", "[Hub] stash request refused (error %#, result %#)", result._errorCode, static_cast<int32>( result._reply._result ) );
    }
} // namespace sw
