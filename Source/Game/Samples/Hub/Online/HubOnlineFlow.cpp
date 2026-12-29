#include "pch.h"

#include "Game/Samples/Hub/Online/HubOnlineFlow.h"

#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/IClock.h"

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
#include "Game/Framework/Kits/Feature/Online/Social/Runtime/SocialClient.h"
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

#include "Foundation/Network/Connection/NetSecurityDesc.h"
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
                // `KickReason` 의 None 다음 차례다
                static constexpr const utf8* kNotificationKeys[] = { SW_LOCKEYREF( "Hub", "RemovedForAbuse" ), SW_LOCKEYREF( "Hub", "RemovedForCheating" ), SW_LOCKEYREF( "Hub", "RemovedForIdling" ),
                                                                     SW_LOCKEYREF( "Hub", "RemovedForOther" ) };
                static_assert( std::size( kNotificationKeys ) + 1 == static_cast<size_t>( KickReason::Count ) );
                IPlayerNotificationSink* const pNotifications = GameInstanceSubsystem::findSubsystem<IPlayerNotificationSink>();
                const bool                     bKnownReason   = reason != KickReason::None && reason < KickReason::Count;
                if ( pNotifications != nullptr && bKnownReason )
                    pNotifications->postNotification( kNotificationKeys[static_cast<size_t>( reason ) - 1], Duration::fromSeconds( 6 ), PlayerNotificationType::Info );
            }

            /** @brief 활성 씬의 방 설정 초안(`ContentRulesComponent::isRoomDraft`)에서 선언 기본값과 다르게 고른 값을 로비 설정으로 옮깁니다. 범위 검사는 매치 서버가 다시 한다. */
            static vector<LobbySetting> readRoomSettings()
            {
                vector<LobbySetting>           settingList;
                const GameObjectManager* const pManager = Scene::findObjectManager( GameInstanceSubsystem::getSubsystem<SceneSubsystem>().getActiveScene() );
                if ( pManager == nullptr )
                    return settingList;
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
                        settingList.push_back( LobbySetting{ string( rule._id.view() ), builder.toString() } );
                    }
                }
                return settingList;
            }

            static void onLiveEvents( const OnlineResult<LiveOpsStateReply>& result )
            {
                if ( result.isOk() )
                    SW_LOG_INFO_ID( "Hub.OnlineLiveEvents", "[Hub] online live events: %# events", static_cast<uint32>( result._reply._events.size() ) );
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
                for ( const ChannelEntry& entry : result._reply._channels )
                {
                    const bool bRoomy = entry._level < ChannelEntry::kCrowdedLevel;
                    if ( entry._bOpen == SW_FALSE || bRoomy == false )
                        continue;
                    ChannelRequest request;
                    request._number      = entry._number;
                    request._bAutoAssign = SW_TRUE; // 목록을 기다리는 사이 플레이어가 고른 채널을 서버가 지킨다
                    (void)pSession->get<ServerDirectoryClient>().call<ServerDirectoryMethod::EnterChannel>( request, OnlineReplyDelegate<ServerDirectoryMethod::EnterChannel>{} );
                    return;
                }
            }

            static void onServiceStatus( const OnlineResult<ServerDirectoryStatus>& result )
            {
                if ( result.isOk() )
                {
                    SW_LOG_INFO_ID( "Hub.OnlineServiceStatus", "[Hub] online service status: %# announcements, %# maintenance windows", static_cast<uint32>( result._reply._announcements.size() ),
                                    static_cast<uint32>( result._reply._maintenances.size() ) );
                }
                else
                {
                    SW_LOG_WARNING_ID( "Hub.OnlineServiceStatusFailed", "[Hub] online service status failed (error %#)", result._errorCode );
                }
            }
        };
    } // namespace

    HubOnlineFlow::HubOnlineFlow()
        : _replyScratchList{}
        , _revokedScratchList{}
        , _assignmentScratchList{}
        , _topKills{}
        , _sanctions{}
        , _sessionKick{}
        , _lastAccountResult{ LoginResult::Ok }
        , _offers{}
        , _shopProvider{}
        , _friends{}
        , _guildModel{}
        , _tradeReplyScratchList{}
        , _tradeUpdateScratchList{}
        , _newMailScratchList{}
        , _mailToken{}
        , _matchToken{}
        , _lobbyScratchList{}
        , _lobbyToken{}
        , _lobby{}
        , _openLobbies{}
        , _lobbyRevision{ 0 }
        , _lastLobbyResult{ MatchmakingResult::Ok }
        , _lastQueueResult{ MatchmakingResult::Ok }
        , _lobbyRemovedReason{ KickReason::None }
        , _assignment{}
        , _pendingTicket{}
        , _matchMinigame{}
        , _lobbyMinigame{}
        , _hubAddress{}
        , _reconnectDeadline{}
        , _shownFriendRevision{ 0 }
        , _queueTicketID{ 0 }
        , _accountRevision{ 0 }
        , _submittedScoreCount{ 0 }
        , _refusedScoreCount{ 0 }
        , _socialRefusedCount{ 0 }
        , _tradeSettledCount{ 0 }
        , _selfMailSentCount{ 0 }
        , _parcelSentCount{ 0 }
        , _parcelClaimedCount{ 0 }
        , _parcelReturnedCount{ 0 }
        , _parcelRefusedCount{ 0 }
        , _stashDoneCount{ 0 }
        , _stashRefusedCount{ 0 }
        , _mailListCount{ 0 }
        , _matchState{ HubMatchState::None }
        , _lastAccountMethod{ AccountMethodID::Login }
        , _revokeReason{ LoginRevokeReason::None }
        , _lastTradeRefusal{ TradeResult::Ok }
        , _bHubTicket{ SW_FALSE }
        , _bReconnectHub{ SW_FALSE }
        , _bFriendsBound{ SW_FALSE }
    {
    }

    HubOnlineFlow::~HubOnlineFlow() = default;

    bool HubOnlineFlow::isLocalPlayer( const GameObject& activator ) const
    {
        const PawnComponent* const     pPawn    = activator.getComponent<PawnComponent>();
        const GameObjectManager* const pManager = activator.getManager();
        return pPawn != nullptr && pManager != nullptr && ControlSystem::isLocallyControlled( *pManager, *pPawn );
    }

    bool HubOnlineFlow::requestMatch( const MinigameDef& definition )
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
        const vector<LobbySetting> settingList = definition._roomMode.empty() ? vector<LobbySetting>{} : HubOnlineFlowInternal::readRoomSettings();
        if ( settingList.empty() == false )
        {
            _matchState    = HubMatchState::RoomQueued;
            _lobbyMinigame = hashed_string{}; // 새 방이 앞서 든 로비를 대신한다
            LobbySnapshot lobby;
            lobby._name           = string( definition._name.view() );
            lobby._modeID         = definition._roomMode;
            lobby._maxMemberCount = PartyLobbyLimit::kMinLobbySize;
            lobby._settings       = settingList;
            (void)pSession->get<MatchmakingClient>().call<MatchmakingMethod::LobbyCreate>( lobby, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingMethod::LobbyCreate>, &HubOnlineFlow::onRoomLobbyCreated, this ) );
            return true;
        }
        _matchState = HubMatchState::Queued;
        MatchmakingModeRequest request;
        request._modeID = definition._matchMode;
        request._region = region;
        (void)pSession->get<MatchmakingClient>().call<MatchmakingMethod::QueueJoin>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingMethod::QueueJoin>, &HubOnlineFlow::onQueueJoined, this ) );
        return true;
    }

    bool HubOnlineFlow::canLeaveForMatch( OnlineSessionSubsystem& session, string_view minigame ) const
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

    void HubOnlineFlow::onRoomLobbyCreated( const OnlineResult<MatchmakingLobbyReply>& result )
    {
        onLobbyReply( result ); // `_lobby` 가 만든 방이 된다
        OnlineSessionSubsystem* const pSession = GameInstanceSubsystem::findSubsystem<OnlineSessionSubsystem>();
        if ( result.isOk() == false || pSession == nullptr )
        {
            failRoomMatch( result );
            return;
        }
        MatchmakingIDRequest request;
        request._id = result._reply._lobby._lobbyID;
        (void)pSession->get<MatchmakingClient>().call<MatchmakingMethod::LobbyStart>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingMethod::LobbyStart>, &HubOnlineFlow::onRoomLobbyStarted, this ) );
    }

    void HubOnlineFlow::onRoomLobbyStarted( const OnlineResult<MatchmakingLobbyReply>& result )
    {
        onLobbyReply( result );
        if ( result.isOk() )
        {
            SW_LOG_INFO_ID( "Hub.OnlineRoomStarted", "[Hub] online room started (lobby %#)", result._reply._lobby._lobbyID );
            return;
        }
        if ( OnlineSessionSubsystem* const pSession = GameInstanceSubsystem::findSubsystem<OnlineSessionSubsystem>() )
            requestLeaveLobby( *pSession ); // 시작하지 못한 방을 남기지 않는다
        failRoomMatch( result );
    }

    void HubOnlineFlow::failRoomMatch( const OnlineResult<MatchmakingLobbyReply>& result )
    {
        SW_LOG_WARNING_ID( "Hub.OnlineRoomFailed", "[Hub] online room failed (error %#, result %#)", result._errorCode, static_cast<int32>( result._reply._result ) );
        if ( _matchState == HubMatchState::RoomQueued )
            clearMatch();
    }

    void HubOnlineFlow::clearAccountState()
    {
        _sanctions.clear();
        _lobby              = LobbySnapshot{};
        _lobbyRemovedReason = KickReason::None;
        _lastLobbyResult    = MatchmakingServiceResult{ MatchmakingResult::Ok };
        _openLobbies.clear();
        ++_lobbyRevision;
        _lobbyMinigame      = hashed_string{};
        const bool bWaiting = _matchState == HubMatchState::Queued || _matchState == HubMatchState::RoomQueued;
        if ( bWaiting )
            clearMatch(); // 앞 계정의 줄 · 방의 배정은 오지 않는다
    }

    void HubOnlineFlow::onQueueJoined( const OnlineResult<MatchmakingTicketReply>& result )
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
        // 전용 서버도 이 흐름을 돌린다. 서버의 같은 라우터는 `HubSessionKickServer` 가 같은 메시지 영역을 쥐므로 클라이언트 역할에만 단다.
        NetSessionSubsystem& netSession = GameInstanceSubsystem::getSubsystem<NetSessionSubsystem>();
        if ( netSession.getRole() == NetSessionRole::Client )
            _sessionKick.open( netSession.getRouter() ); // 처리기가 내려갔으면 다시 단다
        else if ( netSession.getRole() == NetSessionRole::Server )
            _sessionKick.close();
        if ( netSession.getConnectedCount() == 0 )
            _sessionKick.clearRoster();
        updateHubLoss( session, instance ); // 계정 없이 붙은 허브(실행 인자 · 개발 명령)도 잃는다
        if ( pAccount == nullptr )
            return;
        if ( _accountRevision != pAccount->getAccountRevision() )
        {
            _accountRevision = pAccount->getAccountRevision();
            clearAccountState();
        }
        openTicketSession( session ); // 앞 프레임에 받은 티켓
        updatePeople( session );
        updateMail( session );
        _replyScratchList.clear();
        (void)pAccount->pollReplies( _replyScratchList );
        for ( const AccountClientReply& reply : _replyScratchList )
        {
            _lastAccountResult           = reply._result;
            _lastAccountMethod           = reply._operation;
            const bool bSanctionReply    = reply._operation == AccountMethodID::ReadSanctions || reply._operation == AccountMethodID::SubmitAppeal;
            const bool bSuspendedRefusal = reply._result == LoginResult::AccountSuspended;
            if ( bSuspendedRefusal )
            {
                // 정지는 오류가 아니라 사유를 보일 결과다
                SW_LOG_INFO_ID( "Hub.AccountSuspended", "[Hub] the account is suspended (reason '%#') - only the sanction list and an appeal are open", reply._grant._sanctionReasonCode.c_str() );
            }
            else if ( bSanctionReply )
            {
                if ( reply.isOk() )
                    _sanctions = reply._sanctions;
                SW_LOG_INFO_ID( "Hub.SanctionReply", "[Hub] sanction request answered (error %#, result %#, %# sanctions)", reply._errorCode, static_cast<int32>( reply._result._result ),
                                static_cast<uint32>( reply._sanctions.size() ) );
            }
            else if ( reply._errorCode != OnlineError::kOk || reply._result != LoginResult::Ok )
            {
                SW_LOG_WARNING_ID( "Hub.OnlineAccountFailed", "[Hub] online account call failed (error %#, result %#)", reply._errorCode, static_cast<int32>( reply._result._result ) );
                if ( reply._operation == AccountMethodID::IssueGameTicket )
                    onGameTicketRefused();
            }
            else if ( reply._operation == AccountMethodID::Login )
            {
                SW_LOG_INFO_ID( "Hub.OnlineLoggedIn", "[Hub] online login done" );
                (void)session.get<ServerDirectoryClient>().call<ServerDirectoryMethod::ListChannels>( SW_DELEGATE_FUNCTION( OnlineReplyDelegate<ServerDirectoryMethod::ListChannels>, &HubOnlineFlowInternal::onChannelList ) );
            }
            else if ( reply._operation == AccountMethodID::IssueGameTicket )
            {
                onGameTicket( reply._ticket );
            }
        }
        _revokedScratchList.clear();
        (void)pAccount->pollEvents( _revokedScratchList );
        for ( const AccountRevokedPush& revoked : _revokedScratchList )
        {
            // 서버가 곧 연결을 닫는다. 까닭을 남겨 화면이 "다른 곳에서 로그인했다" 와 회선 끊김을 가른다
            _revokeReason = revoked._reason;
            SW_LOG_INFO_ID( "Hub.OnlineRevoked", "[Hub] 온라인 세션에서 밀려났다(까닭 %#, 사유 코드 '%#')", getEnumName( revoked._reason ), revoked._reasonCode.c_str() );
        }
        pollLobby( session );
        pollMatches( session );
        updateMatchConnect( session );
        updateMatchExit( session );
    }

    void HubOnlineFlow::requestCreateLobby( OnlineSessionSubsystem& session, string_view modeID, int32 maxMemberCount, string_view minigame )
    {
        _lobbyMinigame = hashed_string( minigame );
        LobbySnapshot request;
        request._name           = "hub";
        request._modeID         = string( modeID );
        request._maxMemberCount = maxMemberCount;
        (void)session.get<MatchmakingClient>().call<MatchmakingMethod::LobbyCreate>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingMethod::LobbyCreate>, &HubOnlineFlow::onLobbyReply, this ),
                                                                                     NetIdempotencyKey::create() );
    }

    void HubOnlineFlow::requestJoinFirstLobby( OnlineSessionSubsystem& session, string_view modeID, string_view minigame )
    {
        _lobbyMinigame = hashed_string( minigame );
        MatchmakingModeRequest request;
        request._modeID = string( modeID );
        (void)session.get<MatchmakingClient>().call<MatchmakingMethod::LobbyList>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingMethod::LobbyList>, &HubOnlineFlow::onLobbyList, this ) );
    }

    bool HubOnlineFlow::requestKickMember( OnlineSessionSubsystem& session, int32 memberIndex, KickReason reason, bool bVote )
    {
        if ( memberIndex < 0 || static_cast<int32>( _lobby._members.size() ) <= memberIndex )
            return false;
        MatchmakingKickRequest request;
        request._lobbyID          = _lobby._lobbyID;
        request._targetID         = _lobby._members[memberIndex]._accountID;
        request._reason           = reason;
        MatchmakingClient& client = session.get<MatchmakingClient>();
        if ( bVote )
            (void)client.call<MatchmakingMethod::LobbyVoteKick>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingMethod::LobbyVoteKick>, &HubOnlineFlow::onLobbyReply, this ), NetIdempotencyKey::create() );
        else
            (void)client.call<MatchmakingMethod::LobbyKick>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingMethod::LobbyKick>, &HubOnlineFlow::onLobbyReply, this ), NetIdempotencyKey::create() );
        return true;
    }

    void HubOnlineFlow::requestReadyLobby( OnlineSessionSubsystem& session )
    {
        MatchmakingReadyRequest request;
        request._lobbyID = _lobby._lobbyID;
        request._bReady  = SW_TRUE;
        (void)session.get<MatchmakingClient>().call<MatchmakingMethod::LobbyReady>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingMethod::LobbyReady>, &HubOnlineFlow::onLobbyReply, this ),
                                                                                    NetIdempotencyKey::create() );
    }

    void HubOnlineFlow::requestStartLobby( OnlineSessionSubsystem& session )
    {
        MatchmakingIDRequest request;
        request._id = _lobby._lobbyID;
        (void)session.get<MatchmakingClient>().call<MatchmakingMethod::LobbyStart>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingMethod::LobbyStart>, &HubOnlineFlow::onLobbyReply, this ),
                                                                                    NetIdempotencyKey::create() );
    }

    void HubOnlineFlow::requestLeaveLobby( OnlineSessionSubsystem& session )
    {
        _lobbyMinigame = hashed_string{};
        MatchmakingIDRequest request;
        request._id = _lobby._lobbyID;
        (void)session.get<MatchmakingClient>().call<MatchmakingMethod::LobbyLeave>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingMethod::LobbyLeave>, &HubOnlineFlow::onLobbyReply, this ),
                                                                                    NetIdempotencyKey::create() );
    }

    void HubOnlineFlow::onLobbyList( const OnlineResult<MatchmakingLobbyListReply>& result )
    {
        OnlineSessionSubsystem* const pSession  = GameInstanceSubsystem::findSubsystem<OnlineSessionSubsystem>();
        const bool                    bHasLobby = result.isOk() && result._reply._lobbies.empty() == false;
        if ( bHasLobby == false || pSession == nullptr )
        {
            _lastLobbyResult = MatchmakingServiceResult::fromReply( result._errorCode, MatchmakingResult::NotInLobby );
            SW_LOG_WARNING_ID( "Hub.LobbyNotFound", "[Hub] no lobby to join (error %#)", result._errorCode );
            return;
        }
        requestJoinLobby( *pSession, result._reply._lobbies.front()._lobbyID, _lobbyMinigame.view() );
    }

    void HubOnlineFlow::requestJoinLobby( OnlineSessionSubsystem& session, uint64 lobbyID, string_view minigame )
    {
        _lobbyMinigame = hashed_string( minigame );
        MatchmakingIDRequest request;
        request._id = lobbyID;
        (void)session.get<MatchmakingClient>().call<MatchmakingMethod::LobbyJoin>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingMethod::LobbyJoin>, &HubOnlineFlow::onLobbyReply, this ),
                                                                                   NetIdempotencyKey::create() );
    }

    void HubOnlineFlow::requestLobbyList( OnlineSessionSubsystem& session, string_view modeID )
    {
        MatchmakingModeRequest request;
        request._modeID = string( modeID );
        (void)session.get<MatchmakingClient>().call<MatchmakingMethod::LobbyList>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingMethod::LobbyList>, &HubOnlineFlow::onOpenLobbies, this ) );
    }

    void HubOnlineFlow::onOpenLobbies( const OnlineResult<MatchmakingLobbyListReply>& result )
    {
        // 받지 못하면 낡은 목록을 새것처럼 보이지 않게 비운다
        _openLobbies = result.isOk() ? result._reply._lobbies : vector<LobbySnapshot>{};
        ++_lobbyRevision;
    }

    void HubOnlineFlow::onLobbyReply( const OnlineResult<MatchmakingLobbyReply>& result )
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

    void HubOnlineFlow::pollLobby( OnlineSessionSubsystem& session )
    {
        MatchmakingClient* const pMatchmaking = session.find<MatchmakingClient>();
        if ( pMatchmaking == nullptr || pMatchmaking->makeLobbyPoller().claim( _lobbyToken ) == false )
            return;
        _lobbyScratchList.clear();
        pMatchmaking->makeLobbyPoller().takeAll( _lobbyToken, _lobbyScratchList );
        for ( const LobbySnapshot& lobby : _lobbyScratchList )
        {
            applyLobby( lobby );
        }
    }

    void HubOnlineFlow::applyLobby( const LobbySnapshot& lobby )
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
        SW_LOG_INFO_ID( "Hub.LobbyRemoved", "[Hub] removed from lobby %# (reason %#)", lobby._lobbyID, getEnumName( lobby._removedReason ) );
    }

    bool HubOnlineFlow::requestSessionKick( int32 memberIndex, KickReason reason )
    {
        return _sessionKick.request( GameInstanceSubsystem::getSubsystem<NetSessionSubsystem>().getPeers(), memberIndex, reason );
    }

    void HubOnlineFlow::pollMatches( OnlineSessionSubsystem& session )
    {
        MatchmakingClient* const pMatchmaking = session.find<MatchmakingClient>();
        if ( pMatchmaking == nullptr || pMatchmaking->makeMatchPoller().claim( _matchToken ) == false )
            return;
        _assignmentScratchList.clear();
        pMatchmaking->makeMatchPoller().takeAll( _matchToken, _assignmentScratchList );
        for ( const MatchAssignment& assignment : _assignmentScratchList )
        {
            // 로비 경기의 배정은 티켓이 없다. 기다리는 배정은 줄 서기면 지금 줄의 티켓이고 방 설정 판이면 로비 경기다 — 서로의 것이나 지난 줄의 늦은 결과로 읽지 않는다
            const bool bLobbyMatch = assignment._ticketID == 0;
            const bool bAwaited    = bLobbyMatch ? _matchState == HubMatchState::RoomQueued : _matchState == HubMatchState::Queued && assignment.isForTicket( _queueTicketID );
            if ( bAwaited && bLobbyMatch )
                requestLeaveLobby( session ); // 방 설정 판의 방은 배정 결과가 오면 일이 끝난다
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
                const bool bFromMyLobby = bLobbyMatch && _lobbyMinigame.empty() == false;
                if ( bFromMyLobby == false || canLeaveForMatch( session, _lobbyMinigame.c_str() ) == false )
                    continue;
                _matchMinigame = _lobbyMinigame;
                _lobbyMinigame = hashed_string{};
            }
            _assignment = assignment;
            startMatch( session );
        }
    }

    void HubOnlineFlow::startMatch( OnlineSessionSubsystem& session )
    {
        const NetSessionSubsystem& netSession = GameInstanceSubsystem::getSubsystem<NetSessionSubsystem>();
        const bool                 bInHub     = netSession.getRole() == NetSessionRole::Client;
        _hubAddress                           = bInHub ? netSession.getServerAddress() : NetAddress{}; // 혼자 하는 허브면 돌아갈 세션이 없다
        _bHubTicket                           = bInHub && netSession.isTicketBound() ? SW_TRUE : SW_FALSE;
        _matchState                           = HubMatchState::MatchTicket;
        (void)session.get<AccountClient>().issueGameTicket( ServiceKeyUtil::makeHex64( _assignment._serverID ) ); // 답은 `update` 가 받는다
    }

    bool HubOnlineFlow::requestJoinHub( OnlineSessionSubsystem& session, const NetAddress& address )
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

    void HubOnlineFlow::onGameTicket( const NetGameTicket& ticket )
    {
        const bool bMatch = _matchState == HubMatchState::MatchTicket;
        if ( bMatch == false && _matchState != HubMatchState::HubTicket )
            return; // 매치와 상관없는 티켓(개발 명령)이다
        // 세션을 여는 것은 앞 세션(허브)을 닫는 일이다 — 링크를 먼저 떼고 한 프레임을 돌려, 씬의 컴포넌트가 앞 세션의 처리기를 내린 뒤에 연다(`update`).
        HubOnlineFlowInternal::detachSceneNetLink();
        _pendingTicket = ticket;
    }

    void HubOnlineFlow::openTicketSession( OnlineSessionSubsystem& session )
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
        NetSessionParams      params;
        AccountClient::makeConnectCredentials( ticket, credentials );
        const bool bOpened = netSession.tryMakeTicketClientParams( address, credentials, params ) && netSession.initialize( params );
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

    void HubOnlineFlow::onGameTicketRefused()
    {
        if ( _matchState == HubMatchState::MatchTicket )
        {
            clearMatch(); // 아직 허브를 떠나지 않았다
        }
        else if ( _matchState == HubMatchState::HubTicket )
        {
            SW_LOG_ERROR_ID( "Hub.TicketRefused", "[Hub] the hub server ticket was refused - the player leaves the server's hub" );
            leaveHub();
        }
    }

    void HubOnlineFlow::updateMatchConnect( OnlineSessionSubsystem& session )
    {
        if ( _matchState != HubMatchState::MatchConnect )
            return;
        NetSessionSubsystem& netSession = GameInstanceSubsystem::getSubsystem<NetSessionSubsystem>();
        if ( netSession.getConnectedCount() == 0 )
        {
            if ( netSession.hasConnectFailed() == false )
                return; // 붙는 중이다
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

    void HubOnlineFlow::updateMatchExit( OnlineSessionSubsystem& session )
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

    bool HubOnlineFlow::shouldReconnectHub( NetDisconnectReason reason, const optional<NetShutdownNotification>& notification )
    {
        if ( notification.has_value() )
            return notification->_reason == NetShutdownReason::ServerRestart;
        return reason == NetDisconnectReason::Timeout || reason == NetDisconnectReason::ReceiveOverflow || reason == NetDisconnectReason::ReliableOverflow ||
               reason == NetDisconnectReason::ReliableTimeout;
    }

    bool HubOnlineFlow::canReturnToHub( OnlineSessionSubsystem& session ) const
    {
        const AccountClient* const pAccount = session.find<AccountClient>();
        const GameSettings&        settings = session.getGameSettings();
        return settings._onlineHubReconnect > Duration::zero() &&
               ( _bHubTicket == SW_FALSE || ( pAccount != nullptr && pAccount->isLoggedIn() && settings._onlineHubServerID.empty() == false ) );
    }

    void HubOnlineFlow::leaveHub()
    {
        HubOnlineFlowInternal::detachSceneNetLink();
        _bReconnectHub     = SW_FALSE;
        _reconnectDeadline = MonotonicNanoseconds{};
        _matchState        = HubMatchState::HubLost;
    }

    void HubOnlineFlow::updateHubLoss( OnlineSessionSubsystem& session, GameInstance& instance )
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
        const NetDisconnectReason         reason = netSession.getLostReason().value_or( NetDisconnectReason::Timeout );
        NetShutdownNotification           received;
        optional<NetShutdownNotification> notification;
        if ( netSession.tryGetShutdownNotification( received ) )
            notification = received;
        _hubAddress    = netSession.getServerAddress();
        _bHubTicket    = netSession.isTicketBound() ? SW_TRUE : SW_FALSE;
        _bReconnectHub = bReconnectExpired == false && shouldReconnectHub( reason, notification ) && canReturnToHub( session ) ? SW_TRUE : SW_FALSE;
        SW_LOG_WARNING_ID( "Hub.ServerLost", "[Hub] lost the hub server (%#) - %#", getEnumName( reason ),
                           _bReconnectHub == SW_TRUE ? "joining it again" : "the player leaves the server's hub" );
        if ( _bReconnectHub == SW_FALSE )
        {
            leaveHub();
            return;
        }
        _matchState = HubMatchState::HubLost;
        HubOnlineFlowInternal::detachSceneNetLink(); // 씬의 처리기가 내려간 뒤(다음 프레임)에 세션을 닫는다
    }

    void HubOnlineFlow::reconnectHub( OnlineSessionSubsystem& session )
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

    void HubOnlineFlow::clearMatch()
    {
        _matchState    = HubMatchState::None;
        _pendingTicket = nullopt;
        _queueTicketID = 0;
        _matchMinigame = hashed_string{};
        _hubAddress    = NetAddress{};
        _bHubTicket    = SW_FALSE;
        _bReconnectHub = SW_FALSE;
    }

    void HubOnlineFlow::requestSubmitKills( OnlineSessionSubsystem& session, int64 kills )
    {
        const string& board = session.getGameSettings()._onlineLeaderboard;
        if ( validateSetting( board, "onlineLeaderboard" ) == false )
            return;
        LeaderboardSubmitRequest request;
        request._boardID = board;
        request._score   = kills;
        (void)session.get<LeaderboardClient>().call<LeaderboardMethod::SubmitScore>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<LeaderboardMethod::SubmitScore>, &HubOnlineFlow::onScoreSubmitted, this ) );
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
        (void)session.get<LeaderboardClient>().call<LeaderboardMethod::GetTop>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<LeaderboardMethod::GetTop>, &HubOnlineFlow::onTopKills, this ) );
    }

    void HubOnlineFlow::onTopKills( const OnlineResult<LeaderboardEntriesReply>& result )
    {
        if ( result.isOk() == false )
        {
            SW_LOG_WARNING_ID( "Hub.OnlineTopFailed", "[Hub] online top scores failed (error %#, result %#)", result._errorCode, static_cast<int32>( result._reply._result ) );
            return;
        }
        _topKills = result._reply._entries;
        SW_LOG_INFO_ID( "Hub.OnlineTopScores", "[Hub] online top scores: %# entries", static_cast<uint32>( _topKills.size() ) );
    }

    void HubOnlineFlow::requestLiveEvents( OnlineSessionSubsystem& session )
    {
        const string& region = session.getGameSettings()._onlineRegion;
        if ( validateSetting( region, "onlineRegion" ) == false )
            return;
        (void)session.get<LiveOpsClient>().requestLiveState( region, 0, SW_DELEGATE_FUNCTION( OnlineReplyDelegate<LiveOpsMethod::GetLiveState>, &HubOnlineFlowInternal::onLiveEvents ) );
    }

    void HubOnlineFlow::requestServiceStatus( OnlineSessionSubsystem& session )
    {
        (void)session.get<ServerDirectoryClient>().call<ServerDirectoryMethod::GetStatus>( SW_DELEGATE_FUNCTION( OnlineReplyDelegate<ServerDirectoryMethod::GetStatus>, &HubOnlineFlowInternal::onServiceStatus ) );
    }

    void HubOnlineFlow::requestFriend( OnlineSessionSubsystem& session, string_view displayName )
    {
        SocialTextRequest request;
        request._text = string( displayName );
        (void)session.get<SocialClient>().call<SocialMethod::RequestFriendByName>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<SocialMethod::RequestFriendByName>, &HubOnlineFlow::onFriendRequested, this ),
                                                                                   NetIdempotencyKey::create() );
    }

    void HubOnlineFlow::requestAcceptFriends( OnlineSessionSubsystem& session )
    {
        (void)session.get<SocialClient>().call<SocialMethod::ListLinks>( SW_DELEGATE_METHOD( OnlineReplyDelegate<SocialMethod::ListLinks>, &HubOnlineFlow::onLinksToAccept, this ) );
    }

    void HubOnlineFlow::onFriendRequested( const OnlineResult<SocialLinkReply>& result )
    {
        if ( result.isOk() )
        {
            SW_LOG_INFO_ID( "Hub.FriendRequested", "[Hub] friend request sent" );
            return;
        }
        ++_socialRefusedCount;
        SW_LOG_INFO_ID( "Hub.FriendRefused", "[Hub] friend request refused (error %#, result %#)", result._errorCode, static_cast<int32>( result._reply._result ) );
    }

    void HubOnlineFlow::onLinksToAccept( const OnlineResult<SocialLinksReply>& result )
    {
        OnlineSessionSubsystem* const pSession = GameInstanceSubsystem::findSubsystem<OnlineSessionSubsystem>();
        if ( result.isOk() == false || pSession == nullptr )
            return;
        for ( const SocialLink& link : result._reply._links )
        {
            if ( link._state != SocialLinkState::Incoming )
                continue;
            SocialRespondRequest request;
            request._otherID = link._otherID;
            request._bAccept = SW_TRUE;
            (void)pSession->get<SocialClient>().call<SocialMethod::RespondFriend>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<SocialMethod::RespondFriend>, &HubOnlineFlow::onFriendAnswered, this ),
                                                                                   NetIdempotencyKey::create() );
        }
    }

    void HubOnlineFlow::onFriendAnswered( const OnlineResult<SocialLinkReply>& result )
    {
        if ( result.isOk() )
            SW_LOG_INFO_ID( "Hub.FriendAccepted", "[Hub] friend request accepted" );
        else
            SW_LOG_WARNING_ID( "Hub.FriendAcceptFailed", "[Hub] accepting a friend failed (error %#, result %#)", result._errorCode, static_cast<int32>( result._reply._result ) );
    }

    void HubOnlineFlow::updatePeople( OnlineSessionSubsystem& session )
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
        _tradeReplyScratchList.clear();
        _tradeUpdateScratchList.clear();
        (void)pTrade->pollReplies( _tradeReplyScratchList );
        (void)pTrade->pollUpdates( _tradeUpdateScratchList );
        for ( const TradeClientReply& reply : _tradeReplyScratchList )
        {
            if ( reply._errorCode == OnlineError::kOk && reply._result == TradeResult::Ok )
                continue;
            ++_socialRefusedCount;
            _lastTradeRefusal = TradeServiceResult::fromReply( reply._errorCode, reply._result );
            SW_LOG_INFO_ID( "Hub.TradeRefused", "[Hub] trade call refused (error %#, result %#)", reply._errorCode, static_cast<int32>( reply._result ) );
        }
        for ( const TradeClientUpdate& update : _tradeUpdateScratchList )
        {
            SW_LOG_INFO_ID( "Hub.TradeChanged", "[Hub] trade %# is %#", update._snapshot._tradeID, getEnumName( update._snapshot._state ) );
            if ( update._snapshot._state == TradeState::Settled )
                ++_tradeSettledCount;
        }
    }

    void HubOnlineFlow::requestMailList( OnlineSessionSubsystem& session )
    {
        (void)session.get<MailboxClient>().call<MailboxMethod::List>( MailboxListRequest{}, SW_DELEGATE_METHOD( OnlineReplyDelegate<MailboxMethod::List>, &HubOnlineFlow::onMailList, this ) );
    }

    void HubOnlineFlow::onMailList( const OnlineResult<MailboxListReply>& result )
    {
        ++_mailListCount;
        if ( result.isOk() )
            SW_LOG_INFO_ID( "Hub.OnlineMailList", "[Hub] online mail list: %# mails", result._reply._mails.size() );
        else if ( result._bConnectionLost == SW_FALSE ) // 새 우편마다 스스로 다시 읽는 목록이다. 로그아웃이 날아가던 읽기를 끊는 것은 정상이다
            SW_LOG_WARNING_ID( "Hub.OnlineMailListFailed", "[Hub] online mail list failed (error %#)", result._errorCode );
    }

    uint64 HubOnlineFlow::computeReplyRevision() const
    {
        const int32 parcel = _parcelSentCount + _parcelClaimedCount + _parcelReturnedCount + _parcelRefusedCount;
        const int32 other  = _stashDoneCount + _stashRefusedCount + _mailListCount;
        return static_cast<uint64>( parcel ) + static_cast<uint64>( other ) + _guildModel.getRevision() + _lobbyRevision;
    }

    void HubOnlineFlow::requestClaimAll( OnlineSessionSubsystem& session )
    {
        (void)session.get<MailboxClient>().call<MailboxMethod::ClaimAll>( SW_DELEGATE_METHOD( OnlineReplyDelegate<MailboxMethod::ClaimAll>, &HubOnlineFlow::onClaimAll, this ) );
    }

    void HubOnlineFlow::onClaimAll( const OnlineResult<MailboxClaimReply>& result )
    {
        if ( result.isOk() == false )
            SW_LOG_WARNING_ID( "Hub.OnlineClaimFailed", "[Hub] online mail claim failed (error %#, result %#)", result._errorCode, static_cast<int32>( result._reply._result ) );
    }

    void HubOnlineFlow::updateMail( OnlineSessionSubsystem& session )
    {
        MailboxClient* const pMailbox = session.find<MailboxClient>();
        if ( pMailbox == nullptr || pMailbox->makeNewMailPoller().claim( _mailToken ) == false )
            return;
        _newMailScratchList.clear();
        pMailbox->makeNewMailPoller().takeAll( _mailToken, _newMailScratchList );
        if ( _newMailScratchList.empty() == false )
            requestMailList( session );
    }

    void HubOnlineFlow::requestSendParcel( OnlineSessionSubsystem& session, string_view recipientName, int64 amount, bool bCashOnDelivery )
    {
        const string& currency = session.getGameSettings()._onlineSoftCurrency;
        if ( validateSetting( currency, "onlineSoftCurrency" ) == false )
            return;
        MailboxParcelRequest request;
        request._recipientName = string( recipientName );
        request._attachments.push_back( LedgerAssetAmount{ LedgerAssetID::parseOrEmpty( currency ), amount } ); // 규칙 밖 설정은 서버가 거절한다
        request._bCashOnDelivery = bCashOnDelivery ? SW_TRUE : SW_FALSE;
        (void)session.get<MailboxClient>().call<MailboxMethod::SendParcel>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MailboxMethod::SendParcel>, &HubOnlineFlow::onParcelSent, this ) );
    }

    void HubOnlineFlow::onParcelSent( const OnlineResult<MailboxParcelReply>& result )
    {
        if ( result.isOk() && result._reply._result == MailboxResult::Ok )
        {
            ++_parcelSentCount;
            return;
        }
        ++_parcelRefusedCount;
        SW_LOG_INFO_ID( "Hub.OnlineParcelRefused", "[Hub] parcel refused (error %#, result %#)", result._errorCode, static_cast<int32>( result._reply._result ) );
    }

    const MailView* HubOnlineFlow::findCachedParcel( OnlineSessionSubsystem& session )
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

    void HubOnlineFlow::requestClaimParcel( OnlineSessionSubsystem& session )
    {
        const MailView* const pParcel = findCachedParcel( session );
        if ( pParcel == nullptr )
            return;
        requestClaimParcel( session, pParcel->_mailKey, pParcel->_type );
    }

    void HubOnlineFlow::requestClaimParcel( OnlineSessionSubsystem& session, const string& mailKey, MailboxMailType type )
    {
        (void)session.get<MailboxClient>().call<MailboxMethod::Claim>( MailboxMailRequest{ mailKey, type },
                                                                       SW_DELEGATE_METHOD( OnlineReplyDelegate<MailboxMethod::Claim>, &HubOnlineFlow::onParcelClaimed, this ) );
    }

    void HubOnlineFlow::onParcelClaimed( const OnlineResult<MailboxClaimReply>& result )
    {
        if ( result.isOk() && result._reply._result == MailboxResult::Ok )
        {
            ++_parcelClaimedCount;
            return;
        }
        ++_parcelRefusedCount;
        SW_LOG_INFO_ID( "Hub.OnlineParcelClaimRefused", "[Hub] parcel claim refused (error %#, result %#)", result._errorCode, static_cast<int32>( result._reply._result ) );
    }

    void HubOnlineFlow::requestReturnParcel( OnlineSessionSubsystem& session )
    {
        const MailView* const pParcel = findCachedParcel( session );
        if ( pParcel == nullptr )
            return;
        requestReturnParcel( session, pParcel->_mailKey, pParcel->_type );
    }

    void HubOnlineFlow::requestReturnParcel( OnlineSessionSubsystem& session, const string& mailKey, MailboxMailType type )
    {
        (void)session.get<MailboxClient>().call<MailboxMethod::ReturnParcel>( MailboxMailRequest{ mailKey, type },
                                                                              SW_DELEGATE_METHOD( OnlineReplyDelegate<MailboxMethod::ReturnParcel>, &HubOnlineFlow::onParcelReturned, this ) );
    }

    void HubOnlineFlow::onParcelReturned( const OnlineResult<MailboxResultReply>& result )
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

    void HubOnlineFlow::requestStash( OnlineSessionSubsystem& session )
    {
        (void)session.get<EconomyClient>().call<EconomyMethod::GetStash>( OnlineNoBody{}, SW_DELEGATE_METHOD( OnlineReplyDelegate<EconomyMethod::GetStash>, &HubOnlineFlow::onStashReply, this ) );
    }

    void HubOnlineFlow::requestStashMove( OnlineSessionSubsystem& session, int64 amount, bool bDeposit )
    {
        const string& currency = session.getGameSettings()._onlineSoftCurrency;
        if ( validateSetting( currency, "onlineSoftCurrency" ) == false )
            return;
        const EconomyStashMoveRequest request{ LedgerAssetID::parseOrEmpty( currency ), amount }; // 규칙 밖 설정은 서버가 거절한다
        if ( bDeposit )
            (void)session.get<EconomyClient>().call<EconomyMethod::StashDeposit>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<EconomyMethod::StashDeposit>, &HubOnlineFlow::onStashReply, this ) );
        else
            (void)session.get<EconomyClient>().call<EconomyMethod::StashWithdraw>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<EconomyMethod::StashWithdraw>, &HubOnlineFlow::onStashReply, this ) );
    }

    void HubOnlineFlow::requestStashExpand( OnlineSessionSubsystem& session )
    {
        (void)session.get<EconomyClient>().call<EconomyMethod::StashExpand>( OnlineNoBody{}, SW_DELEGATE_METHOD( OnlineReplyDelegate<EconomyMethod::StashExpand>, &HubOnlineFlow::onStashReply, this ) );
    }

    void HubOnlineFlow::onStashReply( const OnlineResult<EconomyStashReply>& result )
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
