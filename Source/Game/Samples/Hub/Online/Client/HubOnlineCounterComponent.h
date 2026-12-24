/**
 * @file HubOnlineCounterComponent.h
 * @brief 온라인 우편 · 창고 창구(NPC · 단말)입니다. 줄은 클라이언트 캐시로 만들고, 누른 줄은 `HubOnlineFlow` 의 요청이 됩니다.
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
    class HubOnlineFlow;
    class OnlineSessionSubsystem;

    /**
     * @class HubOnlineCounterComponent
     * @brief `_kind` 가 `Post` 면 소포 받기 · 반송 · 보내기, `Stash` 면 계정 공유 창고 화면을 엽니다.
     */
    REFLECT( Category = "FeatureDemo", DisplayName = "Hub Online Counter", Tooltip = "Online mail or account stash counter" )
    class HubOnlineCounterComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit HubOnlineCounterComponent( GameObject& owner );
        ~HubOnlineCounterComponent() override;

        void onBeginPlay() override;
        void onEndPlay() override;

        /** @brief 화면을 열고 우편 목록 · 창고를 새로 청합니다. 온라인 세션이 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Demo", Exec ) bool openPanel();
        /** @brief 화면의 @p row 번째 줄 단추와 같은 길입니다. 머리 줄 · 없는 줄이면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Demo", Exec ) bool pickRow( int32 row );

        FUNCTION( Watch = "Hub.OnlinePanelOpen", Tooltip = "Whether the online counter screen is open" )
        bool isPanelOpen() const { return _screen.find() != nullptr; }
        FUNCTION( Watch = "Hub.OnlinePanelRows", Tooltip = "Rows of the online counter as last built" )
        int32 countPanelRows() const { return static_cast<int32>( _listRow.size() ); }

    private:
        /** @brief 줄을 눌렀을 때 내는 요청입니다. */
        enum class Verb : uint8
        {
            None = 0,
            Refresh,
            ClaimParcel,
            ReturnParcel,
            Send,
            SendCashOnDelivery,
            StashAdd,
            StashTake,
            StashExpand
        };

        void               handleUsed( const GameObject& user );
        void               buildRows( vector<PanelRow>& outListRow );
        void               handleRow( int32 row );
        void               buildPostRows( OnlineSessionSubsystem& session );
        void               buildStashRows( OnlineSessionSubsystem& session );
        void               addRow( string label, Verb verb, int32 argument );
        uint64             computeRevision() const;
        void               requestRefresh( OnlineSessionSubsystem& session, HubOnlineFlow& flow ) const;
        [[nodiscard]] bool isPost() const;

    private:
        PROPERTY( Category = "UI", DisplayName = "Panel Document", Tooltip = "RowPanelScreen document of the counter screen" )
        AssetRef<UIDocumentAsset> _panelDocument{};
        PROPERTY( Category = "Counter", DisplayName = "Kind", Tooltip = "Post or Stash" )
        hashed_string _kind{};
        PROPERTY( Category = "Counter", DisplayName = "Amount", Min = 1, Tooltip = "Soft currency moved by one row" )
        int32 _amount{ 10 };
        PROPERTY( Category = "Counter", DisplayName = "Address Book", Tooltip = "Account display names parcels can be sent to" )
        vector<string> _listRecipient{};
        PROPERTY( Transient )
        vector<PanelRow> _listRow; ///< 마지막에 만든 줄(누름은 보이는 줄로 푼다)
        PROPERTY( Transient )
        vector<MailView> _listShownParcel; ///< 줄의 `_argument` 가 가리키는 소포
        PROPERTY( Transient )
        vector<string> _listShownRecipient; ///< 줄의 `_argument` 가 가리키는 받는 이
        PROPERTY( Transient )
        UIOwnedScreen _screen;
        Subscription  _usedSubscription; ///< 같은 오브젝트의 상호작용 완료 구독
    };
} // namespace sw
