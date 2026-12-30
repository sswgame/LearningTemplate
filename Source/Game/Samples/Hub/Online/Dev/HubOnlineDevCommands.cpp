/**
 * @file HubOnlineDevCommands.cpp
 * @brief 온라인 흐름(`HubOnlineFlow`)의 개발 명령(`hub.online.*`)과 감시 값(`Hub.Online*`)입니다. `Dev/` 라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/expected.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Engine/Data/Serialization/JSON/JSONFields.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/System/Config/ConfigReader.h"
#include "Engine/System/Config/Serialization/ConfigText.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountClient.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyClient.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/StashRequestTracker.h"
#include "Game/Framework/Kits/Feature/Online/Leaderboard/Runtime/LeaderboardClient.h"
#include "Game/Framework/Kits/Feature/Online/Mailbox/Runtime/MailboxClient.h"
#include "Game/Framework/Kits/Feature/Online/Mailbox/Runtime/MailboxRequestTracker.h"
#include "Game/Framework/Kits/Feature/Online/Social/Runtime/JoinedGuild.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Samples/Hub/Online/Dev/HubOnlineDevContext.h"
#include "Game/Samples/Hub/Online/HubMatchSession.h"

#include "Foundation/Network/NetAddress.h"
#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 온라인 설정의 시드 계정 한 칸입니다. 칸의 정본은 서버 키트의 `AccountSeedEntry` 이고, 클라이언트는 서버 헤더를 볼 수 없어 같은 키를 읽습니다. */
    REFLECT()
    struct HubSeedAccountParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Name = "_loginName" )
        string _loginName{};
        PROPERTY( Required, Name = "_password" )
        string _password{};
    };

    namespace
    {
        /** @brief 개발 명령과 감시 값입니다. 세션과 흐름은 게임 범위에서 찾습니다. */
        struct HubOnlineDevCommandsInternal
        {
            /** @brief 개발 계정을 시드하는 온라인 설정입니다. 이름 · 비밀번호는 이 파일의 계정 키트 `_listSeedTestAccount` 가 정본이다(코드에 사본을 두지 않는다). */
            static constexpr const utf8* kSeedConfigPath  = "Config/Server/Online/Hub.online.json";
            static constexpr const utf8* kSeedAccountPath = "_mapKit.account._listSeedTestAccount"; ///< 계정 키트 설정의 시드 계정 목록
            static constexpr const utf8* kNoCurrencyReply = "hub.online: the game setting onlineSoftCurrency is empty";

            /** @brief 시드 계정 @p number(1 부터)의 이름 · 비밀번호를 설정 파일에서 읽습니다. 파일 · 키트 · 계정이 없으면 오류입니다(다른 계정으로 대신하지 않는다). */
            [[nodiscard]] static expected<void> readSeedAccount( int32 number, string& outLoginName, string& outPassword )
            {
                string jsonText;
                if ( ConfigReader::readConfigText( ConfigReader::resolveConfigPath( kSeedConfigPath ), jsonText ) != ReadResult::Read )
                    return unexpected( Error{ Error::Type::NotFound, "cannot read the seed account config", kSeedConfigPath } );
                const expected<string> listText = ConfigText::extractValue( jsonText, kSeedConfigPath, kSeedAccountPath );
                if ( listText.has_value() == false )
                    return unexpected( listText.error() );
                vector<HubSeedAccountParams> listAccount;
                if ( JSONFields::readListText( *listText, kSeedAccountPath, listAccount ) == false )
                    return unexpected( Error{ Error::Type::InvalidArgument, "the seed account list is broken (the log names the key)", kSeedAccountPath } );
                const size_t accountIndex = static_cast<size_t>( number - 1 );
                if ( accountIndex >= listAccount.size() )
                    return unexpected( Error{ Error::Type::NotFound, "the config has no such seed account", kSeedAccountPath } );
                outLoginName = std::move( listAccount[accountIndex]._loginName );
                outPassword  = std::move( listAccount[accountIndex]._password );
                return {};
            }

            static DevCommandResult runLogin( const vector<string>& listArgument )
            {
                // 인자 둘이면 이름 · 비밀번호를 그대로 쓴다(실행기가 그 실행의 서버 설정 사본에만 넣은 계정 — 저장소 설정에 계정을 더하지 않는다).
                const bool bGiven     = listArgument.size() == 2;
                int32      number     = 1;
                const bool bBadNumber = listArgument.size() == 1 && DevCommandRegistrySubsystem::readIntArgument( listArgument[0], 1, 2, number ) == false;
                if ( bBadNumber )
                    return DevCommandFailure::invalidArguments();
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( HubOnlineDevContext::tryGetContext( pSession, pFlow ) == false )
                    return DevCommandFailure::make( HubOnlineDevContext::kNoGameReply );
                string loginName;
                string password;
                if ( bGiven )
                {
                    loginName = listArgument[0];
                    password  = listArgument[1];
                }
                else
                {
                    const expected<void> read = readSeedAccount( number, loginName, password );
                    if ( read.has_value() == false )
                        return DevCommandFailure::makeFormat( "hub.online: %#", read.error() );
                }
                (void)pSession->get<AccountClient>().login( loginName, password );
                return DevCommandReply::ok( "hub.online: login sent" );
            }

            static DevCommandResult runSendParcel( const vector<string>& listArgument )
            {
                int32      amount          = 0;
                const bool bCashOnDelivery = listArgument.size() == 3 && listArgument[2] == "cod";
                const bool bUnknownExtra   = listArgument.size() == 3 && bCashOnDelivery == false;
                if ( DevCommandRegistrySubsystem::readIntArgument( listArgument[1], 1, MathUtil::kMaxInt32, amount ) == false || bUnknownExtra )
                    return DevCommandFailure::invalidArguments();
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( HubOnlineDevContext::tryGetContext( pSession, pFlow ) == false )
                    return DevCommandFailure::make( HubOnlineDevContext::kNoGameReply );
                const optional<LedgerAssetAmount> attachment = HubOnlineFlow::makeSoftCurrency( *pSession, amount );
                if ( attachment.has_value() == false )
                    return DevCommandFailure::make( kNoCurrencyReply );
                pFlow->getMailbox().requestSendParcel( *pSession, listArgument[0], *attachment, bCashOnDelivery );
                return DevCommandReply::ok( "hub.online: parcel sent" );
            }

            /** @brief `hub.online.stashput` · `stashtake` 입니다. @p Deposit 이 방향입니다. */
            template <bool Deposit>
            static DevCommandResult runStashMove( const vector<string>& listArgument )
            {
                int32 amount = 0;
                if ( DevCommandRegistrySubsystem::readIntArgument( listArgument[0], 1, MathUtil::kMaxInt32, amount ) == false )
                    return DevCommandFailure::invalidArguments();
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( HubOnlineDevContext::tryGetContext( pSession, pFlow ) == false )
                    return DevCommandFailure::make( HubOnlineDevContext::kNoGameReply );
                const optional<LedgerAssetAmount> asset = HubOnlineFlow::makeSoftCurrency( *pSession, amount );
                if ( asset.has_value() == false )
                    return DevCommandFailure::make( kNoCurrencyReply );
                pFlow->getStash().requestMove( *pSession, *asset, Deposit );
                return DevCommandReply::ok( "hub.online: stash move sent" );
            }

            static constexpr int64 kUnknownMonthPaid = -1; ///< 아직 지갑을 못 받았다(감시 값)

            static int64  getStashGold( const OnlineSessionSubsystem& session ) { return session.get<EconomyClient>().getStashAmount( session.getGameSettings()._onlineSoftCurrency ); }
            static int32  getStashSlotCount( const OnlineSessionSubsystem& session ) { return session.get<EconomyClient>().getStashSlotCount(); }
            static int64  getMonthPaid( const OnlineSessionSubsystem& session ) { return session.get<EconomyClient>().getMonthPaid().value_or( kUnknownMonthPaid ); }
            static size_t countListings( const OnlineSessionSubsystem& session ) { return session.get<EconomyClient>().getListings().size(); }
            static size_t countHistory( const OnlineSessionSubsystem& session ) { return session.get<EconomyClient>().getHistory().size(); }

            /** @brief 한도 있는 상품들을 이번 주기에 산 수의 합입니다. */
            static int64 getLimitUse( const OnlineSessionSubsystem& session )
            {
                int64 total = 0;
                for ( const EconomyPurchaseUse& use : session.get<EconomyClient>().getPurchaseUses() )
                {
                    total += use._count;
                }
                return total;
            }

            /** @brief 지갑의 아이템(`item.*`) 수량 합입니다. */
            static int64 getItemAmount( const OnlineSessionSubsystem& session )
            {
                int64 total = 0;
                for ( const LedgerBalance& balance : session.get<EconomyClient>().getBalances() )
                {
                    const LedgerAssetType type  = balance._assetID.getType();
                    const bool            bItem = type == LedgerAssetType::Item || type == LedgerAssetType::ItemInstance;
                    if ( bItem )
                        total += balance._amount;
                }
                return total;
            }

            static DevCommandResult runWallet( const vector<string>& /*listArgument*/ )
            {
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( HubOnlineDevContext::tryGetContext( pSession, pFlow ) == false )
                    return DevCommandFailure::make( HubOnlineDevContext::kNoGameReply );
                (void)pSession->get<EconomyClient>().call<EconomyGetWalletMethod>( OnlineReplyDelegate<EconomyWalletReply>{} );
                return DevCommandReply::ok( "hub.online.wallet: sent" );
            }

            static DevCommandResult runLogout( const vector<string>& /*listArgument*/ )
            {
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( HubOnlineDevContext::tryGetContext( pSession, pFlow ) == false )
                    return DevCommandFailure::make( HubOnlineDevContext::kNoGameReply );
                (void)pSession->get<AccountClient>().logout();
                return DevCommandReply::ok( "hub.online: logout sent" );
            }

            /** @brief `hub.online.appeal read | submit <type> <text>` — 걸린 제재를 조회하거나 이의를 냅니다. */
            static DevCommandResult runAppeal( const vector<string>& listArgument )
            {
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( HubOnlineDevContext::tryGetContext( pSession, pFlow ) == false )
                    return DevCommandFailure::make( HubOnlineDevContext::kNoGameReply );
                if ( listArgument.size() == 1 && listArgument[0] == "read" )
                {
                    (void)pSession->get<AccountClient>().readSanctions();
                    return DevCommandReply::ok( "hub.online.appeal: read sent" );
                }
                const bool bSubmit = listArgument.size() == 3 && listArgument[0] == "submit";
                if ( bSubmit == false )
                    return DevCommandFailure::invalidArguments();
                const optional<ServiceSanctionType> type = EnumNameCache::tryParseEnum<ServiceSanctionType>( listArgument[1] );
                if ( type.has_value() == false )
                    return DevCommandFailure::invalidArguments();
                (void)pSession->get<AccountClient>().submitAppeal( *type, listArgument[2] );
                return DevCommandReply::ok( "hub.online.appeal: submit sent" );
            }

            /** @brief `hub.session.kick <member> <reason>` — 세션 명단의 member 번째를 내보내 달라고 청합니다(투표, 방장이면 바로). */
            static DevCommandResult runSessionKick( const vector<string>& listArgument )
            {
                int32                      memberIndex = 0;
                const bool                 bIndexRead  = listArgument.size() == 2 && DevCommandRegistrySubsystem::readIntArgument( listArgument[0], 0, VoteKickState::kMaxVoteCount - 1, memberIndex );
                const optional<KickReason> reason      = bIndexRead ? EnumNameCache::tryParseEnum<KickReason>( listArgument[1] ) : nullopt;
                if ( reason.has_value() == false )
                    return DevCommandFailure::invalidArguments();
                HubOnlineFlow* const pFlow = GameInstanceSubsystem::findSubsystem<HubOnlineFlow>();
                if ( pFlow == nullptr )
                    return DevCommandFailure::make( HubOnlineDevContext::kNoGameReply );
                if ( pFlow->getSessionKick().request( GameInstanceSubsystem::getSubsystem<NetSessionSubsystem>().getPeers(), memberIndex, *reason ) == false )
                    return DevCommandFailure::makeFormat( "hub.session.kick: no member %# in this session", memberIndex );
                return DevCommandReply::ok( "hub.session.kick: sent" );
            }

            template <auto Getter>
            [[nodiscard]] static bool readSessionKick( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const HubOnlineFlow* const pFlow = GameInstanceSubsystem::findSubsystem<HubOnlineFlow>();
                if ( pFlow == nullptr )
                    return false;
                outValue = static_cast<float64>( ( pFlow->getSessionKick().*Getter )() );
                return true;
            }

            /** @brief 우편 모델의 수 @p Getter 입니다(`readFlowGetter` 에 넘긴다). */
            template <auto Getter>
            static int32 getMailboxCount( const HubOnlineFlow& flow )
            {
                return ( flow.getMailbox().*Getter )();
            }

            /** @brief 창고 모델의 수 @p Getter 입니다(`readFlowGetter` 에 넘긴다). */
            template <auto Getter>
            static int32 getStashCount( const HubOnlineFlow& flow )
            {
                return ( flow.getStash().*Getter )();
            }

            /** @brief 마지막으로 받은 첫 제재의 이의 신청 수입니다. 제재를 받은 적이 없으면 값이 없습니다. */
            [[nodiscard]] static bool readAppealCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const HubOnlineFlow* const pFlow = GameInstanceSubsystem::findSubsystem<HubOnlineFlow>();
                if ( pFlow == nullptr || pFlow->getSanctions().empty() )
                    return false;
                outValue = static_cast<float64>( pFlow->getSanctions().front()._appealCount );
                return true;
            }

            static constexpr utf8 kStashReply[]         = "hub.online: stash request sent";
            static constexpr utf8 kClaimParcelReply[]   = "hub.online: parcel claim asked";
            static constexpr utf8 kReturnParcelReply[]  = "hub.online: parcel return asked";
            static constexpr utf8 kMailListReply[]      = "hub.online: mail list sent";
            static constexpr utf8 kClaimAllReply[]      = "hub.online: claim sent";
            static constexpr utf8 kLiveEventsReply[]    = "hub.online: live events sent";
            static constexpr utf8 kServiceStatusReply[] = "hub.online: service status sent";

            /** @brief 우편 · 창고 모델의 요청 @p Request 를 보냅니다(`runRequest` 에 넘긴다). */
            template <auto Request>
            static void requestMailbox( HubOnlineFlow& flow, OnlineSessionSubsystem& session )
            {
                ( flow.getMailbox().*Request )( session );
            }
            template <auto Request>
            static void requestStash( HubOnlineFlow& flow, OnlineSessionSubsystem& session )
            {
                ( flow.getStash().*Request )( session );
            }

            /** @brief 인자 없이 요청 하나를 보내는 명령입니다. @p Request 는 `f( HubOnlineFlow&, OnlineSessionSubsystem& )` 이거나 `f( OnlineSessionSubsystem& )`, @p Reply 는 보낸 뒤의 답입니다. */
            template <auto Request, const utf8* Reply>
            static DevCommandResult runRequest( const vector<string>& /*listArgument*/ )
            {
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( HubOnlineDevContext::tryGetContext( pSession, pFlow ) == false )
                    return DevCommandFailure::make( HubOnlineDevContext::kNoGameReply );
                if constexpr ( std::is_invocable_v<decltype( Request ), HubOnlineFlow&, OnlineSessionSubsystem&> )
                    Request( *pFlow, *pSession );
                else
                    Request( *pSession );
                return DevCommandReply::ok( Reply );
            }

            static DevCommandResult runSubmitKills( const vector<string>& listArgument )
            {
                int32 kills = 0;
                if ( DevCommandRegistrySubsystem::readIntArgument( listArgument[0], 0, MathUtil::kMaxInt32, kills ) == false )
                    return DevCommandFailure::invalidArguments();
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( HubOnlineDevContext::tryGetContext( pSession, pFlow ) == false )
                    return DevCommandFailure::make( HubOnlineDevContext::kNoGameReply );
                pFlow->requestSubmitKills( *pSession, kills );
                return DevCommandReply::ok( "hub.online: score sent" );
            }

            static DevCommandResult runTopKills( const vector<string>& listArgument )
            {
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( HubOnlineDevContext::tryGetContext( pSession, pFlow ) == false )
                    return DevCommandFailure::make( HubOnlineDevContext::kNoGameReply );
                pFlow->requestTopKills( *pSession, listArgument.empty() ? string_view{} : string_view{ listArgument[0] } );
                return DevCommandReply::ok( "hub.online: top scores sent" );
            }

            static DevCommandResult runJoinHub( const vector<string>& listArgument )
            {
                NetAddress address;
                if ( NetAddress::parse( listArgument[0], 0, address ) == false )
                    return DevCommandFailure::invalidArguments();
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( HubOnlineDevContext::tryGetContext( pSession, pFlow ) == false )
                    return DevCommandFailure::make( HubOnlineDevContext::kNoGameReply );
                if ( pFlow->getMatchSession().requestJoinHub( *pSession, address ) == false )
                    return DevCommandFailure::make( "hub.online: joining the hub is refused" );
                return DevCommandReply::ok( "hub.online: hub ticket sent" );
            }

            static bool          isMatchFound( const HubOnlineFlow& flow ) { return flow.getMatchSession().getMatchID() != 0; }
            static HubMatchState getMatchState( const HubOnlineFlow& flow ) { return flow.getMatchSession().getMatchState(); }
            static size_t        countTopKills( const HubOnlineFlow& flow ) { return flow.getTopKills().size(); }

            [[nodiscard]] static bool readTopKillsScore( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const HubOnlineFlow* const pFlow = GameInstanceSubsystem::findSubsystem<HubOnlineFlow>();
                if ( pFlow == nullptr || pFlow->getTopKills().empty() )
                    return false;
                outValue = static_cast<float64>( pFlow->getTopKills().front()._score );
                return true;
            }

            static bool   isLoggedIn( const OnlineSessionSubsystem& session ) { return session.get<AccountClient>().isLoggedIn(); }
            static size_t countMails( const OnlineSessionSubsystem& session ) { return session.get<MailboxClient>().getMails().size(); }

            static size_t countUnclaimedMails( const OnlineSessionSubsystem& session )
            {
                const vector<MailView>& listMail = session.get<MailboxClient>().getMails();
                return listMail.size() - static_cast<size_t>( VectorUtil::countBy<&MailView::_state>( listMail, ServiceMailState::Claimed ) );
            }

            /** @brief 길드 모델의 수 @p TGetter 입니다. */
            template <auto TGetter>
            [[nodiscard]] static bool readGuild( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const HubOnlineFlow* const pFlow = GameInstanceSubsystem::findSubsystem<HubOnlineFlow>();
                if ( pFlow == nullptr )
                    return false;
                outValue = static_cast<float64>( ( pFlow->getGuild().*TGetter )() );
                return true;
            }

            /** @brief gamesettings 칸 @p TCurrency 가 적은 재화의 잔액입니다. */
            template <auto TCurrency>
            static int64 getBalance( const OnlineSessionSubsystem& session )
            {
                return session.get<EconomyClient>().getBalance( session.getGameSettings().*TCurrency );
            }

            /** @brief 결제 젬(`hub.currencies.xml` 의 `cur.gem_paid`) 잔액입니다. 길드 창고의 맡긴 사람별 몫 시나리오가 봅니다. */
            static int64 getPaidGem( const OnlineSessionSubsystem& session ) { return session.get<EconomyClient>().getBalance( "cur.gem_paid" ); }
        };
    } // namespace

    SW_DEV_COMMAND( HubOnlineLogin, "hub.online.login", "hub.online.login [1|2 | <name> <password>]", "Log the online session in with a development account (first by default) of Config/Server/Online/Hub.online.json, or with the given account", &HubOnlineDevCommandsInternal::runLogin );
    SW_DEV_COMMAND( HubOnlineAppeal, "hub.online.appeal", "hub.online.appeal read | submit <type> <text>", "Read this account's sanctions or appeal one (also while suspended)",
                    &HubOnlineDevCommandsInternal::runAppeal );
    SW_DEV_COMMAND( HubSessionKick, "hub.session.kick", "hub.session.kick <member> <KickReason>", "Vote to remove a member of this game server session (the match owner removes at once)",
                    &HubOnlineDevCommandsInternal::runSessionKick );
    SW_DEV_COMMAND( HubOnlineListMail, "hub.online.listmail", "hub.online.listmail", "Ask the mailbox kit for the first mail page",
                    (&HubOnlineDevCommandsInternal::runRequest<&HubOnlineDevCommandsInternal::requestMailbox<&MailboxRequestTracker::requestMailList>, HubOnlineDevCommandsInternal::kMailListReply>));
    SW_DEV_COMMAND( HubOnlineClaimAll, "hub.online.claimall", "hub.online.claimall", "Claim all mail (the economy client follows the server's balance push)",
                    (&HubOnlineDevCommandsInternal::runRequest<&HubOnlineDevCommandsInternal::requestMailbox<&MailboxRequestTracker::requestClaimAll>, HubOnlineDevCommandsInternal::kClaimAllReply>));
    SW_DEV_COMMAND( HubOnlineLogout, "hub.online.logout", "hub.online.logout", "Log out (the server closes the connection and the client reconnects anonymously)", &HubOnlineDevCommandsInternal::runLogout );
    SW_DEV_COMMAND( HubOnlineSendParcel, "hub.online.sendparcel", "hub.online.sendparcel <name> <amount> [cod]", "Send a parcel with soft currency to the account of that display name", &HubOnlineDevCommandsInternal::runSendParcel );
    SW_DEV_COMMAND( HubOnlineClaimParcel, "hub.online.claimparcel", "hub.online.claimparcel", "Claim the first parcel of the cached mail list (pays cash-on-delivery fee)",
                    (&HubOnlineDevCommandsInternal::runRequest<&HubOnlineDevCommandsInternal::requestMailbox<&MailboxRequestTracker::requestClaimFirstParcel>, HubOnlineDevCommandsInternal::kClaimParcelReply>));
    SW_DEV_COMMAND( HubOnlineReturnParcel, "hub.online.returnparcel", "hub.online.returnparcel", "Return the first parcel of the cached mail list to its sender",
                    (&HubOnlineDevCommandsInternal::runRequest<&HubOnlineDevCommandsInternal::requestMailbox<&MailboxRequestTracker::requestReturnFirstParcel>, HubOnlineDevCommandsInternal::kReturnParcelReply>));
    SW_AUTOMATION_WATCH( hubOnlineParcelSent, "Hub.OnlineParcelSent", "Parcels the server accepted", &HubOnlineDevContext::readFlowGetter<&HubOnlineDevCommandsInternal::getMailboxCount<&MailboxRequestTracker::getParcelSentCount>>, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineParcelClaimed, "Hub.OnlineParcelClaimed", "Parcels claimed one by one", &HubOnlineDevContext::readFlowGetter<&HubOnlineDevCommandsInternal::getMailboxCount<&MailboxRequestTracker::getParcelClaimedCount>>, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineParcelReturned, "Hub.OnlineParcelReturned", "Parcels returned to their sender", &HubOnlineDevContext::readFlowGetter<&HubOnlineDevCommandsInternal::getMailboxCount<&MailboxRequestTracker::getParcelReturnedCount>>, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineParcelRefused, "Hub.OnlineParcelRefused", "Parcel requests the server refused (or had no parcel to act on)", &HubOnlineDevContext::readFlowGetter<&HubOnlineDevCommandsInternal::getMailboxCount<&MailboxRequestTracker::getParcelRefusedCount>>, Simulation );
    SW_DEV_COMMAND( HubOnlineStash, "hub.online.getstash", "hub.online.getstash", "Ask the economy kit for the account-shared stash",
                    (&HubOnlineDevCommandsInternal::runRequest<&HubOnlineDevCommandsInternal::requestStash<&StashRequestTracker::requestStash>, HubOnlineDevCommandsInternal::kStashReply>));
    SW_DEV_COMMAND( HubOnlineStashPut, "hub.online.stashput", "hub.online.stashput <amount>", "Deposit soft currency into the account-shared stash", &HubOnlineDevCommandsInternal::runStashMove<true> );
    SW_DEV_COMMAND( HubOnlineStashTake, "hub.online.stashtake", "hub.online.stashtake <amount>", "Withdraw soft currency from the account-shared stash", &HubOnlineDevCommandsInternal::runStashMove<false> );
    SW_DEV_COMMAND( HubOnlineStashExpand, "hub.online.stashexpand", "hub.online.stashexpand", "Buy more stash slots (the server config sets the price)",
                    (&HubOnlineDevCommandsInternal::runRequest<&HubOnlineDevCommandsInternal::requestStash<&StashRequestTracker::requestExpand>, HubOnlineDevCommandsInternal::kStashReply>));
    SW_AUTOMATION_WATCH( hubOnlineStashGold, "Hub.OnlineStashGold", "Gold in the stash of the economy kit client's cache", &HubOnlineDevContext::readSessionGetter<&HubOnlineDevCommandsInternal::getStashGold>, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineStashSlots, "Hub.OnlineStashSlots", "Stash slot count of the last stash reply", &HubOnlineDevContext::readSessionGetter<&HubOnlineDevCommandsInternal::getStashSlotCount>, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineStashDone, "Hub.OnlineStashDone", "Stash requests the server applied", &HubOnlineDevContext::readFlowGetter<&HubOnlineDevCommandsInternal::getStashCount<&StashRequestTracker::getDoneCount>>, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineStashRefused, "Hub.OnlineStashRefused", "Stash requests the server refused", &HubOnlineDevContext::readFlowGetter<&HubOnlineDevCommandsInternal::getStashCount<&StashRequestTracker::getRefusedCount>>, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineGuildDone, "Hub.OnlineGuildDone", "Guild requests the server applied", &HubOnlineDevCommandsInternal::readGuild<&JoinedGuild::getDoneCount>, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineGuildRefused, "Hub.OnlineGuildRefused", "Guild requests the server refused", &HubOnlineDevCommandsInternal::readGuild<&JoinedGuild::getRefusedCount>, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineGuildMembers, "Hub.OnlineGuildMembers", "Members of the own guild (0 without a guild)", &HubOnlineDevCommandsInternal::readGuild<&JoinedGuild::getMemberCount>, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineGuildOfficers, "Hub.OnlineGuildOfficers", "Officers of the own guild", &HubOnlineDevCommandsInternal::readGuild<&JoinedGuild::getOfficerCount>, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineGuildApplications, "Hub.OnlineGuildApplications", "Join applications the own guild can answer", &HubOnlineDevCommandsInternal::readGuild<&JoinedGuild::getApplicationCount>, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineGuildFunds, "Hub.OnlineGuildFunds", "Funds of the own guild", &HubOnlineDevCommandsInternal::readGuild<&JoinedGuild::getFunds>, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineGuildStorage, "Hub.OnlineGuildStorage", "Amount held in the own guild storage", &HubOnlineDevCommandsInternal::readGuild<&JoinedGuild::getStorageAmount>, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineGuildEndedWars, "Hub.OnlineGuildEndedWars", "Own base wars past their end that are not read again yet", &HubOnlineDevCommandsInternal::readGuild<&JoinedGuild::countEndedWars>, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineGuildWarScore, "Hub.OnlineGuildWarScore", "Score of the own side in the base wars", &HubOnlineDevCommandsInternal::readGuild<&JoinedGuild::getWarScore>, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineGuildOpenCount, "Hub.OnlineGuildOpenCount", "Open guilds the guild browse lists", &HubOnlineDevCommandsInternal::readGuild<&JoinedGuild::getOpenGuildCount>, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineGuildBuffs, "Hub.OnlineGuildBuffs", "Active buffs of the own guild", &HubOnlineDevCommandsInternal::readGuild<&JoinedGuild::countActiveBuffs>, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineGuildBases, "Hub.OnlineGuildBases", "Bases the own guild holds", &HubOnlineDevCommandsInternal::readGuild<&JoinedGuild::countOwnedBases>, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineGuildInvites, "Hub.OnlineGuildInvites", "Guild invites the account has received", &HubOnlineDevCommandsInternal::readGuild<&JoinedGuild::getInviteCount>, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineGuildAnnouncementSize, "Hub.OnlineGuildAnnouncementSize", "Bytes of the own guild announcement", &HubOnlineDevCommandsInternal::readGuild<&JoinedGuild::getAnnouncementSize>, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineGuildGrantLimit, "Hub.OnlineGuildGrantLimit", "Remaining amount of the storage grants this account gave", &HubOnlineDevCommandsInternal::readGuild<&JoinedGuild::getGrantRemaining>, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineGuildWars, "Hub.OnlineGuildWars", "Base wars the own guild takes part in", &HubOnlineDevCommandsInternal::readGuild<&JoinedGuild::countWars>, Simulation );
    SW_DEV_COMMAND( HubOnlineWallet, "hub.online.wallet", "hub.online.wallet", "Ask the economy kit for the wallet (balances and this month's paid amount)", &HubOnlineDevCommandsInternal::runWallet );
    SW_AUTOMATION_WATCH( hubEconomyMonthPaid, "Hub.EconomyMonthPaid", "Real money paid this month per the last wallet reply (-1 unknown)", &HubOnlineDevContext::readSessionGetter<&HubOnlineDevCommandsInternal::getMonthPaid>, Simulation );
    SW_AUTOMATION_WATCH( hubEconomyListingCount, "Hub.EconomyListingCount", "Listings in the last market browse reply", &HubOnlineDevContext::readSessionGetter<&HubOnlineDevCommandsInternal::countListings>, Simulation );
    SW_AUTOMATION_WATCH( hubEconomyHistoryCount, "Hub.EconomyHistoryCount", "Entries in the first purchase history page", &HubOnlineDevContext::readSessionGetter<&HubOnlineDevCommandsInternal::countHistory>, Simulation );
    SW_AUTOMATION_WATCH( hubEconomyLimitUse, "Hub.EconomyLimitUse", "Purchases of limited offers in the current period per the last wallet reply", &HubOnlineDevContext::readSessionGetter<&HubOnlineDevCommandsInternal::getLimitUse>, Simulation );
    SW_AUTOMATION_WATCH( hubEconomyItemCount, "Hub.EconomyItemCount", "Items (item.*) held in the economy kit client's wallet cache", &HubOnlineDevContext::readSessionGetter<&HubOnlineDevCommandsInternal::getItemAmount>, Simulation );
    SW_DEV_COMMAND( HubOnlineSubmitKills, "hub.online.submitkills", "hub.online.submitkills <kills>", "Submit kills to the arena_kills leaderboard as a client (the board refuses it - the match server submits)", &HubOnlineDevCommandsInternal::runSubmitKills );
    SW_DEV_COMMAND( HubOnlineJoinHub, "hub.online.joinhub", "hub.online.joinhub <hubHost:port>", "Ask for the hub server ticket (GameSettings onlineHubServerID) and join the hub with it", &HubOnlineDevCommandsInternal::runJoinHub );
    SW_DEV_COMMAND( HubOnlineTopKills, "hub.online.topkills", "hub.online.topkills [board]", "Ask a leaderboard (default arena_kills) for its top entries", &HubOnlineDevCommandsInternal::runTopKills );
    SW_DEV_COMMAND( HubOnlineLiveEvents, "hub.online.liveevents", "hub.online.liveevents", "Ask the live-ops kit for the open events of this account",
                    (&HubOnlineDevCommandsInternal::runRequest<&HubOnlineFlow::requestLiveEvents, HubOnlineDevCommandsInternal::kLiveEventsReply>));
    SW_DEV_COMMAND( HubOnlineServiceStatus, "hub.online.servicestatus", "hub.online.servicestatus", "Ask the server directory kit for announcements and maintenance windows",
                    (&HubOnlineDevCommandsInternal::runRequest<&HubOnlineFlow::requestServiceStatus, HubOnlineDevCommandsInternal::kServiceStatusReply>));

    SW_AUTOMATION_WATCH( hubOnlineLoggedIn, "Hub.OnlineLoggedIn", "1 while the account kit client is logged in", &HubOnlineDevContext::readSessionGetter<&HubOnlineDevCommandsInternal::isLoggedIn>, Simulation );
    SW_AUTOMATION_QUERY_WATCH( hubAccountResult, "Hub.AccountResult", "Result of the last account request: a LoginResult name or an OnlineError name", &HubOnlineDevContext::readFlowResult<&HubOnlineFlow::getLastAccountResult>, false, false, Simulation );
    SW_AUTOMATION_WATCH( hubAccountLastMethod, "Hub.AccountLastMethod", "Method name (Login, Resume) of the last answered account request", &HubOnlineDevContext::readFlowGetter<&HubOnlineFlow::getLastAccountMethodName>, Simulation );
    SW_AUTOMATION_WATCH( hubRevokedReason, "Hub.RevokedReason", "LoginRevokeReason name of the last time the server ended this login (None never)", &HubOnlineDevContext::readFlowGetter<&HubOnlineFlow::getRevokeReason>, Simulation );
    SW_AUTOMATION_WATCH( hubAppealCount, "Hub.AppealCount", "Appeals counted on the first sanction this player last read", &HubOnlineDevCommandsInternal::readAppealCount, Simulation );
    SW_AUTOMATION_WATCH( hubSessionMembers, "Hub.SessionMembers", "Other members of this game server session as the server last listed them", &HubOnlineDevCommandsInternal::readSessionKick<&SessionKickClient::getMemberCount>, Simulation );
    SW_AUTOMATION_WATCH( hubRemovedReason, "Hub.RemovedReason", "KickReason number of the last removal from a game server session (0 never)", &HubOnlineDevCommandsInternal::readSessionKick<&SessionKickClient::getRemovedReason>, Simulation );
    SW_AUTOMATION_WATCH( hubRemovedCount, "Hub.RemovedCount", "Times a game server removed this player (a refused rejoin counts again)", &HubOnlineDevCommandsInternal::readSessionKick<&SessionKickClient::getRemovedCount>, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineMailCount, "Hub.OnlineMailCount", "Mails in the mailbox kit client's first page cache", &HubOnlineDevContext::readSessionGetter<&HubOnlineDevCommandsInternal::countMails>, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineUnclaimedMailCount, "Hub.OnlineUnclaimedMailCount", "Mails of the cached first page that are not claimed", &HubOnlineDevContext::readSessionGetter<&HubOnlineDevCommandsInternal::countUnclaimedMails>, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineGold, "Hub.OnlineGold", "Gold balance in the economy kit client's cache", &HubOnlineDevContext::readSessionGetter<&HubOnlineDevCommandsInternal::getBalance<&GameSettings::_onlineSoftCurrency>>, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineGem, "Hub.OnlineGem", "Gem balance in the economy kit client's cache", &HubOnlineDevContext::readSessionGetter<&HubOnlineDevCommandsInternal::getBalance<&GameSettings::_onlineHardCurrency>>, Simulation );
    SW_AUTOMATION_WATCH( hubOnlinePaidGem, "Hub.OnlinePaidGem", "Paid gem balance in the economy kit client's cache", &HubOnlineDevContext::readSessionGetter<&HubOnlineDevCommandsInternal::getPaidGem>, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineMatchFound, "Hub.OnlineMatchFound", "1 once the matchmaking kit assigned this player a match", &HubOnlineDevContext::readFlowGetter<&HubOnlineDevCommandsInternal::isMatchFound>, Simulation );
    SW_AUTOMATION_WATCH( hubMatchState, "Hub.MatchState", "HubMatchState name of the match session step", &HubOnlineDevContext::readFlowGetter<&HubOnlineDevCommandsInternal::getMatchState>, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineTopKillsScore, "Hub.OnlineTopKillsScore", "Best score in the last arena_kills top list", &HubOnlineDevCommandsInternal::readTopKillsScore, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineSubmittedScoreCount, "Hub.OnlineSubmittedScoreCount", "Leaderboard score submits the server has applied", &HubOnlineDevContext::readFlowGetter<&HubOnlineFlow::getSubmittedScoreCount>, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineRefusedScoreCount, "Hub.OnlineRefusedScoreCount", "Client score submits the board refused (server submits only)", &HubOnlineDevContext::readFlowGetter<&HubOnlineFlow::getRefusedScoreCount>, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineTopKillsCount, "Hub.OnlineTopKillsCount", "Entries in the last arena_kills top list", &HubOnlineDevContext::readFlowGetter<&HubOnlineDevCommandsInternal::countTopKills>, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineSelfMailSent, "Hub.OnlineSelfMailSent", "Development mails the in-process server's store has written", &HubOnlineDevContext::readFlowGetter<&HubOnlineFlow::getSelfMailSentCount>, Simulation );
} // namespace sw

#include "HubOnlineDevCommands.cpp.gen.inl"
