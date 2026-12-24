#include "pch.h"

#include "Game/Samples/Hub/Online/Client/HubOnlineCounterComponent.h"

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
        struct HubOnlineCounterInternal
        {
            static constexpr const utf8* kPostKind     = "Post";
            static constexpr const utf8* kStashKind    = "Stash";
            static constexpr const utf8* kGuildKind    = "Guild";
            static constexpr const utf8* kChannelKind  = "Channel";
            static constexpr const utf8* kLevelNames[] = { "smooth", "normal", "crowded" }; ///< `ChannelEntry::_level` 차례
            static_assert( std::size( kLevelNames ) == ChannelEntry::kCrowdedLevel + 1 );
            /** @brief 서버 설정(`Hub.online.json`)의 `_nameKey` 가 가리키는 채널 이름입니다. 글 수집이 이 자리로 원문 표에 남깁니다. */
            static constexpr const utf8* kChannelNameKeys[] = { SW_LOCKEYREF( "Hub", "ChannelNormal" ), SW_LOCKEYREF( "Hub", "ChannelPvp" ),
                                                                SW_LOCKEYREF( "Hub", "ChannelVeteran" ) };

            static const utf8* getRoleName( GuildRole role )
            {
                return role == GuildRole::Master ? "Master" : ( role == GuildRole::Officer ? "Officer" : "Member" );
            }

            static bool isLoggedIn( const OnlineSessionSubsystem* pSession )
            {
                const AccountClient* const pAccount = pSession != nullptr ? pSession->find<AccountClient>() : nullptr;
                return pAccount != nullptr && pAccount->isLoggedIn();
            }
        };
    } // namespace

    HubOnlineCounterComponent::HubOnlineCounterComponent( GameObject& owner )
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

    HubOnlineCounterComponent::~HubOnlineCounterComponent() = default;

    void HubOnlineCounterComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _usedSubscription       = InteractableComponent::listenCompleted<&HubOnlineCounterComponent::handleUsed>( *this );
        const bool bAccountKind = _kind == hashed_string( HubOnlineCounterInternal::kStashKind ) || _kind == hashed_string( HubOnlineCounterInternal::kGuildKind );
        const bool bSingleKind  = isPost() || isChannelDesk();
        if ( bSingleKind == false && bAccountKind == false )
            SW_LOG_ERROR_ID( "HubOnlineCounter.UnknownKind", "Online counter '%#' has the unknown kind '%#' (Post, Stash, Guild or Channel)", getOwnerName().c_str(), _kind.c_str() );
    }

    void HubOnlineCounterComponent::onEndPlay()
    {
        _usedSubscription.reset();
        _screen = UIOwnedScreen{};
        Component::onEndPlay();
    }

    bool HubOnlineCounterComponent::isPost() const
    {
        return _kind == hashed_string( HubOnlineCounterInternal::kPostKind );
    }

    bool HubOnlineCounterComponent::isChannelDesk() const
    {
        return _kind == hashed_string( HubOnlineCounterInternal::kChannelKind );
    }

    bool HubOnlineCounterComponent::openPanel()
    {
        UISubsystem* const            pUI      = game::findSubsystem<UISubsystem>();
        OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
        HubOnlineFlow* const          pFlow    = game::findSubsystem<HubOnlineFlow>();
        const bool                    bMissing = pUI == nullptr || pSession == nullptr || pFlow == nullptr;
        if ( bMissing )
            return false;
        requestRefresh( *pSession, *pFlow );
        // 화면은 `_screen` 이 쥐고 이 컴포넌트와 함께 닫히므로 this 를 그대로 붙인다.
        const RowPanelScreen::RowSource   source   = SW_DELEGATE_METHOD( RowPanelScreen::RowSource, &HubOnlineCounterComponent::buildRows, this );
        const RowPanelScreen::RowAction   action   = SW_DELEGATE_METHOD( RowPanelScreen::RowAction, &HubOnlineCounterComponent::handleRow, this );
        const RowPanelScreen::RowRevision revision = SW_DELEGATE_METHOD( RowPanelScreen::RowRevision, &HubOnlineCounterComponent::computeRevision, this );
        _screen                                    = UIOwnedScreen{};
        _screen                                    = UIOwnedScreen( *pUI, RowPanelScreen::open( *pUI, _panelDocument.path(), source, action, revision ) );
        return _screen.isHeld();
    }

    void HubOnlineCounterComponent::requestRefresh( OnlineSessionSubsystem& session, HubOnlineFlow& flow ) const
    {
        if ( HubOnlineCounterInternal::isLoggedIn( &session ) == false )
            return;
        if ( isPost() )
            flow.requestMailList( session );
        else if ( isChannelDesk() )
            (void)session.get<ServerDirectoryClient>().call<ServerDirectoryMethod::ListChannels>( OnlineReplyDelegate<ServerDirectoryMethod::ListChannels>{} );
        else if ( _kind == hashed_string( HubOnlineCounterInternal::kGuildKind ) )
            flow.getGuildModel().refresh( session );
        else
            flow.requestStash( session );
    }

    bool HubOnlineCounterComponent::typeText( const string& text )
    {
        RowPanelScreen* const pScreen = static_cast<RowPanelScreen*>( _screen.find() ); // 이 컴포넌트는 `RowPanelScreen` 만 연다
        return pScreen != nullptr && pScreen->setInputText( text );
    }

    string HubOnlineCounterComponent::getTypedText() const
    {
        RowPanelScreen* const pScreen = static_cast<RowPanelScreen*>( _screen.find() );
        return pScreen != nullptr ? pScreen->getInputText() : string{};
    }

    bool HubOnlineCounterComponent::pickAction( const string& action, int32 nth )
    {
        const optional<Verb> verb = tryParseEnum<Verb>( action.c_str() );
        if ( verb.has_value() == false || *verb == Verb::None )
            return false;
        vector<PanelRow> listRow;
        buildRows( listRow );
        int32 seen = 0;
        for ( int32 row = 0; row < static_cast<int32>( listRow.size() ); ++row )
        {
            if ( listRow[static_cast<size_t>( row )]._verb != static_cast<int32>( *verb ) )
                continue;
            if ( seen++ != nth )
                continue;
            handleRow( row );
            return true;
        }
        return false;
    }

    bool HubOnlineCounterComponent::pickRow( int32 row )
    {
        vector<PanelRow> listRow;
        buildRows( listRow );
        if ( VectorUtil::isValidIndex( listRow, row ) == false || listRow[static_cast<size_t>( row )]._verb == 0 )
            return false;
        handleRow( row );
        return true;
    }

    uint64 HubOnlineCounterComponent::computeRevision() const
    {
        const OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
        const HubOnlineFlow* const          pFlow    = game::findSubsystem<HubOnlineFlow>();
        const EconomyClient* const          pEconomy = pSession != nullptr ? pSession->find<EconomyClient>() : nullptr;
        uint64                              revision = pFlow != nullptr ? pFlow->computeReplyRevision() : 0;
        if ( pEconomy != nullptr )
            revision += pEconomy->getRevision();
        if ( const ServerDirectoryClient* const pDirectory = pSession != nullptr ? pSession->find<ServerDirectoryClient>() : nullptr )
            revision += pDirectory->getChannelRevision();
        return revision + ( HubOnlineCounterInternal::isLoggedIn( pSession ) ? 1 : 0 );
    }

    void HubOnlineCounterComponent::handleUsed( const GameObject& /*user*/ )
    {
        if ( openPanel() == false )
            SW_LOG_WARNING_ID( "HubOnlineCounter.OpenRefused", "Online counter '%#' could not open - no online session", getOwnerName().c_str() );
    }

    void HubOnlineCounterComponent::addRow( string label, Verb verb, int32 argument )
    {
        _listRow.push_back( PanelRow{ std::move( label ), hashed_string{}, static_cast<int32>( verb ), argument } );
    }

    void HubOnlineCounterComponent::buildRows( vector<PanelRow>& outListRow )
    {
        _listRow.clear();
        _listShownParcel.clear();
        _listShownRecipient.clear();
        _listShownID.clear();
        _listShownName.clear();
        OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
        const HubOnlineFlow* const    pFlow    = game::findSubsystem<HubOnlineFlow>();
        if ( HubOnlineCounterInternal::isLoggedIn( pSession ) == false || pFlow == nullptr )
            addRow( "Not logged in", Verb::None, 0 );
        else if ( isPost() )
            buildPostRows( *pSession );
        else if ( isChannelDesk() )
            buildChannelRows( *pSession );
        else if ( _kind == hashed_string( HubOnlineCounterInternal::kGuildKind ) )
            buildGuildRows( *pSession, pFlow->getGuildModel() );
        else
            buildStashRows( *pSession );
        outListRow = _listRow;
    }

    void HubOnlineCounterComponent::addTargetRow( string label, Verb verb, uint64 id, string name )
    {
        addRow( std::move( label ), verb, static_cast<int32>( _listShownID.size() ) );
        _listShownID.push_back( id );
        _listShownName.push_back( std::move( name ) );
    }

    void HubOnlineCounterComponent::buildGuildRows( OnlineSessionSubsystem& session, const HubGuildModel& model )
    {
        addRow( "Refresh guild", Verb::Refresh, 0 );
        StringBuilder<constant::buffer::kMax256> line;
        if ( model.getGuildID() == 0 )
        {
            line.appendFormat( "Create guild %#", _guildName.c_str() );
            addRow( string( line.view() ), Verb::GuildCreate, 0 );
            for ( const GuildListEntry& entry : model.getBrowse()._listInvite )
            {
                line.clear();
                line.appendFormat( "Join %# (invited, %# members)", entry._name.c_str(), entry._memberCount );
                addTargetRow( string( line.view() ), Verb::GuildAccept, entry._guildID );
            }
            for ( const GuildListEntry& entry : model.getBrowse()._listOpen )
            {
                line.clear();
                line.appendFormat( "Apply to %# (%# members)", entry._name.c_str(), entry._memberCount );
                addTargetRow( string( line.view() ), Verb::GuildApply, entry._guildID );
            }
            return;
        }

        const GuildInfo&         guild    = model.getGuild();
        const GuildActivityInfo& activity = model.getActivity();
        const bool               bRecruit = activity._bMayRecruit == SW_TRUE;
        line.appendFormat( "%#   level %#   funds %#   experience %#   donated %# / %#", guild._name.c_str(), activity._level, activity._funds, activity._experience,
                           activity._donatedToday, activity._dailyDonationLimit );
        addRow( string( line.view() ), Verb::None, 0 );
        if ( guild._announcement.empty() == false )
            addRow( string( "Announcement: " ).append( guild._announcement ), Verb::None, 0 ); // 공지(256 바이트)는 줄 버퍼보다 길다
        if ( activity._bMayAnnounce == SW_TRUE )
            addRow( "Set the typed text as the guild announcement", Verb::GuildAnnounce, 0 );
        if ( bRecruit )
            addRow( "Invite the typed account name", Verb::GuildInvite, 0 );
        addRow( "Check in", Verb::GuildCheckIn, 0 );
        line.clear();
        line.appendFormat( "Donate %#", _amount );
        addRow( string( line.view() ), Verb::GuildDonate, 0 );

        for ( const GuildQuestView& quest : activity._listQuest )
        {
            line.clear();
            line.appendFormat( "Quest %#   %# / %#", quest._id.c_str(), quest._progress, quest._target );
            addRow( string( line.view() ), Verb::None, 0 );
        }
        for ( const GuildBuffView& buff : activity._listBuff )
        {
            line.clear();
            line.appendFormat( "Buff %#   +%#%%   cost %#   level %#%#", buff._id.c_str(), buff._percent, buff._cost, buff._minLevel, buff._activeUntil.count() != 0 ? "   active" : "" );
            addTargetRow( string( line.view() ), Verb::GuildBuff, 0, buff._id );
        }
        for ( const GuildBaseView& base : activity._listBase )
        {
            line.clear();
            const utf8* const pTier = base._tier == GuildBaseTier::Castle ? "Castle" : "Base";
            line.appendFormat( "%# %#   +%#%%   cost %#   owner %#", pTier, base._id.c_str(), base._percent, base._cost, base._ownerGuildID );
            if ( base._attackerGuildID != 0 )
                line.appendFormat( "   war %# (%#) vs %# (%#)", base._ownerGuildID, base._ownerScore, base._attackerGuildID, base._attackerScore );
            if ( base._attackerGuildID != 0 && HubGuildModel::isWarOver( base ) )
                line.appendFormat( "   ended (refresh to settle)" );
            addTargetRow( string( line.view() ), Verb::GuildBase, 0, base._id );
        }

        for ( const GuildMember& member : guild._listMember )
        {
            line.clear();
            line.appendFormat( "Member %#   %#", member._accountID, HubOnlineCounterInternal::getRoleName( member._role ) );
            addRow( string( line.view() ), Verb::None, 0 );
            if ( member._role >= activity._role ) // 나와 나 이상의 역할에는 할 수 있는 일이 없다
                continue;
            if ( activity._role == GuildRole::Master )
            {
                const bool bMember = member._role == GuildRole::Member;
                line.clear();
                line.appendFormat( "%# %#", bMember ? "Promote" : "Demote", member._accountID );
                addTargetRow( string( line.view() ), bMember ? Verb::GuildPromote : Verb::GuildDemote, member._accountID );
            }
            line.clear();
            line.appendFormat( "Remove %#", member._accountID );
            addTargetRow( string( line.view() ), Verb::GuildKick, member._accountID );
        }
        for ( const GuildApplication& application : model.getApplications() )
        {
            line.clear();
            line.appendFormat( "Approve application %#", application._accountID );
            addTargetRow( string( line.view() ), Verb::GuildApprove, application._accountID );
            line.clear();
            line.appendFormat( "Reject application %#", application._accountID );
            addTargetRow( string( line.view() ), Verb::GuildReject, application._accountID );
        }
        if ( bRecruit )
            addRow( guild._bOpenToApply == SW_TRUE ? "Close applications" : "Open applications", Verb::GuildOpen, guild._bOpenToApply == SW_TRUE ? 0 : 1 );

        const string& currency = session.getGameSettings()._onlineSoftCurrency;
        for ( const GuildStorageItem& item : model.getStorage() )
        {
            line.clear();
            line.appendFormat( "Take %# %# from the guild storage (holds %#)", _amount, item._assetID.getText().c_str(), item._amount );
            addTargetRow( string( line.view() ), Verb::GuildWithdraw, item._depositorID, item._assetID.getText() );
        }
        line.clear();
        line.appendFormat( "Put %# %# into the guild storage", _amount, currency.c_str() );
        addTargetRow( string( line.view() ), Verb::GuildDeposit, 0, currency );
        if ( _shareAsset.empty() == false )
        {
            line.clear();
            line.appendFormat( "Put %# %# into the guild storage", _amount, _shareAsset.c_str() );
            addTargetRow( string( line.view() ), Verb::GuildDeposit, 0, _shareAsset );
        }
        // 꺼내기 허용: 내 몫(맡긴 사람별 — 이전 불가 자산)마다 다른 멤버에게 준다. 준 것은 남은 한도와 함께 거둘 수 있다
        for ( const GuildStorageItem& item : model.getStorage() )
        {
            if ( item._depositorID != model.getAccountID() )
                continue;
            for ( const GuildMember& member : guild._listMember )
            {
                if ( member._accountID == model.getAccountID() )
                    continue;
                line.clear();
                line.appendFormat( "Let %# take up to %# %#", member._accountID, _grantLimit, item._assetID.getText().c_str() );
                addTargetRow( string( line.view() ), Verb::GuildGrant, member._accountID, item._assetID.getText() );
            }
        }
        for ( const GuildStorageGrant& grant : model.getGrants() )
        {
            line.clear();
            line.appendFormat( "Stop %# taking %# (%# left)", grant._otherID, grant._assetID.getText().c_str(), grant._remaining );
            addTargetRow( string( line.view() ), Verb::GuildRevoke, grant._otherID, grant._assetID.getText() );
        }
        addRow( "Leave the guild", Verb::GuildLeave, 0 );
    }

    void HubOnlineCounterComponent::handleGuildRow( OnlineSessionSubsystem& session, HubGuildModel& model, Verb verb, size_t argument )
    {
        const uint64 id   = VectorUtil::isValidIndex( _listShownID, static_cast<int32>( argument ) ) ? _listShownID[argument] : 0;
        const string name = VectorUtil::isValidIndex( _listShownName, static_cast<int32>( argument ) ) ? _listShownName[argument] : string{};
        switch ( verb )
        {
            case Verb::GuildCreate:
            {
                model.send<SocialMethod::GuildCreate>( session, SocialTextRequest{ _guildName } );
                break;
            }
            case Verb::GuildAccept:
            {
                model.send<SocialMethod::GuildAccept>( session, GuildIDRequest{ id } );
                break;
            }
            case Verb::GuildApply:
            {
                model.send<SocialMethod::GuildApply>( session, GuildIDRequest{ id } );
                break;
            }
            case Verb::GuildLeave:
            {
                model.send<SocialMethod::GuildLeave>( session, OnlineNoBody{} );
                break;
            }
            case Verb::GuildApprove:
            {
                model.send<SocialMethod::GuildApprove>( session, SocialAccountRequest{ id } );
                break;
            }
            case Verb::GuildReject:
            {
                model.send<SocialMethod::GuildReject>( session, SocialAccountRequest{ id } );
                break;
            }
            case Verb::GuildPromote:
            {
                model.send<SocialMethod::GuildSetRole>( session, GuildRoleRequest{ id, GuildRole::Officer } );
                break;
            }
            case Verb::GuildDemote:
            {
                model.send<SocialMethod::GuildSetRole>( session, GuildRoleRequest{ id, GuildRole::Member } );
                break;
            }
            case Verb::GuildKick:
            {
                model.send<SocialMethod::GuildKick>( session, SocialAccountRequest{ id } );
                break;
            }
            case Verb::GuildOpen:
            {
                model.send<SocialMethod::GuildSetJoinPolicy>( session, GuildJoinPolicyRequest{ static_cast<uint8>( argument != 0 ? SW_TRUE : SW_FALSE ) } );
                break;
            }
            case Verb::GuildDeposit:
            {
                model.send<SocialMethod::GuildDeposit>( session, GuildAssetRequest{ LedgerAssetID::parseOrEmpty( name ), _amount, kInvalidAccountID } );
                break;
            }
            case Verb::GuildWithdraw:
            {
                model.send<SocialMethod::GuildWithdraw>( session, GuildAssetRequest{ LedgerAssetID::parseOrEmpty( name ), _amount, id } );
                break;
            }
            case Verb::GuildCheckIn:
            {
                model.send<SocialMethod::GuildCheckIn>( session, OnlineNoBody{} );
                break;
            }
            case Verb::GuildDonate:
            {
                model.send<SocialMethod::GuildDonate>( session, GuildDonateRequest{ _amount } );
                break;
            }
            case Verb::GuildBuff:
            {
                model.send<SocialMethod::GuildActivateBuff>( session, GuildNamedRequest{ name } );
                break;
            }
            case Verb::GuildBase:
            {
                model.send<SocialMethod::GuildClaimBase>( session, GuildNamedRequest{ name } );
                break;
            }
            case Verb::GuildInvite:
            case Verb::GuildAnnounce:
            {
                const string text    = getTypedText();
                const bool   bUsable = text.empty() == false && text.size() <= static_cast<size_t>( GuildLimit::kMaxAnnouncementSize ); // 와이어 상한은 바이트다
                if ( bUsable == false )
                    SW_LOG_INFO_ID( "Hub.OnlineGuildTextRefused", "[Hub] type 1 to %# bytes of text first", GuildLimit::kMaxAnnouncementSize );
                else if ( verb == Verb::GuildInvite )
                    model.send<SocialMethod::GuildInviteByName>( session, SocialTextRequest{ text } );
                else
                    model.send<SocialMethod::GuildSetAnnouncement>( session, SocialTextRequest{ text } );
                break;
            }
            case Verb::GuildGrant:
            {
                model.send<SocialMethod::GuildGrantWithdrawal>( session, GuildWithdrawalGrantRequest{ id, LedgerAssetID::parseOrEmpty( name ), _grantLimit } );
                break;
            }
            case Verb::GuildRevoke:
            {
                model.send<SocialMethod::GuildRevokeWithdrawal>( session, GuildWithdrawalGrantRequest{ id, LedgerAssetID::parseOrEmpty( name ), 0 } );
                break;
            }
            case Verb::None:
            case Verb::Refresh:
            case Verb::ChannelMove:
            case Verb::ClaimParcel:
            case Verb::ReturnParcel:
            case Verb::Send:
            case Verb::SendCashOnDelivery:
            case Verb::StashAdd:
            case Verb::StashTake:
            case Verb::StashExpand:
            {
                break;
            }
        }
    }

    void HubOnlineCounterComponent::buildPostRows( OnlineSessionSubsystem& session )
    {
        addRow( "Refresh mail", Verb::Refresh, 0 );
        const MailboxClient* const pMailbox = session.find<MailboxClient>();
        if ( pMailbox == nullptr )
            return;
        for ( const MailView& mail : pMailbox->getMails() )
        {
            if ( mail._titleKey != MailboxProtocol::kParcelTitleKey || mail._state == ServiceMailState::Claimed )
                continue;
            const int32 parcel = static_cast<int32>( _listShownParcel.size() );
            _listShownParcel.push_back( mail );
            StringBuilder<constant::buffer::kMax256> line;
            line.appendFormat( "Claim parcel from %#", mail._senderName.c_str() );
            for ( const LedgerAssetAmount& attachment : mail._listAttachment )
            {
                line.appendFormat( "   %# %#", attachment._amount, attachment._assetID.getText().c_str() );
            }
            if ( mail._feeDue._amount > 0 )
                line.appendFormat( "   pay %#", mail._feeDue._amount );
            addRow( string( line.view() ), Verb::ClaimParcel, parcel );
            line.clear();
            line.appendFormat( "Return parcel to %#", mail._senderName.c_str() );
            addRow( string( line.view() ), Verb::ReturnParcel, parcel );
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
            const string&                            name = _listShownRecipient[static_cast<size_t>( index )];
            StringBuilder<constant::buffer::kMax256> line;
            line.appendFormat( "Send %# to %#", _amount, name.c_str() );
            addRow( string( line.view() ), Verb::Send, index );
            line.clear();
            line.appendFormat( "Send %# to %#   collect on delivery", _amount, name.c_str() );
            addRow( string( line.view() ), Verb::SendCashOnDelivery, index );
        }
    }

    void HubOnlineCounterComponent::buildChannelRows( OnlineSessionSubsystem& session )
    {
        addRow( "Refresh channels", Verb::Refresh, 0 );
        const ServerDirectoryClient* const pDirectory = session.find<ServerDirectoryClient>();
        if ( pDirectory == nullptr )
            return;
        // 판정(가득 참 · 입장 조건 · 밴)은 서버가 한다. 화면은 마지막으로 받은 목록을 보이고 옮기기를 청할 뿐이다
        const uint32 current = pDirectory->getChannelNumber();
        for ( const ChannelEntry& entry : pDirectory->getChannelList()._listChannel )
        {
            const uint8                              level = entry._level <= ChannelEntry::kCrowdedLevel ? entry._level : ChannelEntry::kCrowdedLevel;
            StringBuilder<constant::buffer::kMax256> line;
            line.appendFormat( "Channel %# %#   %#   experience %#%%", entry._number, LocalizedText::find( entry._nameKey.c_str(), entry._nameKey.c_str() ), HubOnlineCounterInternal::kLevelNames[level], entry._experiencePercent );
            if ( entry._bPlayerKill == SW_TRUE )
                line.appendFormat( "   player kill" );
            if ( entry._bOpen == SW_FALSE )
                line.appendFormat( "   closed" );
            if ( entry._number == current )
                line.appendFormat( "   (here)" );
            addRow( string( line.view() ), entry.canEnterFrom( current ) ? Verb::ChannelMove : Verb::None, static_cast<int32>( entry._number ) );
        }
    }

    void HubOnlineCounterComponent::buildStashRows( OnlineSessionSubsystem& session )
    {
        const EconomyClient* const pEconomy = session.find<EconomyClient>();
        if ( pEconomy == nullptr )
            return;
        const string&                            currency = session.getGameSettings()._onlineSoftCurrency;
        StringBuilder<constant::buffer::kMax256> line;
        line.appendFormat( "Wallet %#   shared stash %#   slots %#", pEconomy->getBalance( currency ), pEconomy->getStashAmount( currency ), pEconomy->getStashSlotCount() );
        addRow( string( line.view() ), Verb::None, 0 );
        line.clear();
        line.appendFormat( "Put %# into the stash", _amount );
        addRow( string( line.view() ), Verb::StashAdd, 0 );
        line.clear();
        line.appendFormat( "Take %# from the stash", _amount );
        addRow( string( line.view() ), Verb::StashTake, 0 );
        addRow( "Expand the stash", Verb::StashExpand, 0 );
        addRow( "Refresh stash", Verb::Refresh, 0 );
    }

    void HubOnlineCounterComponent::handleRow( int32 row )
    {
        OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
        HubOnlineFlow* const          pFlow    = game::findSubsystem<HubOnlineFlow>();
        const bool                    bUsable  = pFlow != nullptr && HubOnlineCounterInternal::isLoggedIn( pSession ) && VectorUtil::isValidIndex( _listRow, row );
        if ( bUsable == false )
            return;
        const PanelRow& pressed  = _listRow[static_cast<size_t>( row )];
        const size_t    argument = static_cast<size_t>( pressed._argument );
        switch ( static_cast<Verb>( pressed._verb ) )
        {
            case Verb::Refresh:
            {
                requestRefresh( *pSession, *pFlow );
                break;
            }
            case Verb::ChannelMove:
            {
                ChannelRequest request;
                request._number = static_cast<uint32>( argument );
                (void)pSession->get<ServerDirectoryClient>().call<ServerDirectoryMethod::EnterChannel>( request, OnlineReplyDelegate<ServerDirectoryMethod::EnterChannel>{} );
                break;
            }
            case Verb::ClaimParcel:
            {
                pFlow->requestClaimParcel( *pSession, _listShownParcel[argument]._mailKey, _listShownParcel[argument]._kind );
                break;
            }
            case Verb::ReturnParcel:
            {
                pFlow->requestReturnParcel( *pSession, _listShownParcel[argument]._mailKey, _listShownParcel[argument]._kind );
                break;
            }
            case Verb::Send:
            {
                pFlow->requestSendParcel( *pSession, _listShownRecipient[argument], _amount, false );
                break;
            }
            case Verb::SendCashOnDelivery:
            {
                pFlow->requestSendParcel( *pSession, _listShownRecipient[argument], _amount, true );
                break;
            }
            case Verb::StashAdd:
            {
                pFlow->requestStashMove( *pSession, _amount, true );
                break;
            }
            case Verb::StashTake:
            {
                pFlow->requestStashMove( *pSession, _amount, false );
                break;
            }
            case Verb::StashExpand:
            {
                pFlow->requestStashExpand( *pSession );
                break;
            }
            case Verb::None:
            {
                break;
            }
            case Verb::GuildCreate:
            case Verb::GuildAccept:
            case Verb::GuildApply:
            case Verb::GuildLeave:
            case Verb::GuildApprove:
            case Verb::GuildReject:
            case Verb::GuildPromote:
            case Verb::GuildDemote:
            case Verb::GuildKick:
            case Verb::GuildOpen:
            case Verb::GuildDeposit:
            case Verb::GuildWithdraw:
            case Verb::GuildCheckIn:
            case Verb::GuildDonate:
            case Verb::GuildBuff:
            case Verb::GuildBase:
            case Verb::GuildInvite:
            case Verb::GuildAnnounce:
            case Verb::GuildGrant:
            case Verb::GuildRevoke:
            {
                // 여는 줄의 `_argument` 는 값(열기 1 · 닫기 0)이고, 나머지 길드 줄은 `_listShownID` 의 자리다
                handleGuildRow( *pSession, pFlow->getGuildModel(), static_cast<Verb>( pressed._verb ), argument );
                break;
            }
        }
    }
} // namespace sw
