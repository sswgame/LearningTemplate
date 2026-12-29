/**
 * @file HubOnlineKioskComponent.h
 * @brief 온라인 우편 · 창고 · 길드 · 채널 · 방 목록 창구(NPC · 단말)입니다. 줄은 클라이언트 캐시로 만들고, 누른 줄은 `HubOnlineFlow` 의 요청이 됩니다.
 * @details 소유 · 잔액 · 요금 · 도착은 서버가 판정합니다. 이 화면은 요청만 내며 로컬 지갑을 고치지 않습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Screen/UIOwnedScreen.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Client/Panel/RowPanelScreen.h"
#include "Game/Framework/Kits/Feature/Online/Mailbox/Runtime/MailboxProtocol.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class HubGuildModel;
    class HubOnlineFlow;
    struct HubReplyState;
    class OnlineSessionSubsystem;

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
} // namespace sw
