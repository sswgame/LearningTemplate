/**
 * @file HubOnlineKioskComponent.cpp
 * @brief 온라인 우편 · 창고 · 길드 · 채널 · 방 목록 창구(NPC · 단말)입니다. 줄은 클라이언트 캐시로 만들고, 누른 줄은 `HubOnlineFlow` 의 요청이 됩니다.
 * @details 소유 · 잔액 · 요금 · 도착은 서버가 판정합니다. 이 화면은 요청만 내며 로컬 지갑을 고치지 않습니다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Screen/UIOwnedScreen.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Client/Panel/RowPanelScreen.h"
#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountClient.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyClient.h"
#include "Game/Framework/Kits/Feature/Online/Mailbox/Runtime/MailboxClient.h"
#include "Game/Framework/Kits/Feature/Online/Mailbox/Runtime/MailboxProtocol.h"
#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/ServerDirectoryClient.h"
#include "Game/Framework/Kits/Feature/Online/Social/Runtime/SocialClient.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Framework/Runtime/Online/Service/OnlineSessionSubsystem.h"
#include "Game/Samples/Hub/Online/Client/HubReplyState.h"
#include "Game/Samples/Hub/Online/HubOnlineFlow.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class HubOnlineKioskComponent
     * @brief `_type` 가 `Post` 면 소포 받기 · 반송 · 보내기, `Stash` 면 계정 공유 창고, `Guild` 면 길드(찾기 · 가입 · 멤버 · 창고 · 퀘스트 · 버프 · 거점), `Channel` 이면 게임 채널 고르기, `Lobby` 면 다른 사람의 방 목록 · 만들기 · 참가 화면을 엽니다.
     */
    REFLECT( Category = "FeatureDemo", DisplayName = "Hub Online Counter", Tooltip = "Online mail, account stash or guild counter" )
    class HubOnlineKioskComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit HubOnlineKioskComponent( GameObject& owner );
        ~HubOnlineKioskComponent() override;

        void onBeginPlay() override;
        void onEndPlay() override;

        /** @brief 화면을 열고 이 창구의 목록을 새로 청합니다. 온라인 세션이 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Demo", DevCommand )
        bool openPanel();
        /** @brief 화면의 @p row 번째 줄 단추와 같은 길입니다. 머리 줄 · 없는 줄이면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Demo", DevCommand )
        bool pickRow( int32 row );
        /** @brief @p action(줄 명령 함수 이름)의 @p nth 번째 줄을 누릅니다. 줄 차례가 데이터에 따라 달라지는 길드 창을 시나리오가 누릅니다. 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Demo", DevCommand )
        bool pickAction( const string& action, int32 nth );
        /** @brief 열린 화면의 글 칸에 @p text 를 넣습니다(초대할 이름 · 공지). 화면이나 글 칸이 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Demo", DevCommand )
        bool typeText( const string& text );

        FUNCTION( Watch = "Hub.OnlinePanelOpen", Tooltip = "Whether the online counter screen is open" )
        bool isPanelOpen() const { return _screen.find() != nullptr; }
        FUNCTION( Watch = "Hub.OnlinePanelRows", Tooltip = "Rows of the online counter as last built" )
        int32 countPanelRows() const { return static_cast<int32>( _listRow.size() ); }

        // 줄 명령이다. 줄(`PanelRow::_command`)이 함수 이름으로 부른다(`RowPanelScreen::runCommand`) — 명령을 더하면 여기 함수 하나를 더하고 줄이 그 이름을 싣는다.
        // `pickAction` 이 이 이름을 받는다. @p argument 는 마지막에 만든 줄이 가리키는 소포 · 받는 이 · 길드 · 방 대상의 자리(`_listShown*`)이거나 채널 번호다. 로그인한 세션 · 대상이 없으면 false 이고, 요청의 결과는 서버 답이 알린다.
        FUNCTION( Category = "Online Counter Row", Tooltip = "Request the lists of this counter again" )
        bool refresh( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Online Counter Row", Tooltip = "Claim the shown parcel of index argument" )
        bool claimParcel( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Online Counter Row", Tooltip = "Return the shown parcel of index argument" )
        bool returnParcel( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Online Counter Row", Tooltip = "Send the amount to the shown recipient of index argument" )
        bool send( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Online Counter Row", Tooltip = "Send the amount to the shown recipient of index argument, collected on delivery" )
        bool sendCashOnDelivery( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Online Counter Row", Tooltip = "Put the amount into the shared stash" )
        bool stashAdd( const hashed_string& id, int32 argument ) const;
        FUNCTION( Category = "Online Counter Row", Tooltip = "Take the amount from the shared stash" )
        bool stashTake( const hashed_string& id, int32 argument ) const;
        FUNCTION( Category = "Online Counter Row", Tooltip = "Expand the shared stash" )
        bool stashExpand( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Online Counter Row", Tooltip = "Create the guild named by the counter" )
        bool guildCreate( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Online Counter Row", Tooltip = "Accept the invite of the shown guild" )
        bool guildAccept( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Online Counter Row", Tooltip = "Apply to the shown guild" )
        bool guildApply( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Online Counter Row", Tooltip = "Leave the guild" )
        bool guildLeave( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Online Counter Row", Tooltip = "Approve the shown application" )
        bool guildApprove( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Online Counter Row", Tooltip = "Reject the shown application" )
        bool guildReject( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Online Counter Row", Tooltip = "Promote the shown member" )
        bool guildPromote( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Online Counter Row", Tooltip = "Demote the shown member" )
        bool guildDemote( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Online Counter Row", Tooltip = "Remove the shown member" )
        bool guildKick( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Online Counter Row", Tooltip = "Open (argument 1) or close (argument 0) applications" )
        bool guildOpen( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Online Counter Row", Tooltip = "Put the amount of the shown asset into the guild storage" )
        bool guildDeposit( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Online Counter Row", Tooltip = "Take the amount of the shown asset from the guild storage" )
        bool guildWithdraw( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Online Counter Row", Tooltip = "Check in to the guild" )
        bool guildCheckIn( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Online Counter Row", Tooltip = "Donate the amount to the guild" )
        bool guildDonate( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Online Counter Row", Tooltip = "Activate the shown guild buff" )
        bool guildBuff( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Online Counter Row", Tooltip = "Claim the shown guild base" )
        bool guildBase( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Online Counter Row", Tooltip = "Invite the typed account name" )
        bool guildInvite( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Online Counter Row", Tooltip = "Set the typed text as the guild announcement" )
        bool guildAnnounce( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Online Counter Row", Tooltip = "Let the shown member take the shown asset" )
        bool guildGrant( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Online Counter Row", Tooltip = "Take the withdrawal grant back" )
        bool guildRevoke( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Online Counter Row", Tooltip = "Move to the channel of number argument" )
        bool channelMove( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Online Counter Row", Tooltip = "Create a room of the counter's matchmaking mode" )
        bool lobbyCreate( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Online Counter Row", Tooltip = "Join the shown room" )
        bool lobbyJoin( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Online Counter Row", Tooltip = "Tell the room you are ready" )
        bool lobbyReady( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Online Counter Row", Tooltip = "Start the room's match (owner)" )
        bool lobbyStart( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Online Counter Row", Tooltip = "Remove the room member of number argument (owner), or vote to remove" )
        bool lobbyKick( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Online Counter Row", Tooltip = "Leave the room" )
        bool lobbyLeave( const hashed_string& id, int32 argument );

    private:
        void handleUsed( const GameObject& user );
        void populateRows( vector<PanelRow>& outListRow );
        void handleRow( int32 row );
        void populatePostRows( OnlineSessionSubsystem& session );
        void populateStashRows( OnlineSessionSubsystem& session );
        void populateChannelRows( OnlineSessionSubsystem& session );
        void populateLobbyRows( OnlineSessionSubsystem& session, const HubOnlineFlow& flow );
        void populateGuildRows( OnlineSessionSubsystem& session, const HubGuildModel& model );
        /** @brief 줄 하나를 붙입니다. @p pCommand 는 누르면 부를 줄 명령 함수 이름이고, 없으면 글자 줄입니다. */
        void addRow( string label, const utf8* pCommand, int32 argument );
        /** @brief 길드 · 방 줄의 @p argument 자리가 가리키는 길드 · 계정 · 로비입니다. 없는 자리면 0 입니다. */
        uint64 findShownID( int32 argument ) const;
        /** @brief 길드 줄의 @p argument 자리가 가리키는 버프 · 거점 · 자산 id 입니다. 없는 자리면 빈 글입니다. */
        string findShownName( int32 argument ) const;
        /** @brief 누르면 @p id · @p name 을 쓰는 길드 · 방 줄을 붙입니다. 줄의 `_argument` 는 그 둘의 자리입니다. */
        void               addTargetRow( string label, const utf8* pCommand, uint64 id, string name = string{} );
        string             getTypedText() const; ///< 열린 화면의 글 칸. 화면이 없으면 빈 글
        uint64             computeRevision() const;
        void               requestRefresh( OnlineSessionSubsystem& session, HubOnlineFlow& flow ) const;
        [[nodiscard]] bool isPost() const;
        [[nodiscard]] bool isGuildKiosk() const;
        [[nodiscard]] bool isChannelKiosk() const;
        [[nodiscard]] bool isLobbyKiosk() const;

    private:
        PROPERTY( Category = "UI", DisplayName = "Panel Document", Tooltip = "RowPanelScreen document of the counter screen" )
        AssetRef<UIDocumentAsset> _panelDocument{};
        PROPERTY( Category = "Counter", DisplayName = "Type", Tooltip = "Post, Stash, Guild, Channel or Lobby" )
        hashed_string _type{};
        PROPERTY( Category = "Counter", DisplayName = "Guild Name", Tooltip = "Name of the guild the Guild counter creates" )
        string _guildName{};
        PROPERTY( Category = "Counter", DisplayName = "Amount", Min = 1, Tooltip = "Soft currency moved by one row" )
        int32 _amount{ 10 };
        PROPERTY( Category = "Counter", DisplayName = "Share Asset", Tooltip = "Second asset the Guild counter deposits; a paid currency stays in the depositor's own share" )
        string _shareAsset{};
        PROPERTY( Category = "Counter", DisplayName = "Grant Limit", Min = 1, Tooltip = "Amount one withdrawal grant of the Guild counter allows another member" )
        int32 _grantLimit{ 10 };
        PROPERTY( Category = "Counter", DisplayName = "Address Book", Tooltip = "Account display names parcels can be sent to" )
        vector<string> _listRecipient{};
        PROPERTY( Category = "Counter", DisplayName = "Lobby Mode", Tooltip = "Matchmaking mode id of the rooms the Lobby counter lists" )
        string _lobbyMode{};
        PROPERTY( Category = "Counter", DisplayName = "Lobby Capacity", Min = 2, Tooltip = "Member count of a room the Lobby counter creates" )
        int32 _lobbyCapacity{ 2 };
        PROPERTY( Category = "Counter", DisplayName = "Lobby Minigame", Tooltip = "Match minigame a room of the Lobby counter goes to" )
        string _lobbyMinigame{};
        PROPERTY( NoSave )
        vector<PanelRow> _listRow; ///< 마지막에 만든 줄(누름은 보이는 줄로 푼다)
        PROPERTY( NoSave )
        vector<MailView> _listShownParcel; ///< 줄의 `_argument` 가 가리키는 소포
        PROPERTY( NoSave )
        vector<string> _listShownRecipient; ///< 줄의 `_argument` 가 가리키는 받는 이
        PROPERTY( NoSave )
        vector<uint64> _listShownID; ///< 길드 · 방 줄의 `_argument` 가 가리키는 길드 · 계정 · 로비
        PROPERTY( NoSave )
        vector<string> _listShownName; ///< 길드 줄의 `_argument` 가 가리키는 버프 · 거점 · 자산 id
        PROPERTY( NoSave )
        UIOwnedScreen _screen;
        PROPERTY( NoSave )
        shared_ptr<HubReplyState> _replyState;       ///< 채널 요청의 답이 약한 참조로 잡는다
        Subscription              _usedSubscription; ///< 같은 오브젝트의 상호작용 완료 구독
    };

    namespace
    {
        /** @brief 로그인한 세션과 온라인 흐름입니다. `_pFlow` 는 로그인한 세션이 있을 때만 찹니다(비었으면 요청을 내지 않는다). */
        struct HubSignedFlow
        {
            OnlineSessionSubsystem* _pSession{ AccountClient::findSignedSession() };
            HubOnlineFlow*          _pFlow{ _pSession != nullptr ? GameInstanceSubsystem::findSubsystem<HubOnlineFlow>() : nullptr };
        };

        struct HubOnlineKioskComponentInternal
        {
            static constexpr const utf8* kPostType       = "Post";
            static constexpr const utf8* kStashType      = "Stash";
            static constexpr const utf8* kGuildType      = "Guild";
            static constexpr const utf8* kChannelType    = "Channel";
            static constexpr const utf8* kLobbyType      = "Lobby";
            static constexpr const utf8* kPartSeparator  = "   ";                                                                                                                                ///< 한 줄에 덧붙는 조각 사이
            static constexpr const utf8* kArrLevelName[] = { SW_LOCKEYREF( "HubKiosk", "LevelSmooth" ), SW_LOCKEYREF( "HubKiosk", "LevelNormal" ), SW_LOCKEYREF( "HubKiosk", "LevelCrowded" ) }; ///< `ChannelEntry::_level` 차례의 현지화 키
            static_assert( std::size( kArrLevelName ) == ChannelEntry::kCrowdedLevel + 1 );
            /** @brief 서버 설정(`Hub.online.json`)의 `_nameKey` 가 가리키는 채널 이름입니다. 글 수집이 이 자리로 원문 표에 남깁니다. */
            [[maybe_unused]] static constexpr const utf8* kArrChannelNameKey[] = { SW_LOCKEYREF( "Hub", "ChannelNormal" ), SW_LOCKEYREF( "Hub", "ChannelPvp" ),
                                                                                   SW_LOCKEYREF( "Hub", "ChannelVeteran" ) };

            static const utf8* getRoleName( GuildRole role )
            {
                if ( role == GuildRole::Master )
                    return SW_LOCKEYREF( "HubKiosk", "RoleMaster" );
                if ( role == GuildRole::Officer )
                    return SW_LOCKEYREF( "HubKiosk", "RoleOfficer" );
                return SW_LOCKEYREF( "HubKiosk", "RoleMember" );
            }

            /** @brief 로그인한 세션으로 길드 요청 @p TKey 를 냅니다. 세션이나 온라인 흐름이 없으면 false 입니다(결과는 서버 답이 알린다). */
            template <typename TKey>
            static bool sendGuild( const typename SocialClient::MethodOf<TKey>::Request& request )
            {
                const HubSignedFlow online{};
                if ( online._pFlow == nullptr )
                    return false;
                online._pFlow->getGuildModel().send<TKey>( *online._pSession, request );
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
        const bool bAccountType = _type == hashed_string( HubOnlineKioskComponentInternal::kStashType ) || isGuildKiosk();
        const bool bSingleType  = isPost() || isChannelKiosk() || isLobbyKiosk();
        if ( bSingleType == false && bAccountType == false )
            SW_LOG_ERROR_ID( "HubOnlineCounter.UnknownType", "Online counter '%#' has the unknown type '%#' (Post, Stash, Guild, Channel or Lobby)", getOwnerName().c_str(), _type.c_str() );
    }

    void HubOnlineKioskComponent::onEndPlay()
    {
        _usedSubscription.reset();
        _screen.reset();
        Component::onEndPlay();
    }

    bool HubOnlineKioskComponent::isPost() const
    {
        return _type == hashed_string( HubOnlineKioskComponentInternal::kPostType );
    }

    bool HubOnlineKioskComponent::isGuildKiosk() const
    {
        return _type == hashed_string( HubOnlineKioskComponentInternal::kGuildType );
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
        UISubsystem* const            pUI      = GameInstanceSubsystem::findSubsystem<UISubsystem>();
        OnlineSessionSubsystem* const pSession = GameInstanceSubsystem::findSubsystem<OnlineSessionSubsystem>();
        HubOnlineFlow* const          pFlow    = GameInstanceSubsystem::findSubsystem<HubOnlineFlow>();
        const bool                    bMissing = pUI == nullptr || pSession == nullptr || pFlow == nullptr;
        if ( bMissing )
            return false;
        _replyState->_lastResult.clear();
        requestRefresh( *pSession, *pFlow );
        const RowPanelScreen::RowRevisionDelegate revision = SW_DELEGATE_METHOD( RowPanelScreen::RowRevisionDelegate, &HubOnlineKioskComponent::computeRevision, this );
        _screen.reset(); // 앞 화면을 닫고 연다
        _screen = RowPanelScreen::openOwned<&HubOnlineKioskComponent::populateRows, &HubOnlineKioskComponent::handleRow>( *pUI, _panelDocument.path(), *this, revision );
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
            HubReplyState::sendRead<ServerDirectoryListChannelsMethod>( session.get<ServerDirectoryClient>(), OnlineNoBody{}, _replyState );
        }
        else if ( isGuildKiosk() )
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
        const OnlineSessionSubsystem* const pSession = GameInstanceSubsystem::findSubsystem<OnlineSessionSubsystem>();
        const HubOnlineFlow* const          pFlow    = GameInstanceSubsystem::findSubsystem<HubOnlineFlow>();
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
        _listRow.push_back( PanelRow{ std::move( label ), hashed_string{}, PanelRow::makeCommand( pCommand ), argument } );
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
        OnlineSessionSubsystem* const pSession = AccountClient::findSignedSession();
        const HubOnlineFlow* const    pFlow    = GameInstanceSubsystem::findSubsystem<HubOnlineFlow>();
        if ( pSession == nullptr || pFlow == nullptr )
            addRow( SW_LOCKEYREF( "HubShop", "NotLoggedIn" ), nullptr, 0 );
        else if ( isPost() )
            populatePostRows( *pSession );
        else if ( isChannelKiosk() )
            populateChannelRows( *pSession );
        else if ( isGuildKiosk() )
            populateGuildRows( *pSession, pFlow->getGuildModel() );
        else if ( isLobbyKiosk() )
            populateLobbyRows( *pSession, *pFlow );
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
        // 글은 현지화 키 · 메시지로 넣고 글 위젯이 그릴 때 푼다. 길드 · 계정 · 자산 이름은 서버가 준 글 그대로다.
        addRow( SW_LOCKEYREF( "HubKiosk", "RefreshGuild" ), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, refresh ), 0 );
        if ( model.getGuildID() == 0 )
        {
            addRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "CreateGuild" ).addText( "name", _guildName.c_str() ).str(), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, guildCreate ), 0 );
            for ( const GuildListEntry& entry : model.getBrowse()._listInvite )
            {
                addTargetRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "JoinInvited" ).addText( "name", entry._name.c_str() ).addInteger( "members", entry._memberCount ).str(), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, guildAccept ), entry._guildID );
            }
            for ( const GuildListEntry& entry : model.getBrowse()._listOpen )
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

        for ( const GuildQuestView& quest : activity._listQuest )
        {
            addRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "Quest" ).addText( "id", quest._id.c_str() ).addInteger( "progress", quest._progress ).addInteger( "target", quest._target ).str(), nullptr, 0 );
        }
        for ( const GuildBuffView& buff : activity._listBuff )
        {
            vector<string> listPart;
            listPart.push_back( SW_LOCALIZED_MESSAGE( "HubKiosk", "Buff" ).addText( "id", buff._id.c_str() ).addInteger( "percent", buff._percent ).addInteger( "cost", buff._cost ).addInteger( "level", buff._minLevel ).str() );
            if ( buff._activeUntil.count() != 0 )
                listPart.push_back( SW_LOCKEYREF( "HubKiosk", "BuffActive" ) );
            addTargetRow( LocalizedMessage::join( HubOnlineKioskComponentInternal::kPartSeparator, listPart ), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, guildBuff ), 0, buff._id );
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
            addTargetRow( LocalizedMessage::join( HubOnlineKioskComponentInternal::kPartSeparator, listPart ), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, guildBase ), 0, base._id );
        }

        for ( const GuildMember& member : guild._listMember )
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
            for ( const GuildMember& member : guild._listMember )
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
        return HubOnlineKioskComponentInternal::sendGuild<SocialGuildCreateMethod>( SocialTextRequest{ _guildName } );
    }

    bool HubOnlineKioskComponent::guildAccept( const hashed_string& /*id*/, int32 argument )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialGuildAcceptMethod>( GuildIDRequest{ findShownID( argument ) } );
    }

    bool HubOnlineKioskComponent::guildApply( const hashed_string& /*id*/, int32 argument )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialGuildApplyMethod>( GuildIDRequest{ findShownID( argument ) } );
    }

    bool HubOnlineKioskComponent::guildLeave( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialGuildLeaveMethod>( OnlineNoBody{} );
    }

    bool HubOnlineKioskComponent::guildApprove( const hashed_string& /*id*/, int32 argument )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialGuildApproveMethod>( SocialAccountRequest{ findShownID( argument ) } );
    }

    bool HubOnlineKioskComponent::guildReject( const hashed_string& /*id*/, int32 argument )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialGuildRejectMethod>( SocialAccountRequest{ findShownID( argument ) } );
    }

    bool HubOnlineKioskComponent::guildPromote( const hashed_string& /*id*/, int32 argument )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialGuildSetRoleMethod>( GuildRoleRequest{ findShownID( argument ), GuildRole::Officer } );
    }

    bool HubOnlineKioskComponent::guildDemote( const hashed_string& /*id*/, int32 argument )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialGuildSetRoleMethod>( GuildRoleRequest{ findShownID( argument ), GuildRole::Member } );
    }

    bool HubOnlineKioskComponent::guildKick( const hashed_string& /*id*/, int32 argument )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialGuildKickMethod>( SocialAccountRequest{ findShownID( argument ) } );
    }

    bool HubOnlineKioskComponent::guildOpen( const hashed_string& /*id*/, int32 argument )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialGuildSetJoinPolicyMethod>( GuildJoinPolicyRequest{ static_cast<uint8>( argument != 0 ? SW_TRUE : SW_FALSE ) } );
    }

    bool HubOnlineKioskComponent::guildDeposit( const hashed_string& /*id*/, int32 argument )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialGuildDepositMethod>( GuildAssetRequest{ LedgerAssetID::parseOrEmpty( findShownName( argument ) ), _amount, kInvalidAccountID } );
    }

    bool HubOnlineKioskComponent::guildWithdraw( const hashed_string& /*id*/, int32 argument )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialGuildWithdrawMethod>( GuildAssetRequest{ LedgerAssetID::parseOrEmpty( findShownName( argument ) ), _amount, findShownID( argument ) } );
    }

    bool HubOnlineKioskComponent::guildCheckIn( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialGuildCheckInMethod>( OnlineNoBody{} );
    }

    bool HubOnlineKioskComponent::guildDonate( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialGuildDonateMethod>( GuildDonateRequest{ _amount } );
    }

    bool HubOnlineKioskComponent::guildBuff( const hashed_string& /*id*/, int32 argument )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialGuildActivateBuffMethod>( GuildNamedRequest{ findShownName( argument ) } );
    }

    bool HubOnlineKioskComponent::guildBase( const hashed_string& /*id*/, int32 argument )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialGuildClaimBaseMethod>( GuildNamedRequest{ findShownName( argument ) } );
    }

    bool HubOnlineKioskComponent::guildInvite( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        const string text = getTypedText();
        return HubOnlineKioskComponentInternal::isGuildTextUsable( text ) && HubOnlineKioskComponentInternal::sendGuild<SocialGuildInviteByNameMethod>( SocialTextRequest{ text } );
    }

    bool HubOnlineKioskComponent::guildAnnounce( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        const string text = getTypedText();
        return HubOnlineKioskComponentInternal::isGuildTextUsable( text ) && HubOnlineKioskComponentInternal::sendGuild<SocialGuildSetAnnouncementMethod>( SocialTextRequest{ text } );
    }

    bool HubOnlineKioskComponent::guildGrant( const hashed_string& /*id*/, int32 argument )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialGuildGrantWithdrawalMethod>( GuildWithdrawalGrantRequest{ findShownID( argument ), LedgerAssetID::parseOrEmpty( findShownName( argument ) ), _grantLimit } );
    }

    bool HubOnlineKioskComponent::guildRevoke( const hashed_string& /*id*/, int32 argument )
    {
        return HubOnlineKioskComponentInternal::sendGuild<SocialGuildRevokeWithdrawalMethod>( GuildWithdrawalGrantRequest{ findShownID( argument ), LedgerAssetID::parseOrEmpty( findShownName( argument ) ), 0 } );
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
            addRow( LocalizedMessage::join( HubOnlineKioskComponentInternal::kPartSeparator, listPart ), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, claimParcel ), parcel );
            addRow( SW_LOCALIZED_MESSAGE( "HubKiosk", "ReturnParcel" ).addText( "sender", mail._senderName.c_str() ).str(), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, returnParcel ), parcel );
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
        for ( const ChannelEntry& entry : pDirectory->getChannelList()._listChannel )
        {
            const uint8    level = entry._level <= ChannelEntry::kCrowdedLevel ? entry._level : ChannelEntry::kCrowdedLevel;
            vector<string> listPart;
            listPart.push_back( SW_LOCALIZED_MESSAGE( "HubKiosk", "Channel" )
                                    .addInteger( "number", entry._number )
                                    .addKey( "name", entry._nameKey.c_str() )
                                    .addKey( "level", HubOnlineKioskComponentInternal::kArrLevelName[level] )
                                    .addInteger( "experience", entry._experiencePercent )
                                    .str() );
            if ( entry._bPlayerKill == SW_TRUE )
                listPart.push_back( SW_LOCKEYREF( "HubKiosk", "ChannelPlayerKill" ) );
            if ( entry._bOpen == SW_FALSE )
                listPart.push_back( SW_LOCKEYREF( "HubKiosk", "ChannelClosed" ) );
            if ( entry._number == current )
                listPart.push_back( SW_LOCKEYREF( "HubKiosk", "ChannelHere" ) );
            if ( entry._number == pDirectory->getQueuedChannelNumber() )
                listPart.push_back( SW_LOCKEYREF( "HubKiosk", "ChannelQueued" ) );
            addRow( LocalizedMessage::join( HubOnlineKioskComponentInternal::kPartSeparator, listPart ), entry.canEnterFrom( current ) ? SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, channelMove ) : nullptr, static_cast<int32>( entry._number ) );
        }
    }

    void HubOnlineKioskComponent::populateLobbyRows( OnlineSessionSubsystem& session, const HubOnlineFlow& flow )
    {
        const LobbySnapshot& lobby = flow.getLobby();
        if ( flow.getLastLobbyResult().isFailed() )
            addRow( SW_LOCKEYREF( "HubKiosk", "RoomRefused" ), nullptr, 0 );
        if ( lobby._listMember.empty() )
        {
            addRow( SW_LOCKEYREF( "HubKiosk", "RefreshRooms" ), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, refresh ), 0 );
            addRow( SW_LOCKEYREF( "HubKiosk", "CreateRoom" ), SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, lobbyCreate ), 0 );
            for ( const LobbySnapshot& room : flow.getOpenLobbies() )
            {
                const string label = SW_LOCALIZED_MESSAGE( "HubKiosk", "Room" )
                                         .addInteger( "account", static_cast<int64>( room.getOwnerID() ) )
                                         .addInteger( "members", static_cast<int64>( room._listMember.size() ) )
                                         .addInteger( "limit", room._maxMemberCount )
                                         .str();
                addTargetRow( label, room.canJoin() ? SW_FUNCTION_NAME_TEXT( HubOnlineKioskComponent, lobbyJoin ) : nullptr, room._lobbyID );
            }
            return;
        }
        const AccountClient* const pAccount = session.find<AccountClient>();
        const AccountID            myID     = pAccount != nullptr ? pAccount->getIdentity()._accountID : kInvalidAccountID;
        const bool                 bOwner   = myID == lobby.getOwnerID();
        for ( int32 index = 0; index < static_cast<int32>( lobby._listMember.size() ); ++index )
        {
            const LobbyMember& member  = lobby._listMember[static_cast<size_t>( index )];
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
        (void)RowPanelScreen::pressRow( *this, _listRow, row ); // 로그인한 세션 · 대상이 없으면 명령이 거절한다
    }

    bool HubOnlineKioskComponent::refresh( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        const HubSignedFlow online{};
        if ( online._pFlow == nullptr )
            return false;
        requestRefresh( *online._pSession, *online._pFlow );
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
        (void)pSession->get<ServerDirectoryClient>().call<ServerDirectoryEnterChannelMethod>( request, SW_DELEGATE_LAMBDA( OnlineReplyDelegate<ChannelReply>, onReply ) );
        return true;
    }

    bool HubOnlineKioskComponent::lobbyCreate( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        const HubSignedFlow online{};
        if ( online._pFlow == nullptr )
            return false;
        online._pFlow->requestCreateLobby( *online._pSession, _lobbyMode, _lobbyCapacity, _lobbyMinigame );
        return true;
    }

    bool HubOnlineKioskComponent::lobbyJoin( const hashed_string& /*id*/, int32 argument )
    {
        const HubSignedFlow online{};
        const uint64        lobbyID = findShownID( argument );
        if ( online._pFlow == nullptr || lobbyID == 0 )
            return false;
        online._pFlow->requestJoinLobby( *online._pSession, lobbyID, _lobbyMinigame );
        return true;
    }

    bool HubOnlineKioskComponent::lobbyReady( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        const HubSignedFlow online{};
        if ( online._pFlow == nullptr )
            return false;
        online._pFlow->requestReadyLobby( *online._pSession );
        return true;
    }

    bool HubOnlineKioskComponent::lobbyStart( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        const HubSignedFlow online{};
        if ( online._pFlow == nullptr )
            return false;
        online._pFlow->requestStartLobby( *online._pSession );
        return true;
    }

    bool HubOnlineKioskComponent::lobbyKick( const hashed_string& /*id*/, int32 argument )
    {
        const HubSignedFlow online{};
        if ( online._pFlow == nullptr )
            return false;
        const AccountClient* const pAccount = online._pSession->find<AccountClient>();
        const bool                 bVote    = pAccount == nullptr || pAccount->getIdentity()._accountID != online._pFlow->getLobby().getOwnerID();
        return online._pFlow->requestKickMember( *online._pSession, argument, KickReason::Other, bVote ); // 창구에는 사유를 고르는 자리가 없다
    }

    bool HubOnlineKioskComponent::lobbyLeave( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        const HubSignedFlow online{};
        if ( online._pFlow == nullptr )
            return false;
        online._pFlow->requestLeaveLobby( *online._pSession );
        return true;
    }

    bool HubOnlineKioskComponent::claimParcel( const hashed_string& /*id*/, int32 argument )
    {
        const HubSignedFlow online{};
        if ( online._pFlow == nullptr || VectorUtil::isValidIndex( _listShownParcel, argument ) == false )
            return false;
        const MailView& parcel = _listShownParcel[static_cast<size_t>( argument )];
        online._pFlow->requestClaimParcel( *online._pSession, parcel._mailKey, parcel._type );
        return true;
    }

    bool HubOnlineKioskComponent::returnParcel( const hashed_string& /*id*/, int32 argument )
    {
        const HubSignedFlow online{};
        if ( online._pFlow == nullptr || VectorUtil::isValidIndex( _listShownParcel, argument ) == false )
            return false;
        const MailView& parcel = _listShownParcel[static_cast<size_t>( argument )];
        online._pFlow->requestReturnParcel( *online._pSession, parcel._mailKey, parcel._type );
        return true;
    }

    bool HubOnlineKioskComponent::send( const hashed_string& /*id*/, int32 argument )
    {
        const HubSignedFlow online{};
        if ( online._pFlow == nullptr || VectorUtil::isValidIndex( _listShownRecipient, argument ) == false )
            return false;
        online._pFlow->requestSendParcel( *online._pSession, _listShownRecipient[static_cast<size_t>( argument )], _amount, false );
        return true;
    }

    bool HubOnlineKioskComponent::sendCashOnDelivery( const hashed_string& /*id*/, int32 argument )
    {
        const HubSignedFlow online{};
        if ( online._pFlow == nullptr || VectorUtil::isValidIndex( _listShownRecipient, argument ) == false )
            return false;
        online._pFlow->requestSendParcel( *online._pSession, _listShownRecipient[static_cast<size_t>( argument )], _amount, true );
        return true;
    }

    bool HubOnlineKioskComponent::stashAdd( const hashed_string& /*id*/, int32 /*argument*/ ) const
    {
        const HubSignedFlow online{};
        if ( online._pFlow == nullptr )
            return false;
        online._pFlow->requestStashMove( *online._pSession, _amount, true );
        return true;
    }

    bool HubOnlineKioskComponent::stashTake( const hashed_string& /*id*/, int32 /*argument*/ ) const
    {
        const HubSignedFlow online{};
        if ( online._pFlow == nullptr )
            return false;
        online._pFlow->requestStashMove( *online._pSession, _amount, false );
        return true;
    }

    bool HubOnlineKioskComponent::stashExpand( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        const HubSignedFlow online{};
        if ( online._pFlow == nullptr )
            return false;
        online._pFlow->requestStashExpand( *online._pSession );
        return true;
    }
} // namespace sw

#include "HubOnlineKioskComponent.cpp.gen.inl"
