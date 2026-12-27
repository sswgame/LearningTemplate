#include "pch.h"

#include "Game/Samples/Hub/Online/Client/HubOnlineKioskComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountClient.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyClient.h"
#include "Game/Framework/Kits/Feature/Online/Mailbox/Runtime/MailboxClient.h"
#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/ServerDirectoryClient.h"
#include "Game/Framework/Kits/Feature/Online/Social/Runtime/SocialClient.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Framework/Runtime/Online/Service/OnlineSessionSubsystem.h"
#include "Game/Samples/Hub/Online/HubOnlineFlow.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct HubOnlineKioskComponentInternal
        {
            static constexpr const utf8* kPostKind      = "Post";
            static constexpr const utf8* kStashKind     = "Stash";
            static constexpr const utf8* kGuildKind     = "Guild";
            static constexpr const utf8* kChannelKind   = "Channel";
            static constexpr const utf8* kPartSeparator = "   ";                                                                                                                                ///< 한 줄에 덧붙는 조각 사이
            static constexpr const utf8* kLevelNames[]  = { SW_LOCKEYREF( "HubKiosk", "LevelSmooth" ), SW_LOCKEYREF( "HubKiosk", "LevelNormal" ), SW_LOCKEYREF( "HubKiosk", "LevelCrowded" ) }; ///< `ChannelEntry::_level` 차례의 현지화 키
            static_assert( std::size( kLevelNames ) == ChannelEntry::kCrowdedLevel + 1 );
            /** @brief 서버 설정(`Hub.online.json`)의 `_nameKey` 가 가리키는 채널 이름입니다. 글 수집이 이 자리로 원문 표에 남깁니다. */
            [[maybe_unused]] static constexpr const utf8* kChannelNameKeys[] = { SW_LOCKEYREF( "Hub", "ChannelNormal" ), SW_LOCKEYREF( "Hub", "ChannelPvp" ),
                                                                                 SW_LOCKEYREF( "Hub", "ChannelVeteran" ) };

            static const utf8* getRoleName( GuildRole role )
            {
                return role == GuildRole::Master ? SW_LOCKEYREF( "HubKiosk", "RoleMaster" ) : ( role == GuildRole::Officer ? SW_LOCKEYREF( "HubKiosk", "RoleOfficer" ) : SW_LOCKEYREF( "HubKiosk", "RoleMember" ) );
            }

            static bool isLoggedIn( const OnlineSessionSubsystem* pSession )
            {
                const AccountClient* const pAccount = pSession != nullptr ? pSession->find<AccountClient>() : nullptr;
                return pAccount != nullptr && pAccount->isLoggedIn();
            }
        };
    } // namespace

    HubOnlineKioskComponent::HubOnlineKioskComponent( GameObject& owner )
        : Component{ owner }
        , _listRow{}
        , _listShownParcel{}
        , _listShownRecipient{}
        , _listShownID{}
        , _listShownName{}
        , _screen{}
        , _usedSubscription{}
    {
        setCanEverTick( false );
    }

    HubOnlineKioskComponent::~HubOnlineKioskComponent() = default;

    void HubOnlineKioskComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _usedSubscription       = InteractableComponent::registerCompleted<&HubOnlineKioskComponent::handleUsed>( *this );
        const bool bAccountKind = _kind == hashed_string( HubOnlineKioskComponentInternal::kStashKind ) || _kind == hashed_string( HubOnlineKioskComponentInternal::kGuildKind );
        const bool bSingleKind  = isPost() || isChannelKiosk();
        if ( bSingleKind == false && bAccountKind == false )
            SW_LOG_ERROR_ID( "HubOnlineCounter.UnknownKind", "Online counter '%#' has the unknown kind '%#' (Post, Stash, Guild or Channel)", getOwnerName().c_str(), _kind.c_str() );
    }

    void HubOnlineKioskComponent::onEndPlay()
    {
        _usedSubscription.reset();
        _screen = UIOwnedScreen{};
        Component::onEndPlay();
    }

    bool HubOnlineKioskComponent::isPost() const
    {
        return _kind == hashed_string( HubOnlineKioskComponentInternal::kPostKind );
    }

    bool HubOnlineKioskComponent::isChannelKiosk() const
    {
        return _kind == hashed_string( HubOnlineKioskComponentInternal::kChannelKind );
    }

    bool HubOnlineKioskComponent::openPanel()
    {
        UISubsystem* const            pUI      = game::findSubsystem<UISubsystem>();
        OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
        HubOnlineFlow* const          pFlow    = game::findSubsystem<HubOnlineFlow>();
        const bool                    bMissing = pUI == nullptr || pSession == nullptr || pFlow == nullptr;
        if ( bMissing )
            return false;
        requestRefresh( *pSession, *pFlow );
        // 화면은 `_screen` 이 쥐고 이 컴포넌트와 함께 닫히므로 this 를 그대로 붙인다.
        const RowPanelScreen::FillRowsDelegate    source   = SW_DELEGATE_METHOD( RowPanelScreen::FillRowsDelegate, &HubOnlineKioskComponent::populateRows, this );
        const RowPanelScreen::RowClickedDelegate  action   = SW_DELEGATE_METHOD( RowPanelScreen::RowClickedDelegate, &HubOnlineKioskComponent::handleRow, this );
        const RowPanelScreen::RowRevisionDelegate revision = SW_DELEGATE_METHOD( RowPanelScreen::RowRevisionDelegate, &HubOnlineKioskComponent::computeRevision, this );
        _screen                                            = UIOwnedScreen{};
        _screen                                            = UIOwnedScreen( *pUI, RowPanelScreen::open( *pUI, _panelDocument.path(), source, action, revision ) );
        return _screen.isHeld();
    }

    void HubOnlineKioskComponent::requestRefresh( OnlineSessionSubsystem& session, HubOnlineFlow& flow ) const
    {
        if ( HubOnlineKioskComponentInternal::isLoggedIn( &session ) == false )
            return;
        if ( isPost() )
            flow.requestMailList( session );
        else if ( isChannelKiosk() )
            (void)session.get<ServerDirectoryClient>().call<ServerDirectoryMethod::ListChannels>( OnlineReplyDelegate<ServerDirectoryMethod::ListChannels>{} );
        else if ( _kind == hashed_string( HubOnlineKioskComponentInternal::kGuildKind ) )
            flow.getGuildModel().refresh( session );
        else
            flow.requestStash( session );
    }

    bool HubOnlineKioskComponent::typeText( const string& text )
    {
        RowPanelScreen* const pScreen = static_cast<RowPanelScreen*>( _screen.find() ); // 이 컴포넌트는 `RowPanelScreen` 만 연다
        return pScreen != nullptr && pScreen->setInputText( text );
    }

    string HubOnlineKioskComponent::getTypedText() const
    {
        RowPanelScreen* const pScreen = static_cast<RowPanelScreen*>( _screen.find() );
        return pScreen != nullptr ? pScreen->getInputText() : string{};
    }

    bool HubOnlineKioskComponent::pickAction( const string& action, int32 nth )
    {
        const optional<Command> verb = tryParseEnum<Command>( action.c_str() );
        if ( verb.has_value() == false || *verb == Command::None )
            return false;
        vector<PanelRow> listRow;
        populateRows( listRow );
        const optional<int32> row = RowPanelScreen::findNthRow( listRow, static_cast<int32>( *verb ), nth );
        if ( row.has_value() == false )
            return false;
        handleRow( *row );
        return true;
    }

    bool HubOnlineKioskComponent::pickRow( int32 row )
    {
        vector<PanelRow> listRow;
        populateRows( listRow );
        if ( VectorUtil::isValidIndex( listRow, row ) == false || listRow[static_cast<size_t>( row )]._command == 0 )
            return false;
        handleRow( row );
        return true;
    }

    uint64 HubOnlineKioskComponent::computeRevision() const
    {
        const OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
        const HubOnlineFlow* const          pFlow    = game::findSubsystem<HubOnlineFlow>();
        const EconomyClient* const          pEconomy = pSession != nullptr ? pSession->find<EconomyClient>() : nullptr;
        uint64                              revision = pFlow != nullptr ? pFlow->computeReplyRevision() : 0;
        if ( pEconomy != nullptr )
            revision += pEconomy->getRevision();
        if ( const ServerDirectoryClient* const pDirectory = pSession != nullptr ? pSession->find<ServerDirectoryClient>() : nullptr )
            revision += pDirectory->getChannelRevision();
        return revision + ( HubOnlineKioskComponentInternal::isLoggedIn( pSession ) ? 1 : 0 );
    }

    void HubOnlineKioskComponent::handleUsed( const GameObject& /*user*/ )
    {
        if ( openPanel() == false )
            SW_LOG_WARNING_ID( "HubOnlineCounter.OpenRefused", "Online counter '%#' could not open - no online session", getOwnerName().c_str() );
    }

    void HubOnlineKioskComponent::addRow( string label, Command verb, int32 argument )
    {
        _listRow.push_back( PanelRow{ std::move( label ), hashed_string{}, static_cast<int32>( verb ), argument } );
    }

    void HubOnlineKioskComponent::populateRows( vector<PanelRow>& outListRow )
    {
        _listRow.clear();
        _listShownParcel.clear();
        _listShownRecipient.clear();
        _listShownID.clear();
        _listShownName.clear();
        OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
        const HubOnlineFlow* const    pFlow    = game::findSubsystem<HubOnlineFlow>();
        if ( HubOnlineKioskComponentInternal::isLoggedIn( pSession ) == false || pFlow == nullptr )
            addRow( SW_LOCKEYREF( "HubShop", "NotLoggedIn" ), Command::None, 0 );
        else if ( isPost() )
            populatePostRows( *pSession );
        else if ( isChannelKiosk() )
            populateChannelRows( *pSession );
        else if ( _kind == hashed_string( HubOnlineKioskComponentInternal::kGuildKind ) )
            populateGuildRows( *pSession, pFlow->getGuildModel() );
        else
            populateStashRows( *pSession );
        outListRow = _listRow;
    }

    void HubOnlineKioskComponent::addTargetRow( string label, Command verb, uint64 id, string name )
    {
        addRow( std::move( label ), verb, static_cast<int32>( _listShownID.size() ) );
        _listShownID.push_back( id );
        _listShownName.push_back( std::move( name ) );
    }

    void HubOnlineKioskComponent::populateGuildRows( OnlineSessionSubsystem& session, const HubGuildModel& model )
    {
        // 글은 현지화 키 · 메시지로 넣고 글 위젯이 그릴 때 푼다. 길드 · 계정 · 자산 이름은 서버가 준 글 그대로다.
        addRow( SW_LOCKEYREF( "HubKiosk", "RefreshGuild" ), Command::Refresh, 0 );
        if ( model.getGuildID() == 0 )
        {
            addRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "CreateGuild" ).addText( "name", _guildName.c_str() ).str(), Command::GuildCreate, 0 );
            for ( const GuildListEntry& entry : model.getBrowse()._listInvite )
            {
                addTargetRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "JoinInvited" ).addText( "name", entry._name.c_str() ).addInteger( "members", entry._memberCount ).str(), Command::GuildAccept, entry._guildID );
            }
            for ( const GuildListEntry& entry : model.getBrowse()._listOpen )
            {
                addTargetRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "Apply" ).addText( "name", entry._name.c_str() ).addInteger( "members", entry._memberCount ).str(), Command::GuildApply, entry._guildID );
            }
            return;
        }

        const GuildInfo&         guild    = model.getGuild();
        const GuildActivityInfo& activity = model.getActivity();
        const bool               bRecruit = activity._bMayRecruit == SW_TRUE;
        addRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "GuildStatus" )
                    .addText( "name", guild._name.c_str() )
                    .addInteger( "level", activity._level )
                    .addInteger( "funds", activity._funds )
                    .addInteger( "experience", activity._experience )
                    .addInteger( "donated", activity._donatedToday )
                    .addInteger( "limit", activity._dailyDonationLimit )
                    .str(),
                Command::None, 0 );
        if ( guild._announcement.empty() == false )
            addRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "Announcement" ).addText( "text", guild._announcement ).str(), Command::None, 0 );
        if ( activity._bMayAnnounce == SW_TRUE )
            addRow( SW_LOCKEYREF( "HubKiosk", "SetAnnouncement" ), Command::GuildAnnounce, 0 );
        if ( bRecruit )
            addRow( SW_LOCKEYREF( "HubKiosk", "Invite" ), Command::GuildInvite, 0 );
        addRow( SW_LOCKEYREF( "HubKiosk", "CheckIn" ), Command::GuildCheckIn, 0 );
        addRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "Donate" ).addInteger( "amount", _amount ).str(), Command::GuildDonate, 0 );

        for ( const GuildQuestView& quest : activity._listQuest )
        {
            addRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "Quest" ).addText( "id", quest._id.c_str() ).addInteger( "progress", quest._progress ).addInteger( "target", quest._target ).str(), Command::None, 0 );
        }
        for ( const GuildBuffView& buff : activity._listBuff )
        {
            vector<string> listPart;
            listPart.push_back( SW_LOCALIZED_MESSAGE( "HubKiosk", "Buff" ).addText( "id", buff._id.c_str() ).addInteger( "percent", buff._percent ).addInteger( "cost", buff._cost ).addInteger( "level", buff._minLevel ).str() );
            if ( buff._activeUntil.count() != 0 )
                listPart.push_back( SW_LOCKEYREF( "HubKiosk", "BuffActive" ) );
            addTargetRow( LocalizedMessage::join( HubOnlineKioskComponentInternal::kPartSeparator, listPart ), Command::GuildBuff, 0, buff._id );
        }
        for ( const GuildBaseView& base : activity._listBase )
        {
            vector<string> listPart;
            listPart.push_back( SW_LOCALIZED_MESSAGE( "HubKiosk", "Base" )
                                    .addKey( "tier", base._tier == GuildBaseTier::Castle ? SW_LOCKEYREF( "HubKiosk", "BaseTierCastle" ) : SW_LOCKEYREF( "HubKiosk", "BaseTierBase" ) )
                                    .addText( "id", base._id.c_str() )
                                    .addInteger( "percent", base._percent )
                                    .addInteger( "cost", base._cost )
                                    .addInteger( "owner", static_cast<int64>( base._ownerGuildID ) )
                                    .str() );
            if ( base._attackerGuildID != 0 )
            {
                listPart.push_back( SW_LOCALIZED_MESSAGE( "HubKiosk", "BaseWar" )
                                        .addInteger( "owner", static_cast<int64>( base._ownerGuildID ) )
                                        .addInteger( "ownerScore", base._ownerScore )
                                        .addInteger( "attacker", static_cast<int64>( base._attackerGuildID ) )
                                        .addInteger( "attackerScore", base._attackerScore )
                                        .str() );
            }
            if ( base._attackerGuildID != 0 && HubGuildModel::isWarOver( base ) )
                listPart.push_back( SW_LOCKEYREF( "HubKiosk", "BaseWarEnded" ) );
            addTargetRow( LocalizedMessage::join( HubOnlineKioskComponentInternal::kPartSeparator, listPart ), Command::GuildBase, 0, base._id );
        }

        for ( const GuildMember& member : guild._listMember )
        {
            const int64 account = static_cast<int64>( member._accountID );
            addRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "Member" ).addInteger( "account", account ).addKey( "role", HubOnlineKioskComponentInternal::getRoleName( member._role ) ).str(), Command::None, 0 );
            if ( member._role >= activity._role ) // 나와 나 이상의 역할에는 할 수 있는 일이 없다
                continue;
            if ( activity._role == GuildRole::Master )
            {
                const bool       bMember = member._role == GuildRole::Member;
                LocalizedMessage label   = bMember ? SW_LOCALIZED_MESSAGE( "HubKiosk", "Promote" ) : SW_LOCALIZED_MESSAGE( "HubKiosk", "Demote" );
                addTargetRow( label.addInteger( "account", account ).str(), bMember ? Command::GuildPromote : Command::GuildDemote, member._accountID );
            }
            addTargetRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "Remove" ).addInteger( "account", account ).str(), Command::GuildKick, member._accountID );
        }
        for ( const GuildApplication& application : model.getApplications() )
        {
            const int64 account = static_cast<int64>( application._accountID );
            addTargetRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "Approve" ).addInteger( "account", account ).str(), Command::GuildApprove, application._accountID );
            addTargetRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "Reject" ).addInteger( "account", account ).str(), Command::GuildReject, application._accountID );
        }
        if ( bRecruit )
            addRow( guild._bOpenToApply == SW_TRUE ? SW_LOCKEYREF( "HubKiosk", "CloseApplications" ) : SW_LOCKEYREF( "HubKiosk", "OpenApplications" ), Command::GuildOpen, guild._bOpenToApply == SW_TRUE ? 0 : 1 );

        const string& currency = session.getGameSettings()._onlineSoftCurrency;
        for ( const GuildStorageItem& item : model.getStorage() )
        {
            const string label = SW_LOCALIZED_MESSAGE( "HubKiosk", "StorageTake" ).addInteger( "amount", _amount ).addText( "asset", item._assetID.getText() ).addInteger( "held", item._amount ).str();
            addTargetRow( label, Command::GuildWithdraw, item._depositorID, item._assetID.getText() );
        }
        addTargetRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "StoragePut" ).addInteger( "amount", _amount ).addText( "asset", currency ).str(), Command::GuildDeposit, 0, currency );
        if ( _shareAsset.empty() == false )
            addTargetRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "StoragePut" ).addInteger( "amount", _amount ).addText( "asset", _shareAsset.c_str() ).str(), Command::GuildDeposit, 0, _shareAsset );
        // 꺼내기 허용: 내 몫(맡긴 사람별 — 이전 불가 자산)마다 다른 멤버에게 준다. 준 것은 남은 한도와 함께 거둘 수 있다
        for ( const GuildStorageItem& item : model.getStorage() )
        {
            if ( item._depositorID != model.getAccountID() )
                continue;
            for ( const GuildMember& member : guild._listMember )
            {
                if ( member._accountID == model.getAccountID() )
                    continue;
                const string label = SW_LOCALIZED_MESSAGE( "HubKiosk", "Grant" ).addInteger( "account", static_cast<int64>( member._accountID ) ).addInteger( "limit", _grantLimit ).addText( "asset", item._assetID.getText() ).str();
                addTargetRow( label, Command::GuildGrant, member._accountID, item._assetID.getText() );
            }
        }
        for ( const GuildStorageGrant& grant : model.getGrants() )
        {
            const string label = SW_LOCALIZED_MESSAGE( "HubKiosk", "Revoke" ).addInteger( "account", static_cast<int64>( grant._otherID ) ).addText( "asset", grant._assetID.getText() ).addInteger( "remaining", grant._remaining ).str();
            addTargetRow( label, Command::GuildRevoke, grant._otherID, grant._assetID.getText() );
        }
        addRow( SW_LOCKEYREF( "HubKiosk", "LeaveGuild" ), Command::GuildLeave, 0 );
    }

    void HubOnlineKioskComponent::handleGuildRow( OnlineSessionSubsystem& session, HubGuildModel& model, Command verb, size_t argument )
    {
        const uint64 id   = VectorUtil::isValidIndex( _listShownID, static_cast<int32>( argument ) ) ? _listShownID[argument] : 0;
        const string name = VectorUtil::isValidIndex( _listShownName, static_cast<int32>( argument ) ) ? _listShownName[argument] : string{};
        switch ( verb )
        {
            case Command::GuildCreate:
            {
                model.send<SocialMethod::GuildCreate>( session, SocialTextRequest{ _guildName } );
                break;
            }
            case Command::GuildAccept:
            {
                model.send<SocialMethod::GuildAccept>( session, GuildIDRequest{ id } );
                break;
            }
            case Command::GuildApply:
            {
                model.send<SocialMethod::GuildApply>( session, GuildIDRequest{ id } );
                break;
            }
            case Command::GuildLeave:
            {
                model.send<SocialMethod::GuildLeave>( session, OnlineNoBody{} );
                break;
            }
            case Command::GuildApprove:
            {
                model.send<SocialMethod::GuildApprove>( session, SocialAccountRequest{ id } );
                break;
            }
            case Command::GuildReject:
            {
                model.send<SocialMethod::GuildReject>( session, SocialAccountRequest{ id } );
                break;
            }
            case Command::GuildPromote:
            {
                model.send<SocialMethod::GuildSetRole>( session, GuildRoleRequest{ id, GuildRole::Officer } );
                break;
            }
            case Command::GuildDemote:
            {
                model.send<SocialMethod::GuildSetRole>( session, GuildRoleRequest{ id, GuildRole::Member } );
                break;
            }
            case Command::GuildKick:
            {
                model.send<SocialMethod::GuildKick>( session, SocialAccountRequest{ id } );
                break;
            }
            case Command::GuildOpen:
            {
                model.send<SocialMethod::GuildSetJoinPolicy>( session, GuildJoinPolicyRequest{ static_cast<uint8>( argument != 0 ? SW_TRUE : SW_FALSE ) } );
                break;
            }
            case Command::GuildDeposit:
            {
                model.send<SocialMethod::GuildDeposit>( session, GuildAssetRequest{ LedgerAssetID::parseOrEmpty( name ), _amount, kInvalidAccountID } );
                break;
            }
            case Command::GuildWithdraw:
            {
                model.send<SocialMethod::GuildWithdraw>( session, GuildAssetRequest{ LedgerAssetID::parseOrEmpty( name ), _amount, id } );
                break;
            }
            case Command::GuildCheckIn:
            {
                model.send<SocialMethod::GuildCheckIn>( session, OnlineNoBody{} );
                break;
            }
            case Command::GuildDonate:
            {
                model.send<SocialMethod::GuildDonate>( session, GuildDonateRequest{ _amount } );
                break;
            }
            case Command::GuildBuff:
            {
                model.send<SocialMethod::GuildActivateBuff>( session, GuildNamedRequest{ name } );
                break;
            }
            case Command::GuildBase:
            {
                model.send<SocialMethod::GuildClaimBase>( session, GuildNamedRequest{ name } );
                break;
            }
            case Command::GuildInvite:
            case Command::GuildAnnounce:
            {
                const string text    = getTypedText();
                const bool   bUsable = text.empty() == false && text.size() <= static_cast<size_t>( GuildLimit::kMaxAnnouncementSize ); // 와이어 상한은 바이트다
                if ( bUsable == false )
                    SW_LOG_INFO_ID( "Hub.OnlineGuildTextRefused", "[Hub] type 1 to %# bytes of text first", GuildLimit::kMaxAnnouncementSize );
                else if ( verb == Command::GuildInvite )
                    model.send<SocialMethod::GuildInviteByName>( session, SocialTextRequest{ text } );
                else
                    model.send<SocialMethod::GuildSetAnnouncement>( session, SocialTextRequest{ text } );
                break;
            }
            case Command::GuildGrant:
            {
                model.send<SocialMethod::GuildGrantWithdrawal>( session, GuildWithdrawalGrantRequest{ id, LedgerAssetID::parseOrEmpty( name ), _grantLimit } );
                break;
            }
            case Command::GuildRevoke:
            {
                model.send<SocialMethod::GuildRevokeWithdrawal>( session, GuildWithdrawalGrantRequest{ id, LedgerAssetID::parseOrEmpty( name ), 0 } );
                break;
            }
            default: // 길드 줄이 아닌 요청은 `handleRow` 가 맡는다
            {
                break;
            }
        }
    }

    void HubOnlineKioskComponent::populatePostRows( OnlineSessionSubsystem& session )
    {
        addRow( SW_LOCKEYREF( "HubKiosk", "RefreshMail" ), Command::Refresh, 0 );
        const MailboxClient* const pMailbox = session.find<MailboxClient>();
        if ( pMailbox == nullptr )
            return;
        for ( const MailView& mail : pMailbox->getMails() )
        {
            if ( mail._titleKey != MailboxProtocol::kParcelTitleKey || mail._state == ServiceMailState::Claimed )
                continue;
            const int32 parcel = static_cast<int32>( _listShownParcel.size() );
            _listShownParcel.push_back( mail );
            vector<string> listPart;
            listPart.push_back( SW_LOCALIZED_MESSAGE( "HubKiosk", "ClaimParcel" ).addText( "sender", mail._senderName.c_str() ).str() );
            for ( const LedgerAssetAmount& attachment : mail._listAttachment )
            {
                StringBuilder<constant::buffer::kMax256> line;
                line.appendFormat( "%# %#", attachment._amount, attachment._assetID.getText().c_str() );
                listPart.push_back( LocalizedMessage::literal( line.view() ) );
            }
            if ( mail._feeDue._amount > 0 )
                listPart.push_back( SW_LOCALIZED_MESSAGE( "HubKiosk", "ParcelFee" ).addInteger( "fee", mail._feeDue._amount ).str() );
            addRow( LocalizedMessage::join( HubOnlineKioskComponentInternal::kPartSeparator, listPart ), Command::ClaimParcel, parcel );
            addRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "ReturnParcel" ).addText( "sender", mail._senderName.c_str() ).str(), Command::ReturnParcel, parcel );
        }
        // 받는 이: 주소록(데이터) · 우편을 보낸 사람. 친구 목록의 접속 상태에는 표시 이름이 없다
        _listShownRecipient = _listRecipient;
        for ( const MailView& mail : pMailbox->getMails() )
        {
            if ( mail._titleKey == MailboxProtocol::kParcelTitleKey && VectorUtil::contains( _listShownRecipient, mail._senderName ) == false )
                _listShownRecipient.push_back( mail._senderName );
        }
        for ( int32 index = 0; index < static_cast<int32>( _listShownRecipient.size() ); ++index )
        {
            const string& name = _listShownRecipient[static_cast<size_t>( index )];
            addRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "Send" ).addInteger( "amount", _amount ).addText( "name", name ).str(), Command::Send, index );
            addRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "SendCod" ).addInteger( "amount", _amount ).addText( "name", name ).str(), Command::SendCashOnDelivery, index );
        }
    }

    void HubOnlineKioskComponent::populateChannelRows( OnlineSessionSubsystem& session )
    {
        addRow( SW_LOCKEYREF( "HubKiosk", "RefreshChannels" ), Command::Refresh, 0 );
        const ServerDirectoryClient* const pDirectory = session.find<ServerDirectoryClient>();
        if ( pDirectory == nullptr )
            return;
        // 판정(가득 참 · 입장 조건 · 밴)은 서버가 한다. 화면은 마지막으로 받은 목록을 보이고 옮기기를 청할 뿐이다
        const uint32 current = pDirectory->getChannelNumber();
        for ( const ChannelEntry& entry : pDirectory->getChannelList()._listChannel )
        {
            const uint8    level = entry._level <= ChannelEntry::kCrowdedLevel ? entry._level : ChannelEntry::kCrowdedLevel;
            vector<string> listPart;
            listPart.push_back( SW_LOCALIZED_MESSAGE( "HubKiosk", "Channel" )
                                    .addInteger( "number", entry._number )
                                    .addKey( "name", entry._nameKey.c_str() )
                                    .addKey( "level", HubOnlineKioskComponentInternal::kLevelNames[level] )
                                    .addInteger( "experience", entry._experiencePercent )
                                    .str() );
            if ( entry._bPlayerKill == SW_TRUE )
                listPart.push_back( SW_LOCKEYREF( "HubKiosk", "ChannelPlayerKill" ) );
            if ( entry._bOpen == SW_FALSE )
                listPart.push_back( SW_LOCKEYREF( "HubKiosk", "ChannelClosed" ) );
            if ( entry._number == current )
                listPart.push_back( SW_LOCKEYREF( "HubKiosk", "ChannelHere" ) );
            addRow( LocalizedMessage::join( HubOnlineKioskComponentInternal::kPartSeparator, listPart ), entry.canEnterFrom( current ) ? Command::ChannelMove : Command::None, static_cast<int32>( entry._number ) );
        }
    }

    void HubOnlineKioskComponent::populateStashRows( OnlineSessionSubsystem& session )
    {
        const EconomyClient* const pEconomy = session.find<EconomyClient>();
        if ( pEconomy == nullptr )
            return;
        const string& currency = session.getGameSettings()._onlineSoftCurrency;
        addRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "StashStatus" ).addInteger( "wallet", pEconomy->getBalance( currency ) ).addInteger( "stash", pEconomy->getStashAmount( currency ) ).addInteger( "slots", pEconomy->getStashSlotCount() ).str(), Command::None, 0 );
        addRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "StashPut" ).addInteger( "amount", _amount ).str(), Command::StashAdd, 0 );
        addRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "StashTake" ).addInteger( "amount", _amount ).str(), Command::StashTake, 0 );
        addRow( SW_LOCKEYREF( "HubKiosk", "StashExpand" ), Command::StashExpand, 0 );
        addRow( SW_LOCKEYREF( "HubKiosk", "RefreshStash" ), Command::Refresh, 0 );
    }

    void HubOnlineKioskComponent::handleRow( int32 row )
    {
        OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
        HubOnlineFlow* const          pFlow    = game::findSubsystem<HubOnlineFlow>();
        const bool                    bUsable  = pFlow != nullptr && HubOnlineKioskComponentInternal::isLoggedIn( pSession ) && VectorUtil::isValidIndex( _listRow, row );
        if ( bUsable == false )
            return;
        const PanelRow& pressed  = _listRow[static_cast<size_t>( row )];
        const size_t    argument = static_cast<size_t>( pressed._argument );
        switch ( static_cast<Command>( pressed._command ) )
        {
            case Command::Refresh:
            {
                requestRefresh( *pSession, *pFlow );
                break;
            }
            case Command::ChannelMove:
            {
                ChannelRequest request;
                request._number = static_cast<uint32>( argument );
                (void)pSession->get<ServerDirectoryClient>().call<ServerDirectoryMethod::EnterChannel>( request, OnlineReplyDelegate<ServerDirectoryMethod::EnterChannel>{} );
                break;
            }
            case Command::ClaimParcel:
            {
                pFlow->requestClaimParcel( *pSession, _listShownParcel[argument]._mailKey, _listShownParcel[argument]._kind );
                break;
            }
            case Command::ReturnParcel:
            {
                pFlow->requestReturnParcel( *pSession, _listShownParcel[argument]._mailKey, _listShownParcel[argument]._kind );
                break;
            }
            case Command::Send:
            {
                pFlow->requestSendParcel( *pSession, _listShownRecipient[argument], _amount, false );
                break;
            }
            case Command::SendCashOnDelivery:
            {
                pFlow->requestSendParcel( *pSession, _listShownRecipient[argument], _amount, true );
                break;
            }
            case Command::StashAdd:
            {
                pFlow->requestStashMove( *pSession, _amount, true );
                break;
            }
            case Command::StashTake:
            {
                pFlow->requestStashMove( *pSession, _amount, false );
                break;
            }
            case Command::StashExpand:
            {
                pFlow->requestStashExpand( *pSession );
                break;
            }
            case Command::None:
            {
                break;
            }
            default: // 나머지는 길드 줄이다(`handleGuildRow` 의 갈래)
            {
                // 여는 줄의 `_argument` 는 값(열기 1 · 닫기 0)이고, 나머지 길드 줄은 `_listShownID` 의 자리다
                handleGuildRow( *pSession, pFlow->getGuildModel(), static_cast<Command>( pressed._command ), argument );
                break;
            }
        }
    }
} // namespace sw
