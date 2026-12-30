#include "pch.h"

#include "Game/Samples/Hub/Online/HubOnlineFlow.h"

#include "Core/Container/EnumArray.h"
#include "Core/Log/Logger.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/Interface/IPlayerNotificationSink.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyClient.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyShopPurchaseProvider.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/OfferCatalog.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/StashRequestTracker.h"
#include "Game/Framework/Kits/Feature/Online/Leaderboard/Runtime/LeaderboardClient.h"
#include "Game/Framework/Kits/Feature/Online/LiveOps/Runtime/LiveOpsClient.h"
#include "Game/Framework/Kits/Feature/Online/Mailbox/Runtime/MailboxRequestTracker.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/JoinedLobby.h"
#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/ServerDirectoryClient.h"
#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/ServerList.h"
#include "Game/Framework/Kits/Feature/Online/Social/Runtime/FriendList.h"
#include "Game/Framework/Kits/Feature/Online/Social/Runtime/JoinedGuild.h"
#include "Game/Framework/Kits/Feature/Online/Social/Runtime/SocialClient.h"
#include "Game/Framework/Kits/Feature/Online/Trade/Runtime/TradeClient.h"
#include "Game/Framework/Kits/Feature/Online/Trade/Runtime/TradeRequestTracker.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Instance/GameInstance.h"
#include "Game/Framework/Runtime/Online/Service/OnlineSessionSubsystem.h"
#include "Game/Samples/Hub/Online/HubMatchSession.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        /** @brief 인스턴스 없이 받는 답입니다(개발 명령 · 감시 값은 `Dev/HubOnlineDevCommands.cpp`). */
        struct HubOnlineFlowInternal
        {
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
        , _lobby{ make_unique<JoinedLobby>() }
        , _matchSession{ make_unique<HubMatchSession>( *_lobby, _sessionKick ) }
        , _friends{ make_unique<FriendList>() }
        , _guild{ make_unique<JoinedGuild>() }
        , _trade{ make_unique<TradeRequestTracker>() }
        , _mailbox{ make_unique<MailboxRequestTracker>() }
        , _stash{ make_unique<StashRequestTracker>() }
        , _serverList{ make_unique<ServerList>() }
        , _submittedScoreCount{ 0 }
        , _refusedScoreCount{ 0 }
        , _selfMailSentCount{ 0 }
        , _lastAccountMethod{ AccountProtocol::Table::getIDOf<AccountLoginMethod>() }
        , _revokeReason{ LoginRevokeReason::None }
        , _bFriendsBound{ SW_FALSE }
    {
    }

    HubOnlineFlow::~HubOnlineFlow() = default;

    bool HubOnlineFlow::validateSetting( string_view value, const utf8* pField )
    {
        if ( value.empty() == false )
            return true;
        SW_LOG_ERROR_ID( "Hub.OnlineSettingMissing", "[Hub] GameSettings %# is empty - the request is not sent", pField );
        return false;
    }

    optional<LedgerAssetAmount> HubOnlineFlow::makeSoftCurrency( const OnlineSessionSubsystem& session, int64 amount )
    {
        const string& currency = session.getGameSettings()._onlineSoftCurrency;
        if ( validateSetting( currency, "onlineSoftCurrency" ) == false )
            return nullopt;
        return LedgerAssetAmount{ LedgerAssetID::parseOrEmpty( currency ), amount }; // 규칙 밖 설정은 서버가 거절한다
    }

    void HubOnlineFlow::showRemovalNotification( KickReason reason )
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
        _serverList->initialize( session.find<ServerDirectoryClient>() ); // 목록 요청은 로그인 없이 낸다
        _matchSession->updateHubLoss( session, instance );                // 계정 없이 붙은 허브(실행 인자 · 개발 명령)도 잃는다
        if ( pAccount == nullptr )
            return;
        const AccountID accountID = pAccount->getIdentity()._accountID;
        _lobby->setAccountID( accountID );
        if ( _accountRevision != pAccount->getAccountRevision() )
        {
            // 계정이 바뀌었다 — 앞 계정의 제재 · 대기를 버린다(키트 클라이언트의 `onClientAccountChanged` 와 같은 때)
            _accountRevision = pAccount->getAccountRevision();
            _listSanction.clear();
            _matchSession->clearWaiting();
        }
        _matchSession->openTicketSession( session ); // 앞 프레임에 받은 티켓
        updateModels( session, accountID );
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
                    _matchSession->onGameTicketRefused();
            }
            else if ( reply.isReplyOf<AccountLoginMethod>() )
            {
                SW_LOG_INFO_ID( "Hub.OnlineLoggedIn", "[Hub] online login done" );
                (void)session.get<ServerDirectoryClient>().call<ServerDirectoryListChannelsMethod>( SW_DELEGATE_FUNCTION( OnlineReplyDelegate<ChannelListReply>, &HubOnlineFlowInternal::onChannelList ) );
            }
            else if ( reply.isReplyOf<AccountIssueGameTicketMethod>() )
            {
                _matchSession->onGameTicket( reply._ticket );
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
        _lobby->update( session );
        if ( _lobby->consumeRemoval() )
            showRemovalNotification( _lobby->getRemovedReason() );
        _matchSession->update( session );
    }

    void HubOnlineFlow::updateModels( OnlineSessionSubsystem& session, AccountID accountID )
    {
        if ( SocialClient* const pSocial = session.find<SocialClient>() )
        {
            if ( _bFriendsBound == SW_FALSE )
                _bFriendsBound = _friends->initialize( pSocial ) ? SW_TRUE : SW_FALSE;
            if ( _bFriendsBound == SW_TRUE )
                _friends->update();
        }
        _guild->setAccountID( accountID );
        if ( TradeClient* const pTrade = session.find<TradeClient>() )
        {
            pTrade->setAccountID( accountID );
            _trade->update( *pTrade );
        }
        _mailbox->update( session );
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
} // namespace sw
