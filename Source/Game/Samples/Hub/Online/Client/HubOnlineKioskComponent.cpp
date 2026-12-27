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
            static constexpr const utf8* kPostKind     = "Post";
            static constexpr const utf8* kStashKind    = "Stash";
            static constexpr const utf8* kGuildKind    = "Guild";
            static constexpr const utf8* kChannelKind  = "Channel";
            static constexpr const utf8* kLevelNames[] = { "smooth", "normal", "crowded" }; ///< `ChannelEntry::_level` 차례
            static_assert( std::size( kLevelNames ) == ChannelEntry::kCrowdedLevel + 1 );
            /** @brief 서버 설정(`Hub.online.json`)의 `_nameKey` 가 가리키는 채널 이름입니다. 글 수집이 이 자리로 원문 표에 남깁니다. */
            [[maybe_unused]] static constexpr const utf8* kChannelNameKeys[] = { SW_LOCKEYREF( "Hub", "ChannelNormal" ), SW_LOCKEYREF( "Hub", "ChannelPvp" ),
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

            /** @brief 로그인한 온라인 세션입니다. 없으면 nullptr 입니다. */
            static OnlineSessionSubsystem* findSignedSession()
            {
                OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
                return isLoggedIn( pSession ) ? pSession : nullptr;
            }

            /** @brief 로그인한 세션으로 길드 요청 @p TMethod 를 냅니다. 세션이나 온라인 흐름이 없으면 false 입니다(결과는 서버 답이 알린다). */
            template <typename TMethod>
            static bool sendGuild( const typename TMethod::Request& request )
            {
                OnlineSessionSubsystem* const pSession = findSignedSession();
                HubOnlineFlow* const          pFlow    = pSession != nullptr ? game::findSubsystem<HubOnlineFlow>() : nullptr;
                if ( pFlow == nullptr )
                    return false;
                pFlow->getGuildModel().send<TMethod>( *pSession, request );
                return true;
            }

            /** @brief 글 칸의 @p text 가 길드 글(초대할 이름 · 공지)로 쓸 수 있는지입니다. 못 쓰면 까닭을 남깁니다. */
            static bool isGuildTextUsable( const string& text )
            {
                const bool bUsable = text.empty() == false && text.size() <= static_cast<size_t>( GuildLimit::kMaxAnnouncementSize ); // 와이어 상한은 바이트다
                if ( bUsable == false )
                    SW_LOG_INFO_ID( "Hub.OnlineGuildTextRefused", "[Hub] type 1 to %# bytes of text first", GuildLimit::kMaxAnnouncementSize );
                return bUsable;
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
        if ( action.empty() )
            return false;
        vector<PanelRow> listRow;
        populateRows( listRow );
        const optional<int32> row = RowPanelScreen::findNthRow( listRow, hashed_string( action.c_str() ), nth );
        if ( row.has_value() == false )
            return false;
        handleRow( *row );
        return true;
    }

    bool HubOnlineKioskComponent::pickRow( int32 row )
    {
        vector<PanelRow> listRow;
        populateRows( listRow );
        if ( VectorUtil::isValidIndex( listRow, row ) == false || listRow[static_cast<size_t>( row )]._command.empty() )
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

    void HubOnlineKioskComponent::addRow( string label, const utf8* pCommand, int32 argument )
    {
        _listRow.push_back( PanelRow{ std::move( label ), hashed_string{}, pCommand != nullptr ? hashed_string( pCommand ) : hashed_string{}, argument } );
    }

    uint64 HubOnlineKioskComponent::findShownID( int32 argument ) const
    {
        return VectorUtil::isValidIndex( _listShownID, argument ) ? _listShownID[static_cast<size_t>( argument )] : 0;
    }

    string HubOnlineKioskComponent::findShownName( int32 argument ) const
    {
        return VectorUtil::isValidIndex( _listShownName, argument ) ? _listShownName[static_cast<size_t>( argument )] : string{};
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
            addRow( "Not logged in", nullptr, 0 );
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

    void HubOnlineKioskComponent::addTargetRow( string label, const utf8* pCommand, uint64 id, string name )
    {
        addRow( std::move( label ), pCommand, static_cast<int32>( _listShownID.size() ) );
        _listShownID.push_back( id );
        _listShownName.push_back( std::move( name ) );
    }

    void HubOnlineKioskComponent::populateGuildRows( OnlineSessionSubsystem& session, const HubGuildModel& model )
    {
        addRow( "Refresh guild", "refresh", 0 );
        StringBuilder<constant::buffer::kMax256> line;
        if ( model.getGuildID() == 0 )
        {
            line.appendFormat( "Create guild %#", _guildName.c_str() );
            addRow( string( line.view() ), "guildCreate", 0 );
            for ( const GuildListEntry& entry : model.getBrowse()._listInvite )
            {
                line.clear();
                line.appendFormat( "Join %# (invited, %# members)", entry._name.c_str(), entry._memberCount );
                addTargetRow( string( line.view() ), "guildAccept", entry._guildID );
            }
            for ( const GuildListEntry& entry : model.getBrowse()._listOpen )
            {
                line.clear();
                line.appendFormat( "Apply to %# (%# members)", entry._name.c_str(), entry._memberCount );
                addTargetRow( string( line.view() ), "guildApply", entry._guildID );
            }
            return;
        }

        const GuildInfo&         guild    = model.getGuild();
        const GuildActivityInfo& activity = model.getActivity();
        const bool               bRecruit = activity._bMayRecruit == SW_TRUE;
        line.appendFormat( "%#   level %#   funds %#   experience %#   donated %# / %#", guild._name.c_str(), activity._level, activity._funds, activity._experience,
                           activity._donatedToday, activity._dailyDonationLimit );
        addRow( string( line.view() ), nullptr, 0 );
        if ( guild._announcement.empty() == false )
            addRow( string( "Announcement: " ).append( guild._announcement ), nullptr, 0 ); // 공지(256 바이트)는 줄 버퍼보다 길다
        if ( activity._bMayAnnounce == SW_TRUE )
            addRow( "Set the typed text as the guild announcement", "guildAnnounce", 0 );
        if ( bRecruit )
            addRow( "Invite the typed account name", "guildInvite", 0 );
        addRow( "Check in", "guildCheckIn", 0 );
        line.clear();
        line.appendFormat( "Donate %#", _amount );
        addRow( string( line.view() ), "guildDonate", 0 );

        for ( const GuildQuestView& quest : activity._listQuest )
        {
            line.clear();
            line.appendFormat( "Quest %#   %# / %#", quest._id.c_str(), quest._progress, quest._target );
            addRow( string( line.view() ), nullptr, 0 );
        }
        for ( const GuildBuffView& buff : activity._listBuff )
        {
            line.clear();
            line.appendFormat( "Buff %#   +%#%%   cost %#   level %#%#", buff._id.c_str(), buff._percent, buff._cost, buff._minLevel, buff._activeUntil.count() != 0 ? "   active" : "" );
            addTargetRow( string( line.view() ), "guildBuff", 0, buff._id );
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
            addTargetRow( string( line.view() ), "guildBase", 0, base._id );
        }

        for ( const GuildMember& member : guild._listMember )
        {
            line.clear();
            line.appendFormat( "Member %#   %#", member._accountID, HubOnlineKioskComponentInternal::getRoleName( member._role ) );
            addRow( string( line.view() ), nullptr, 0 );
            if ( member._role >= activity._role ) // 나와 나 이상의 역할에는 할 수 있는 일이 없다
                continue;
            if ( activity._role == GuildRole::Master )
            {
                const bool bMember = member._role == GuildRole::Member;
                line.clear();
                line.appendFormat( "%# %#", bMember ? "Promote" : "Demote", member._accountID );
                addTargetRow( string( line.view() ), bMember ? "guildPromote" : "guildDemote", member._accountID );
            }
            line.clear();
            line.appendFormat( "Remove %#", member._accountID );
            addTargetRow( string( line.view() ), "guildKick", member._accountID );
        }
        for ( const GuildApplication& application : model.getApplications() )
        {
            line.clear();
            line.appendFormat( "Approve application %#", application._accountID );
            addTargetRow( string( line.view() ), "guildApprove", application._accountID );
            line.clear();
            line.appendFormat( "Reject application %#", application._accountID );
            addTargetRow( string( line.view() ), "guildReject", application._accountID );
        }
        if ( bRecruit )
            addRow( guild._bOpenToApply == SW_TRUE ? "Close applications" : "Open applications", "guildOpen", guild._bOpenToApply == SW_TRUE ? 0 : 1 );

        const string& currency = session.getGameSettings()._onlineSoftCurrency;
        for ( const GuildStorageItem& item : model.getStorage() )
        {
            line.clear();
            line.appendFormat( "Take %# %# from the guild storage (holds %#)", _amount, item._assetID.getText().c_str(), item._amount );
            addTargetRow( string( line.view() ), "guildWithdraw", item._depositorID, item._assetID.getText() );
        }
        line.clear();
        line.appendFormat( "Put %# %# into the guild storage", _amount, currency.c_str() );
        addTargetRow( string( line.view() ), "guildDeposit", 0, currency );
        if ( _shareAsset.empty() == false )
        {
            line.clear();
            line.appendFormat( "Put %# %# into the guild storage", _amount, _shareAsset.c_str() );
            addTargetRow( string( line.view() ), "guildDeposit", 0, _shareAsset );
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
                addTargetRow( string( line.view() ), "guildGrant", member._accountID, item._assetID.getText() );
            }
        }
        for ( const GuildStorageGrant& grant : model.getGrants() )
        {
            line.clear();
            line.appendFormat( "Stop %# taking %# (%# left)", grant._otherID, grant._assetID.getText().c_str(), grant._remaining );
            addTargetRow( string( line.view() ), "guildRevoke", grant._otherID, grant._assetID.getText() );
        }
        addRow( "Leave the guild", "guildLeave", 0 );
    }

    bool HubOnlineKioskComponent::guildCreate( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialMethod::GuildCreate>( SocialTextRequest{ _guildName } );
    }

    bool HubOnlineKioskComponent::guildAccept( const hashed_string& /*id*/, int32 argument )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialMethod::GuildAccept>( GuildIDRequest{ findShownID( argument ) } );
    }

    bool HubOnlineKioskComponent::guildApply( const hashed_string& /*id*/, int32 argument )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialMethod::GuildApply>( GuildIDRequest{ findShownID( argument ) } );
    }

    bool HubOnlineKioskComponent::guildLeave( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialMethod::GuildLeave>( OnlineNoBody{} );
    }

    bool HubOnlineKioskComponent::guildApprove( const hashed_string& /*id*/, int32 argument )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialMethod::GuildApprove>( SocialAccountRequest{ findShownID( argument ) } );
    }

    bool HubOnlineKioskComponent::guildReject( const hashed_string& /*id*/, int32 argument )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialMethod::GuildReject>( SocialAccountRequest{ findShownID( argument ) } );
    }

    bool HubOnlineKioskComponent::guildPromote( const hashed_string& /*id*/, int32 argument )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialMethod::GuildSetRole>( GuildRoleRequest{ findShownID( argument ), GuildRole::Officer } );
    }

    bool HubOnlineKioskComponent::guildDemote( const hashed_string& /*id*/, int32 argument )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialMethod::GuildSetRole>( GuildRoleRequest{ findShownID( argument ), GuildRole::Member } );
    }

    bool HubOnlineKioskComponent::guildKick( const hashed_string& /*id*/, int32 argument )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialMethod::GuildKick>( SocialAccountRequest{ findShownID( argument ) } );
    }

    bool HubOnlineKioskComponent::guildOpen( const hashed_string& /*id*/, int32 argument )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialMethod::GuildSetJoinPolicy>( GuildJoinPolicyRequest{ static_cast<uint8>( argument != 0 ? SW_TRUE : SW_FALSE ) } );
    }

    bool HubOnlineKioskComponent::guildDeposit( const hashed_string& /*id*/, int32 argument )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialMethod::GuildDeposit>( GuildAssetRequest{ LedgerAssetID::parseOrEmpty( findShownName( argument ) ), _amount, kInvalidAccountID } );
    }

    bool HubOnlineKioskComponent::guildWithdraw( const hashed_string& /*id*/, int32 argument )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialMethod::GuildWithdraw>( GuildAssetRequest{ LedgerAssetID::parseOrEmpty( findShownName( argument ) ), _amount, findShownID( argument ) } );
    }

    bool HubOnlineKioskComponent::guildCheckIn( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialMethod::GuildCheckIn>( OnlineNoBody{} );
    }

    bool HubOnlineKioskComponent::guildDonate( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialMethod::GuildDonate>( GuildDonateRequest{ _amount } );
    }

    bool HubOnlineKioskComponent::guildBuff( const hashed_string& /*id*/, int32 argument )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialMethod::GuildActivateBuff>( GuildNamedRequest{ findShownName( argument ) } );
    }

    bool HubOnlineKioskComponent::guildBase( const hashed_string& /*id*/, int32 argument )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialMethod::GuildClaimBase>( GuildNamedRequest{ findShownName( argument ) } );
    }

    bool HubOnlineKioskComponent::guildInvite( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        const string text = getTypedText();
        return HubOnlineKioskComponentInternal::isGuildTextUsable( text ) && HubOnlineKioskComponentInternal::sendGuild<SocialMethod::GuildInviteByName>( SocialTextRequest{ text } );
    }

    bool HubOnlineKioskComponent::guildAnnounce( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        const string text = getTypedText();
        return HubOnlineKioskComponentInternal::isGuildTextUsable( text ) && HubOnlineKioskComponentInternal::sendGuild<SocialMethod::GuildSetAnnouncement>( SocialTextRequest{ text } );
    }

    bool HubOnlineKioskComponent::guildGrant( const hashed_string& /*id*/, int32 argument )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialMethod::GuildGrantWithdrawal>( GuildWithdrawalGrantRequest{ findShownID( argument ), LedgerAssetID::parseOrEmpty( findShownName( argument ) ), _grantLimit } );
    }

    bool HubOnlineKioskComponent::guildRevoke( const hashed_string& /*id*/, int32 argument )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialMethod::GuildRevokeWithdrawal>( GuildWithdrawalGrantRequest{ findShownID( argument ), LedgerAssetID::parseOrEmpty( findShownName( argument ) ), 0 } );
    }

    void HubOnlineKioskComponent::populatePostRows( OnlineSessionSubsystem& session )
    {
        addRow( "Refresh mail", "refresh", 0 );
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
            addRow( string( line.view() ), "claimParcel", parcel );
            line.clear();
            line.appendFormat( "Return parcel to %#", mail._senderName.c_str() );
            addRow( string( line.view() ), "returnParcel", parcel );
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
            addRow( string( line.view() ), "send", index );
            line.clear();
            line.appendFormat( "Send %# to %#   collect on delivery", _amount, name.c_str() );
            addRow( string( line.view() ), "sendCashOnDelivery", index );
        }
    }

    void HubOnlineKioskComponent::populateChannelRows( OnlineSessionSubsystem& session )
    {
        addRow( "Refresh channels", "refresh", 0 );
        const ServerDirectoryClient* const pDirectory = session.find<ServerDirectoryClient>();
        if ( pDirectory == nullptr )
            return;
        // 판정(가득 참 · 입장 조건 · 밴)은 서버가 한다. 화면은 마지막으로 받은 목록을 보이고 옮기기를 청할 뿐이다
        const uint32 current = pDirectory->getChannelNumber();
        for ( const ChannelEntry& entry : pDirectory->getChannelList()._listChannel )
        {
            const uint8                              level = entry._level <= ChannelEntry::kCrowdedLevel ? entry._level : ChannelEntry::kCrowdedLevel;
            StringBuilder<constant::buffer::kMax256> line;
            line.appendFormat( "Channel %# %#   %#   experience %#%%", entry._number, LocalizedText::find( entry._nameKey.c_str(), entry._nameKey.c_str() ), HubOnlineKioskComponentInternal::kLevelNames[level], entry._experiencePercent );
            if ( entry._bPlayerKill == SW_TRUE )
                line.appendFormat( "   player kill" );
            if ( entry._bOpen == SW_FALSE )
                line.appendFormat( "   closed" );
            if ( entry._number == current )
                line.appendFormat( "   (here)" );
            addRow( string( line.view() ), entry.canEnterFrom( current ) ? "channelMove" : nullptr, static_cast<int32>( entry._number ) );
        }
    }

    void HubOnlineKioskComponent::populateStashRows( OnlineSessionSubsystem& session )
    {
        const EconomyClient* const pEconomy = session.find<EconomyClient>();
        if ( pEconomy == nullptr )
            return;
        const string&                            currency = session.getGameSettings()._onlineSoftCurrency;
        StringBuilder<constant::buffer::kMax256> line;
        line.appendFormat( "Wallet %#   shared stash %#   slots %#", pEconomy->getBalance( currency ), pEconomy->getStashAmount( currency ), pEconomy->getStashSlotCount() );
        addRow( string( line.view() ), nullptr, 0 );
        line.clear();
        line.appendFormat( "Put %# into the stash", _amount );
        addRow( string( line.view() ), "stashAdd", 0 );
        line.clear();
        line.appendFormat( "Take %# from the stash", _amount );
        addRow( string( line.view() ), "stashTake", 0 );
        addRow( "Expand the stash", "stashExpand", 0 );
        addRow( "Refresh stash", "refresh", 0 );
    }

    void HubOnlineKioskComponent::handleRow( int32 row )
    {
        if ( VectorUtil::isValidIndex( _listRow, row ) == false )
            return;
        const PanelRow pressed = _listRow[static_cast<size_t>( row )]; // 사본 — 명령이 줄을 다시 만들 수 있다
        if ( pressed._command.empty() == false )
            (void)RowPanelScreen::runCommand( *this, pressed._command, pressed._id, pressed._argument ); // 로그인한 세션 · 대상이 없으면 명령이 거절한다
    }

    bool HubOnlineKioskComponent::refresh( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        OnlineSessionSubsystem* const pSession = HubOnlineKioskComponentInternal::findSignedSession();
        HubOnlineFlow* const          pFlow    = pSession != nullptr ? game::findSubsystem<HubOnlineFlow>() : nullptr;
        if ( pFlow == nullptr )
            return false;
        requestRefresh( *pSession, *pFlow );
        return true;
    }

    bool HubOnlineKioskComponent::channelMove( const hashed_string& /*id*/, int32 argument )
    {
        OnlineSessionSubsystem* const pSession = HubOnlineKioskComponentInternal::findSignedSession();
        if ( pSession == nullptr || argument < 0 )
            return false;
        ChannelRequest request;
        request._number = static_cast<uint32>( argument );
        (void)pSession->get<ServerDirectoryClient>().call<ServerDirectoryMethod::EnterChannel>( request, OnlineReplyDelegate<ServerDirectoryMethod::EnterChannel>{} );
        return true;
    }

    bool HubOnlineKioskComponent::claimParcel( const hashed_string& /*id*/, int32 argument )
    {
        OnlineSessionSubsystem* const pSession = HubOnlineKioskComponentInternal::findSignedSession();
        HubOnlineFlow* const          pFlow    = pSession != nullptr ? game::findSubsystem<HubOnlineFlow>() : nullptr;
        if ( pFlow == nullptr || VectorUtil::isValidIndex( _listShownParcel, argument ) == false )
            return false;
        pFlow->requestClaimParcel( *pSession, _listShownParcel[static_cast<size_t>( argument )]._mailKey, _listShownParcel[static_cast<size_t>( argument )]._kind );
        return true;
    }

    bool HubOnlineKioskComponent::returnParcel( const hashed_string& /*id*/, int32 argument )
    {
        OnlineSessionSubsystem* const pSession = HubOnlineKioskComponentInternal::findSignedSession();
        HubOnlineFlow* const          pFlow    = pSession != nullptr ? game::findSubsystem<HubOnlineFlow>() : nullptr;
        if ( pFlow == nullptr || VectorUtil::isValidIndex( _listShownParcel, argument ) == false )
            return false;
        pFlow->requestReturnParcel( *pSession, _listShownParcel[static_cast<size_t>( argument )]._mailKey, _listShownParcel[static_cast<size_t>( argument )]._kind );
        return true;
    }

    bool HubOnlineKioskComponent::send( const hashed_string& /*id*/, int32 argument )
    {
        OnlineSessionSubsystem* const pSession = HubOnlineKioskComponentInternal::findSignedSession();
        HubOnlineFlow* const          pFlow    = pSession != nullptr ? game::findSubsystem<HubOnlineFlow>() : nullptr;
        if ( pFlow == nullptr || VectorUtil::isValidIndex( _listShownRecipient, argument ) == false )
            return false;
        pFlow->requestSendParcel( *pSession, _listShownRecipient[static_cast<size_t>( argument )], _amount, false );
        return true;
    }

    bool HubOnlineKioskComponent::sendCashOnDelivery( const hashed_string& /*id*/, int32 argument )
    {
        OnlineSessionSubsystem* const pSession = HubOnlineKioskComponentInternal::findSignedSession();
        HubOnlineFlow* const          pFlow    = pSession != nullptr ? game::findSubsystem<HubOnlineFlow>() : nullptr;
        if ( pFlow == nullptr || VectorUtil::isValidIndex( _listShownRecipient, argument ) == false )
            return false;
        pFlow->requestSendParcel( *pSession, _listShownRecipient[static_cast<size_t>( argument )], _amount, true );
        return true;
    }

    bool HubOnlineKioskComponent::stashAdd( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        OnlineSessionSubsystem* const pSession = HubOnlineKioskComponentInternal::findSignedSession();
        HubOnlineFlow* const          pFlow    = pSession != nullptr ? game::findSubsystem<HubOnlineFlow>() : nullptr;
        if ( pFlow == nullptr )
            return false;
        pFlow->requestStashMove( *pSession, _amount, true );
        return true;
    }

    bool HubOnlineKioskComponent::stashTake( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        OnlineSessionSubsystem* const pSession = HubOnlineKioskComponentInternal::findSignedSession();
        HubOnlineFlow* const          pFlow    = pSession != nullptr ? game::findSubsystem<HubOnlineFlow>() : nullptr;
        if ( pFlow == nullptr )
            return false;
        pFlow->requestStashMove( *pSession, _amount, false );
        return true;
    }

    bool HubOnlineKioskComponent::stashExpand( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        OnlineSessionSubsystem* const pSession = HubOnlineKioskComponentInternal::findSignedSession();
        HubOnlineFlow* const          pFlow    = pSession != nullptr ? game::findSubsystem<HubOnlineFlow>() : nullptr;
        if ( pFlow == nullptr )
            return false;
        pFlow->requestStashExpand( *pSession );
        return true;
    }
} // namespace sw
