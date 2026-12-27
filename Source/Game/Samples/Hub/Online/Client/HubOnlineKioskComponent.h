/**
 * @file HubOnlineKioskComponent.h
 * @brief 온라인 우편 · 창고 · 길드 창구(NPC · 단말)입니다. 줄은 클라이언트 캐시로 만들고, 누른 줄은 `HubOnlineFlow` 의 요청이 됩니다.
 * @details 소유 · 잔액 · 요금 · 도착은 서버가 판정합니다. 이 화면은 요청만 내며 로컬 지갑을 고치지 않습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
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
    class OnlineSessionSubsystem;

    /**
     * @class HubOnlineKioskComponent
     * @brief `_kind` 가 `Post` 면 소포 받기 · 반송 · 보내기, `Stash` 면 계정 공유 창고, `Guild` 면 길드(찾기 · 가입 · 멤버 · 창고 · 퀘스트 · 버프 · 거점), `Channel` 이면 게임 채널 고르기 화면을 엽니다.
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

        /** @brief 화면을 열고 우편 목록 · 창고를 새로 청합니다. 온라인 세션이 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Demo", Exec ) bool openPanel();
        /** @brief 화면의 @p row 번째 줄 단추와 같은 길입니다. 머리 줄 · 없는 줄이면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Demo", Exec ) bool pickRow( int32 row );
        /** @brief @p action(`Command` 이름)의 @p nth 번째 줄을 누릅니다. 줄 차례가 데이터에 따라 달라지는 길드 창을 시나리오가 누릅니다. 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Demo", Exec ) bool pickAction( const string& action, int32 nth );
        /** @brief 열린 화면의 글 칸에 @p text 를 넣습니다(초대할 이름 · 공지). 화면이나 글 칸이 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Demo", Exec ) bool typeText( const string& text );

        FUNCTION( Watch = "Hub.OnlinePanelOpen", Tooltip = "Whether the online counter screen is open" )
        bool isPanelOpen() const { return _screen.find() != nullptr; }
        FUNCTION( Watch = "Hub.OnlinePanelRows", Tooltip = "Rows of the online counter as last built" )
        int32 countPanelRows() const { return static_cast<int32>( _listRow.size() ); }

        /** @brief 줄을 눌렀을 때 내는 요청입니다. `pickAction` 이 이 이름을 받습니다(생성 코드가 이름을 등록해 public 이다). */
        ENUM()
        enum class Command : uint8
        {
            None = 0,
            Refresh,
            ClaimParcel,
            ReturnParcel,
            Send,
            SendCashOnDelivery,
            StashAdd,
            StashTake,
            StashExpand,
            GuildCreate,
            GuildAccept,
            GuildApply,
            GuildLeave,
            GuildApprove,
            GuildReject,
            GuildPromote,
            GuildDemote,
            GuildKick,
            GuildOpen,
            GuildDeposit,
            GuildWithdraw,
            GuildCheckIn,
            GuildDonate,
            GuildBuff,
            GuildBase,
            GuildInvite,
            GuildAnnounce,
            GuildGrant,
            GuildRevoke,
            ChannelMove
        };

    private:
        void handleUsed( const GameObject& user );
        void populateRows( vector<PanelRow>& outListRow );
        void handleRow( int32 row );
        void populatePostRows( OnlineSessionSubsystem& session );
        void populateStashRows( OnlineSessionSubsystem& session );
        void populateChannelRows( OnlineSessionSubsystem& session );
        void populateGuildRows( OnlineSessionSubsystem& session, const HubGuildModel& model );
        void handleGuildRow( OnlineSessionSubsystem& session, HubGuildModel& model, Command verb, size_t argument );
        void addRow( string label, Command verb, int32 argument );
        /** @brief 누르면 @p id · @p name 을 쓰는 길드 줄을 붙입니다. 줄의 `_argument` 는 그 둘의 자리입니다. */
        void               addTargetRow( string label, Command verb, uint64 id, string name = string{} );
        string             getTypedText() const; ///< 열린 화면의 글 칸. 화면이 없으면 빈 글
        uint64             computeRevision() const;
        void               requestRefresh( OnlineSessionSubsystem& session, HubOnlineFlow& flow ) const;
        [[nodiscard]] bool isPost() const;
        [[nodiscard]] bool isChannelKiosk() const;

    private:
        PROPERTY( Category = "UI", DisplayName = "Panel Document", Tooltip = "RowPanelScreen document of the counter screen" )
        AssetRef<UIDocumentAsset> _panelDocument{};
        PROPERTY( Category = "Counter", DisplayName = "Kind", Tooltip = "Post, Stash, Guild or Channel" )
        hashed_string _kind{};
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
        PROPERTY( Transient )
        vector<PanelRow> _listRow; ///< 마지막에 만든 줄(누름은 보이는 줄로 푼다)
        PROPERTY( Transient )
        vector<MailView> _listShownParcel; ///< 줄의 `_argument` 가 가리키는 소포
        PROPERTY( Transient )
        vector<string> _listShownRecipient; ///< 줄의 `_argument` 가 가리키는 받는 이
        PROPERTY( Transient )
        vector<uint64> _listShownID; ///< 길드 줄의 `_argument` 가 가리키는 길드 · 계정
        PROPERTY( Transient )
        vector<string> _listShownName; ///< 길드 줄의 `_argument` 가 가리키는 버프 · 거점 · 자산 id
        PROPERTY( Transient )
        UIOwnedScreen _screen;
        Subscription  _usedSubscription; ///< 같은 오브젝트의 상호작용 완료 구독
    };
} // namespace sw
