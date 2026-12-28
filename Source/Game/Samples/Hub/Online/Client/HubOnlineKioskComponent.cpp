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
#include "Game/Samples/Hub/Online/Client/HubReplyState.h"
#include "Game/Samples/Hub/Online/HubOnlineFlow.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct HubOnlineKioskComponentInternal
        {
            static constexpr const utf8* kPostType      = "Post";
            static constexpr const utf8* kStashType     = "Stash";
            static constexpr const utf8* kGuildType     = "Guild";
            static constexpr const utf8* kChannelType   = "Channel";
            static constexpr const utf8* kLobbyType     = "Lobby";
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

            /** @brief 로그인한 세션으로 길드 요청 @p TMethod 를 냅니다. 세션이나 온라인 흐름이 없으면 false 입니다(결과는 서버 답이 알린다). */
            template <typename TMethod>
            static bool sendGuild( const typename TMethod::Request& request )
            {
                OnlineSessionSubsystem* const pSession = AccountClient::findSignedSession();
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
        , _rows{}
        , _shownParcels{}
        , _shownRecipients{}
        , _shownIDs{}
        , _shownNames{}
        , _screen{}
        , _replyState{ make_shared<HubReplyState>() }
        , _usedSubscription{}
    {
        setCanEverTick( false );
    }

    HubOnlineKioskComponent::~HubOnlineKioskComponent() = default;

    void HubOnlineKioskComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _usedSubscription       = InteractableComponent::registerCompleted<&HubOnlineKioskComponent::handleUsed>( *this );
        const bool bAccountType = _type == hashed_string( HubOnlineKioskComponentInternal::kStashType ) || _type == hashed_string( HubOnlineKioskComponentInternal::kGuildType );
        const bool bSingleType  = isPost() || isChannelKiosk() || isLobbyKiosk();
        if ( bSingleType == false && bAccountType == false )
            SW_LOG_ERROR_ID( "HubOnlineCounter.UnknownType", "Online counter '%#' has the unknown type '%#' (Post, Stash, Guild, Channel or Lobby)", getOwnerName().c_str(), _type.c_str() );
    }

    void HubOnlineKioskComponent::onEndPlay()
    {
        _usedSubscription.reset();
        _screen = UIOwnedScreen{};
        Component::onEndPlay();
    }

    bool HubOnlineKioskComponent::isPost() const
    {
        return _type == hashed_string( HubOnlineKioskComponentInternal::kPostType );
    }

    bool HubOnlineKioskComponent::isChannelKiosk() const
    {
        return _type == hashed_string( HubOnlineKioskComponentInternal::kChannelType );
    }

    bool HubOnlineKioskComponent::isLobbyKiosk() const
    {
        return _type == hashed_string( HubOnlineKioskComponentInternal::kLobbyType );
    }

    bool HubOnlineKioskComponent::openPanel()
    {
        UISubsystem* const            pUI      = game::findSubsystem<UISubsystem>();
        OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
        HubOnlineFlow* const          pFlow    = game::findSubsystem<HubOnlineFlow>();
        const bool                    bMissing = pUI == nullptr || pSession == nullptr || pFlow == nullptr;
        if ( bMissing )
            return false;
        _replyState->_lastResult.clear();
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
        if ( AccountClient::findSignedSession() == nullptr )
            return;
        if ( isPost() )
        {
            flow.requestMailList( session );
        }
        else if ( isChannelKiosk() )
        {
            _replyState->beginRefresh();
            HubReplyState::sendRead<ServerDirectoryMethod::ListChannels>( session.get<ServerDirectoryClient>(), OnlineNoBody{}, _replyState );
        }
        else if ( _type == hashed_string( HubOnlineKioskComponentInternal::kGuildType ) )
        {
            flow.getGuildModel().refresh( session );
        }
        else if ( isLobbyKiosk() )
        {
            flow.requestLobbyList( session, _lobbyMode );
        }
        else
        {
            flow.requestStash( session );
        }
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
        vector<PanelRow> rows;
        populateRows( rows );
        const optional<int32> row = RowPanelScreen::findNthRow( rows, hashed_string( action.c_str() ), nth );
        if ( row.has_value() == false )
            return false;
        handleRow( *row );
        return true;
    }

    bool HubOnlineKioskComponent::pickRow( int32 row )
    {
        vector<PanelRow> rows;
        populateRows( rows );
        if ( VectorUtil::isValidIndex( rows, row ) == false || rows[static_cast<size_t>( row )]._command.empty() )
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
        revision += _replyState->_replyCount;
        return revision + ( AccountClient::findSignedSession() != nullptr ? 1 : 0 );
    }

    void HubOnlineKioskComponent::handleUsed( const GameObject& /*user*/ )
    {
        if ( openPanel() == false )
            SW_LOG_WARNING_ID( "HubOnlineCounter.OpenRefused", "Online counter '%#' could not open - no online session", getOwnerName().c_str() );
    }

    void HubOnlineKioskComponent::addRow( string label, const utf8* pCommand, int32 argument )
    {
        _rows.push_back( PanelRow{ std::move( label ), hashed_string{}, PanelRow::makeCommand( pCommand ), argument } );
    }

    uint64 HubOnlineKioskComponent::findShownID( int32 argument ) const
    {
        return VectorUtil::isValidIndex( _shownIDs, argument ) ? _shownIDs[static_cast<size_t>( argument )] : 0;
    }

    string HubOnlineKioskComponent::findShownName( int32 argument ) const
    {
        return VectorUtil::isValidIndex( _shownNames, argument ) ? _shownNames[static_cast<size_t>( argument )] : string{};
    }

    void HubOnlineKioskComponent::populateRows( vector<PanelRow>& outRows )
    {
        _rows.clear();
        _shownParcels.clear();
        _shownRecipients.clear();
        _shownIDs.clear();
        _shownNames.clear();
        OnlineSessionSubsystem* const pSession = AccountClient::findSignedSession();
        const HubOnlineFlow* const    pFlow    = game::findSubsystem<HubOnlineFlow>();
        if ( pSession == nullptr || pFlow == nullptr )
            addRow( SW_LOCKEYREF( "HubShop", "NotLoggedIn" ), nullptr, 0 );
        else if ( isPost() )
            populatePostRows( *pSession );
        else if ( isChannelKiosk() )
            populateChannelRows( *pSession );
        else if ( _type == hashed_string( HubOnlineKioskComponentInternal::kGuildType ) )
            populateGuildRows( *pSession, pFlow->getGuildModel() );
        else if ( isLobbyKiosk() )
            populateLobbyRows( *pSession, *pFlow );
        else
            populateStashRows( *pSession );
        outRows = _rows;
    }

    void HubOnlineKioskComponent::addTargetRow( string label, const utf8* pCommand, uint64 id, string name )
    {
        addRow( std::move( label ), pCommand, static_cast<int32>( _shownIDs.size() ) );
        _shownIDs.push_back( id );
        _shownNames.push_back( std::move( name ) );
    }

    void HubOnlineKioskComponent::populateGuildRows( OnlineSessionSubsystem& session, const HubGuildModel& model )
    {
        // 글은 현지화 키 · 메시지로 넣고 글 위젯이 그릴 때 푼다. 길드 · 계정 · 자산 이름은 서버가 준 글 그대로다.
        addRow( SW_LOCKEYREF( "HubKiosk", "RefreshGuild" ), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, refresh ), 0 );
        if ( model.getGuildID() == 0 )
        {
            addRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "CreateGuild" ).addText( "name", _guildName.c_str() ).str(), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, guildCreate ), 0 );
            for ( const GuildListEntry& entry : model.getBrowse()._invites )
            {
                addTargetRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "JoinInvited" ).addText( "name", entry._name.c_str() ).addInteger( "members", entry._memberCount ).str(), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, guildAccept ), entry._guildID );
            }
            for ( const GuildListEntry& entry : model.getBrowse()._openList )
            {
                addTargetRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "Apply" ).addText( "name", entry._name.c_str() ).addInteger( "members", entry._memberCount ).str(), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, guildApply ), entry._guildID );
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
                nullptr, 0 );
        if ( guild._announcement.empty() == false )
            addRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "Announcement" ).addText( "text", guild._announcement ).str(), nullptr, 0 );
        if ( activity._bMayAnnounce == SW_TRUE )
            addRow( SW_LOCKEYREF( "HubKiosk", "SetAnnouncement" ), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, guildAnnounce ), 0 );
        if ( bRecruit )
            addRow( SW_LOCKEYREF( "HubKiosk", "Invite" ), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, guildInvite ), 0 );
        addRow( SW_LOCKEYREF( "HubKiosk", "CheckIn" ), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, guildCheckIn ), 0 );
        addRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "Donate" ).addInteger( "amount", _amount ).str(), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, guildDonate ), 0 );

        for ( const GuildQuestView& quest : activity._quests )
        {
            addRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "Quest" ).addText( "id", quest._id.c_str() ).addInteger( "progress", quest._progress ).addInteger( "target", quest._target ).str(), nullptr, 0 );
        }
        for ( const GuildBuffView& buff : activity._buffs )
        {
            vector<string> parts;
            parts.push_back( SW_LOCALIZED_MESSAGE( "HubKiosk", "Buff" ).addText( "id", buff._id.c_str() ).addInteger( "percent", buff._percent ).addInteger( "cost", buff._cost ).addInteger( "level", buff._minLevel ).str() );
            if ( buff._activeUntil.count() != 0 )
                parts.push_back( SW_LOCKEYREF( "HubKiosk", "BuffActive" ) );
            addTargetRow( LocalizedMessage::join( HubOnlineKioskComponentInternal::kPartSeparator, parts ), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, guildBuff ), 0, buff._id );
        }
        for ( const GuildBaseView& base : activity._bases )
        {
            vector<string> parts;
            parts.push_back( SW_LOCALIZED_MESSAGE( "HubKiosk", "Base" )
                                 .addKey( "tier", base._tier == GuildBaseTier::Castle ? SW_LOCKEYREF( "HubKiosk", "BaseTierCastle" ) : SW_LOCKEYREF( "HubKiosk", "BaseTierBase" ) )
                                 .addText( "id", base._id.c_str() )
                                 .addInteger( "percent", base._percent )
                                 .addInteger( "cost", base._cost )
                                 .addInteger( "owner", static_cast<int64>( base._ownerGuildID ) )
                                 .str() );
            if ( base._attackerGuildID != 0 )
            {
                parts.push_back( SW_LOCALIZED_MESSAGE( "HubKiosk", "BaseWar" )
                                     .addInteger( "owner", static_cast<int64>( base._ownerGuildID ) )
                                     .addInteger( "ownerScore", base._ownerScore )
                                     .addInteger( "attacker", static_cast<int64>( base._attackerGuildID ) )
                                     .addInteger( "attackerScore", base._attackerScore )
                                     .str() );
            }
            if ( base._attackerGuildID != 0 && HubGuildModel::isWarOver( base ) )
                parts.push_back( SW_LOCKEYREF( "HubKiosk", "BaseWarEnded" ) );
            addTargetRow( LocalizedMessage::join( HubOnlineKioskComponentInternal::kPartSeparator, parts ), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, guildBase ), 0, base._id );
        }

        for ( const GuildMember& member : guild._members )
        {
            const int64 account = static_cast<int64>( member._accountID );
            addRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "Member" ).addInteger( "account", account ).addKey( "role", HubOnlineKioskComponentInternal::getRoleName( member._role ) ).str(), nullptr, 0 );
            if ( member._role >= activity._role ) // 나와 나 이상의 역할에는 할 수 있는 일이 없다
                continue;
            if ( activity._role == GuildRole::Master )
            {
                const bool       bMember = member._role == GuildRole::Member;
                LocalizedMessage label   = bMember ? SW_LOCALIZED_MESSAGE( "HubKiosk", "Promote" ) : SW_LOCALIZED_MESSAGE( "HubKiosk", "Demote" );
                addTargetRow( label.addInteger( "account", account ).str(), bMember ? SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, guildPromote ) : SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, guildDemote ), member._accountID );
            }
            addTargetRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "Remove" ).addInteger( "account", account ).str(), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, guildKick ), member._accountID );
        }
        for ( const GuildApplication& application : model.getApplications() )
        {
            const int64 account = static_cast<int64>( application._accountID );
            addTargetRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "Approve" ).addInteger( "account", account ).str(), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, guildApprove ), application._accountID );
            addTargetRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "Reject" ).addInteger( "account", account ).str(), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, guildReject ), application._accountID );
        }
        if ( bRecruit )
            addRow( guild._bOpenToApply == SW_TRUE ? SW_LOCKEYREF( "HubKiosk", "CloseApplications" ) : SW_LOCKEYREF( "HubKiosk", "OpenApplications" ), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, guildOpen ), guild._bOpenToApply == SW_TRUE ? 0 : 1 );

        const string& currency = session.getGameSettings()._onlineSoftCurrency;
        for ( const GuildStorageItem& item : model.getStorage() )
        {
            const string label = SW_LOCALIZED_MESSAGE( "HubKiosk", "StorageTake" ).addInteger( "amount", _amount ).addText( "asset", item._assetID.getText() ).addInteger( "held", item._amount ).str();
            addTargetRow( label, SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, guildWithdraw ), item._depositorID, item._assetID.getText() );
        }
        addTargetRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "StoragePut" ).addInteger( "amount", _amount ).addText( "asset", currency ).str(), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, guildDeposit ), 0, currency );
        if ( _shareAsset.empty() == false )
            addTargetRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "StoragePut" ).addInteger( "amount", _amount ).addText( "asset", _shareAsset.c_str() ).str(), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, guildDeposit ), 0, _shareAsset );
        // 꺼내기 허용: 내 몫(맡긴 사람별 — 이전 불가 자산)마다 다른 멤버에게 준다. 준 것은 남은 한도와 함께 거둘 수 있다
        for ( const GuildStorageItem& item : model.getStorage() )
        {
            if ( item._depositorID != model.getAccountID() )
                continue;
            for ( const GuildMember& member : guild._members )
            {
                if ( member._accountID == model.getAccountID() )
                    continue;
                const string label = SW_LOCALIZED_MESSAGE( "HubKiosk", "Grant" ).addInteger( "account", static_cast<int64>( member._accountID ) ).addInteger( "limit", _grantLimit ).addText( "asset", item._assetID.getText() ).str();
                addTargetRow( label, SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, guildGrant ), member._accountID, item._assetID.getText() );
            }
        }
        for ( const GuildStorageGrant& grant : model.getGrants() )
        {
            const string label = SW_LOCALIZED_MESSAGE( "HubKiosk", "Revoke" ).addInteger( "account", static_cast<int64>( grant._otherID ) ).addText( "asset", grant._assetID.getText() ).addInteger( "remaining", grant._remaining ).str();
            addTargetRow( label, SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, guildRevoke ), grant._otherID, grant._assetID.getText() );
        }
        addRow( SW_LOCKEYREF( "HubKiosk", "LeaveGuild" ), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, guildLeave ), 0 );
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
        addRow( SW_LOCKEYREF( "HubKiosk", "RefreshMail" ), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, refresh ), 0 );
        const MailboxClient* const pMailbox = session.find<MailboxClient>();
        if ( pMailbox == nullptr )
            return;
        for ( const MailView& mail : pMailbox->getMails() )
        {
            if ( mail._titleKey != MailboxProtocol::kParcelTitleKey || mail._state == ServiceMailState::Claimed )
                continue;
            const int32 parcel = static_cast<int32>( _shownParcels.size() );
            _shownParcels.push_back( mail );
            vector<string> parts;
            parts.push_back( SW_LOCALIZED_MESSAGE( "HubKiosk", "ClaimParcel" ).addText( "sender", mail._senderName.c_str() ).str() );
            for ( const LedgerAssetAmount& attachment : mail._attachments )
            {
                StringBuilder<constant::buffer::kMax256> line;
                line.appendFormat( "%# %#", attachment._amount, attachment._assetID.getText().c_str() );
                parts.push_back( LocalizedMessage::literal( line.view() ) );
            }
            if ( mail._feeDue._amount > 0 )
                parts.push_back( SW_LOCALIZED_MESSAGE( "HubKiosk", "ParcelFee" ).addInteger( "fee", mail._feeDue._amount ).str() );
            addRow( LocalizedMessage::join( HubOnlineKioskComponentInternal::kPartSeparator, parts ), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, claimParcel ), parcel );
            addRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "ReturnParcel" ).addText( "sender", mail._senderName.c_str() ).str(), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, returnParcel ), parcel );
        }
        // 받는 이: 주소록(데이터) · 우편을 보낸 사람. 친구 목록의 접속 상태에는 표시 이름이 없다
        _shownRecipients = _recipients;
        for ( const MailView& mail : pMailbox->getMails() )
        {
            if ( mail._titleKey == MailboxProtocol::kParcelTitleKey && VectorUtil::contains( _shownRecipients, mail._senderName ) == false )
                _shownRecipients.push_back( mail._senderName );
        }
        for ( int32 index = 0; index < static_cast<int32>( _shownRecipients.size() ); ++index )
        {
            const string& name = _shownRecipients[static_cast<size_t>( index )];
            addRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "Send" ).addInteger( "amount", _amount ).addText( "name", name ).str(), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, send ), index );
            addRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "SendCod" ).addInteger( "amount", _amount ).addText( "name", name ).str(), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, sendCashOnDelivery ), index );
        }
    }

    void HubOnlineKioskComponent::populateChannelRows( OnlineSessionSubsystem& session )
    {
        addRow( SW_LOCKEYREF( "HubKiosk", "RefreshChannels" ), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, refresh ), 0 );
        if ( _replyState->getShownResult().empty() == false )
            addRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "ChannelRefused" ).addText( "result", _replyState->getShownResult() ).str(), nullptr, 0 );
        const ServerDirectoryClient* const pDirectory = session.find<ServerDirectoryClient>();
        if ( pDirectory == nullptr )
            return;
        if ( const optional<ChannelResult>& dropped = pDirectory->getQueueDropReason() )
            addRow( *dropped == ChannelResult::QueueTimedOut ? SW_LOCKEYREF( "HubKiosk", "ChannelQueueTimedOut" ) : SW_LOCKEYREF( "HubKiosk", "ChannelQueueClosed" ), nullptr, 0 );
        // 판정(가득 참 · 입장 조건 · 밴)은 서버가 한다. 화면은 마지막으로 받은 목록을 보이고 옮기기를 청할 뿐이다
        const uint32 current = pDirectory->getChannelNumber();
        for ( const ChannelEntry& entry : pDirectory->getChannelList()._channels )
        {
            const uint8    level = entry._level <= ChannelEntry::kCrowdedLevel ? entry._level : ChannelEntry::kCrowdedLevel;
            vector<string> parts;
            parts.push_back( SW_LOCALIZED_MESSAGE( "HubKiosk", "Channel" )
                                 .addInteger( "number", entry._number )
                                 .addKey( "name", entry._nameKey.c_str() )
                                 .addKey( "level", HubOnlineKioskComponentInternal::kLevelNames[level] )
                                 .addInteger( "experience", entry._experiencePercent )
                                 .str() );
            if ( entry._bPlayerKill == SW_TRUE )
                parts.push_back( SW_LOCKEYREF( "HubKiosk", "ChannelPlayerKill" ) );
            if ( entry._bOpen == SW_FALSE )
                parts.push_back( SW_LOCKEYREF( "HubKiosk", "ChannelClosed" ) );
            if ( entry._number == current )
                parts.push_back( SW_LOCKEYREF( "HubKiosk", "ChannelHere" ) );
            if ( entry._number == pDirectory->getQueuedChannelNumber() )
                parts.push_back( SW_LOCKEYREF( "HubKiosk", "ChannelQueued" ) );
            addRow( LocalizedMessage::join( HubOnlineKioskComponentInternal::kPartSeparator, parts ), entry.canEnterFrom( current ) ? SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, channelMove ) : nullptr, static_cast<int32>( entry._number ) );
        }
    }

    void HubOnlineKioskComponent::populateLobbyRows( OnlineSessionSubsystem& session, const HubOnlineFlow& flow )
    {
        const LobbySnapshot& lobby = flow.getLobby();
        if ( flow.getLastLobbyResult().isFailed() )
            addRow( SW_LOCKEYREF( "HubKiosk", "RoomRefused" ), nullptr, 0 );
        if ( lobby._members.empty() )
        {
            addRow( SW_LOCKEYREF( "HubKiosk", "RefreshRooms" ), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, refresh ), 0 );
            addRow( SW_LOCKEYREF( "HubKiosk", "CreateRoom" ), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, lobbyCreate ), 0 );
            for ( const LobbySnapshot& room : flow.getOpenLobbies() )
            {
                const string label = SW_LOCALIZED_MESSAGE( "HubKiosk", "Room" )
                                         .addInteger( "account", static_cast<int64>( room.getOwnerID() ) )
                                         .addInteger( "members", static_cast<int64>( room._members.size() ) )
                                         .addInteger( "limit", room._maxMemberCount )
                                         .str();
                addTargetRow( label, room.canJoin() ? SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, lobbyJoin ) : nullptr, room._lobbyID );
            }
            return;
        }
        const AccountClient* const pAccount = session.find<AccountClient>();
        const AccountID            myID     = pAccount != nullptr ? pAccount->getIdentity()._accountID : kInvalidAccountID;
        const bool                 bOwner   = myID == lobby.getOwnerID();
        for ( int32 index = 0; index < static_cast<int32>( lobby._members.size() ); ++index )
        {
            const LobbyMember& member  = lobby._members[static_cast<size_t>( index )];
            const int64        account = static_cast<int64>( member._accountID );
            addRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "RoomMember" )
                        .addInteger( "account", account )
                        .addKey( "state", member._bReady == SW_TRUE ? SW_LOCKEYREF( "HubKiosk", "RoomMemberReady" ) : SW_LOCKEYREF( "HubKiosk", "RoomMemberWaiting" ) )
                        .str(),
                    nullptr, 0 );
            // 방장(번호 0)은 내보낼 수 없고 자기를 내보내지 않는다. 방장은 바로, 손님은 투표 한 표다
            if ( index == 0 || member._accountID == myID )
                continue;
            LocalizedMessage kickLabel = bOwner ? SW_LOCALIZED_MESSAGE( "HubKiosk", "Remove" ) : SW_LOCALIZED_MESSAGE( "HubKiosk", "VoteRemove" );
            addRow( kickLabel.addInteger( "account", account ).str(), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, lobbyKick ), index );
        }
        // 방장은 준비 대신 시작한다(서버가 방장의 준비를 보지 않는다)
        if ( bOwner )
            addRow( SW_LOCKEYREF( "HubKiosk", "StartRoom" ), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, lobbyStart ), 0 );
        else
            addRow( SW_LOCKEYREF( "HubKiosk", "ReadyRoom" ), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, lobbyReady ), 0 );
        addRow( SW_LOCKEYREF( "HubKiosk", "LeaveRoom" ), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, lobbyLeave ), 0 );
    }

    void HubOnlineKioskComponent::populateStashRows( OnlineSessionSubsystem& session )
    {
        const EconomyClient* const pEconomy = session.find<EconomyClient>();
        if ( pEconomy == nullptr )
            return;
        const string& currency = session.getGameSettings()._onlineSoftCurrency;
        addRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "StashStatus" ).addInteger( "wallet", pEconomy->getBalance( currency ) ).addInteger( "stash", pEconomy->getStashAmount( currency ) ).addInteger( "slots", pEconomy->getStashSlotCount() ).str(), nullptr, 0 );
        addRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "StashPut" ).addInteger( "amount", _amount ).str(), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, stashAdd ), 0 );
        addRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "StashTake" ).addInteger( "amount", _amount ).str(), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, stashTake ), 0 );
        addRow( SW_LOCKEYREF( "HubKiosk", "StashExpand" ), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, stashExpand ), 0 );
        addRow( SW_LOCKEYREF( "HubKiosk", "RefreshStash" ), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, refresh ), 0 );
    }

    void HubOnlineKioskComponent::handleRow( int32 row )
    {
        (void)RowPanelScreen::pressRow( *this, _rows, row ); // 로그인한 세션 · 대상이 없으면 명령이 거절한다
    }

    bool HubOnlineKioskComponent::refresh( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        OnlineSessionSubsystem* const pSession = AccountClient::findSignedSession();
        HubOnlineFlow* const          pFlow    = pSession != nullptr ? game::findSubsystem<HubOnlineFlow>() : nullptr;
        if ( pFlow == nullptr )
            return false;
        requestRefresh( *pSession, *pFlow );
        return true;
    }

    bool HubOnlineKioskComponent::channelMove( const hashed_string& /*id*/, int32 argument )
    {
        OnlineSessionSubsystem* const pSession = AccountClient::findSignedSession();
        if ( pSession == nullptr || argument < 0 )
            return false;
        ChannelRequest request;
        request._number                       = static_cast<uint32>( argument );
        const weak_ptr<HubReplyState> weak    = _replyState;
        const auto                    onReply = [weak]( const OnlineResult<ChannelReply>& result )
        {
            if ( const shared_ptr<HubReplyState> state = weak.lock() )
                state->recordChannelMove( result._errorCode, result._reply._channelResult );
        };
        (void)pSession->get<ServerDirectoryClient>().call<ServerDirectoryMethod::EnterChannel>( request, SW_DELEGATE_LAMBDA( OnlineReplyDelegate<ServerDirectoryMethod::EnterChannel>, onReply ) );
        return true;
    }

    bool HubOnlineKioskComponent::lobbyCreate( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        OnlineSessionSubsystem* const pSession = AccountClient::findSignedSession();
        HubOnlineFlow* const          pFlow    = pSession != nullptr ? game::findSubsystem<HubOnlineFlow>() : nullptr;
        if ( pFlow == nullptr )
            return false;
        pFlow->requestCreateLobby( *pSession, _lobbyMode, _lobbyCapacity, _lobbyMinigame );
        return true;
    }

    bool HubOnlineKioskComponent::lobbyJoin( const hashed_string& /*id*/, int32 argument )
    {
        OnlineSessionSubsystem* const pSession = AccountClient::findSignedSession();
        HubOnlineFlow* const          pFlow    = pSession != nullptr ? game::findSubsystem<HubOnlineFlow>() : nullptr;
        const uint64                  lobbyID  = findShownID( argument );
        if ( pFlow == nullptr || lobbyID == 0 )
            return false;
        pFlow->requestJoinLobby( *pSession, lobbyID, _lobbyMinigame );
        return true;
    }

    bool HubOnlineKioskComponent::lobbyReady( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        OnlineSessionSubsystem* const pSession = AccountClient::findSignedSession();
        HubOnlineFlow* const          pFlow    = pSession != nullptr ? game::findSubsystem<HubOnlineFlow>() : nullptr;
        if ( pFlow == nullptr )
            return false;
        pFlow->requestReadyLobby( *pSession );
        return true;
    }

    bool HubOnlineKioskComponent::lobbyStart( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        OnlineSessionSubsystem* const pSession = AccountClient::findSignedSession();
        HubOnlineFlow* const          pFlow    = pSession != nullptr ? game::findSubsystem<HubOnlineFlow>() : nullptr;
        if ( pFlow == nullptr )
            return false;
        pFlow->requestStartLobby( *pSession );
        return true;
    }

    bool HubOnlineKioskComponent::lobbyKick( const hashed_string& /*id*/, int32 argument )
    {
        OnlineSessionSubsystem* const pSession = AccountClient::findSignedSession();
        HubOnlineFlow* const          pFlow    = pSession != nullptr ? game::findSubsystem<HubOnlineFlow>() : nullptr;
        if ( pFlow == nullptr )
            return false;
        const AccountClient* const pAccount = pSession->find<AccountClient>();
        const bool                 bVote    = pAccount == nullptr || pAccount->getIdentity()._accountID != pFlow->getLobby().getOwnerID();
        return pFlow->requestKickMember( *pSession, argument, KickReason::Other, bVote ); // 창구에는 사유를 고르는 자리가 없다
    }

    bool HubOnlineKioskComponent::lobbyLeave( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        OnlineSessionSubsystem* const pSession = AccountClient::findSignedSession();
        HubOnlineFlow* const          pFlow    = pSession != nullptr ? game::findSubsystem<HubOnlineFlow>() : nullptr;
        if ( pFlow == nullptr )
            return false;
        pFlow->requestLeaveLobby( *pSession );
        return true;
    }

    bool HubOnlineKioskComponent::claimParcel( const hashed_string& /*id*/, int32 argument )
    {
        OnlineSessionSubsystem* const pSession = AccountClient::findSignedSession();
        HubOnlineFlow* const          pFlow    = pSession != nullptr ? game::findSubsystem<HubOnlineFlow>() : nullptr;
        if ( pFlow == nullptr || VectorUtil::isValidIndex( _shownParcels, argument ) == false )
            return false;
        pFlow->requestClaimParcel( *pSession, _shownParcels[static_cast<size_t>( argument )]._mailKey, _shownParcels[static_cast<size_t>( argument )]._type );
        return true;
    }

    bool HubOnlineKioskComponent::returnParcel( const hashed_string& /*id*/, int32 argument )
    {
        OnlineSessionSubsystem* const pSession = AccountClient::findSignedSession();
        HubOnlineFlow* const          pFlow    = pSession != nullptr ? game::findSubsystem<HubOnlineFlow>() : nullptr;
        if ( pFlow == nullptr || VectorUtil::isValidIndex( _shownParcels, argument ) == false )
            return false;
        pFlow->requestReturnParcel( *pSession, _shownParcels[static_cast<size_t>( argument )]._mailKey, _shownParcels[static_cast<size_t>( argument )]._type );
        return true;
    }

    bool HubOnlineKioskComponent::send( const hashed_string& /*id*/, int32 argument )
    {
        OnlineSessionSubsystem* const pSession = AccountClient::findSignedSession();
        HubOnlineFlow* const          pFlow    = pSession != nullptr ? game::findSubsystem<HubOnlineFlow>() : nullptr;
        if ( pFlow == nullptr || VectorUtil::isValidIndex( _shownRecipients, argument ) == false )
            return false;
        pFlow->requestSendParcel( *pSession, _shownRecipients[static_cast<size_t>( argument )], _amount, false );
        return true;
    }

    bool HubOnlineKioskComponent::sendCashOnDelivery( const hashed_string& /*id*/, int32 argument )
    {
        OnlineSessionSubsystem* const pSession = AccountClient::findSignedSession();
        HubOnlineFlow* const          pFlow    = pSession != nullptr ? game::findSubsystem<HubOnlineFlow>() : nullptr;
        if ( pFlow == nullptr || VectorUtil::isValidIndex( _shownRecipients, argument ) == false )
            return false;
        pFlow->requestSendParcel( *pSession, _shownRecipients[static_cast<size_t>( argument )], _amount, true );
        return true;
    }

    bool HubOnlineKioskComponent::stashAdd( const hashed_string& /*id*/, int32 /*argument*/ ) const
    {
        OnlineSessionSubsystem* const pSession = AccountClient::findSignedSession();
        HubOnlineFlow* const          pFlow    = pSession != nullptr ? game::findSubsystem<HubOnlineFlow>() : nullptr;
        if ( pFlow == nullptr )
            return false;
        pFlow->requestStashMove( *pSession, _amount, true );
        return true;
    }

    bool HubOnlineKioskComponent::stashTake( const hashed_string& /*id*/, int32 /*argument*/ ) const
    {
        OnlineSessionSubsystem* const pSession = AccountClient::findSignedSession();
        HubOnlineFlow* const          pFlow    = pSession != nullptr ? game::findSubsystem<HubOnlineFlow>() : nullptr;
        if ( pFlow == nullptr )
            return false;
        pFlow->requestStashMove( *pSession, _amount, false );
        return true;
    }

    bool HubOnlineKioskComponent::stashExpand( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        OnlineSessionSubsystem* const pSession = AccountClient::findSignedSession();
        HubOnlineFlow* const          pFlow    = pSession != nullptr ? game::findSubsystem<HubOnlineFlow>() : nullptr;
        if ( pFlow == nullptr )
            return false;
        pFlow->requestStashExpand( *pSession );
        return true;
    }
} // namespace sw
