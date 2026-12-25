/**
 * @file HubCashShopComponent.h
 * @brief 캐시 상점(진열 · 입어 보기 · 선물 · 환불 · 구매 내역)과 거래소(위탁 판매) 창구입니다. 줄은 경제 클라이언트의 캐시로 만들고, 누른 줄은 서버 요청이 됩니다.
 * @details 가격 · 잔액 · 소유 · 한도 · 환불 기한은 서버가 판정합니다. 여기는 요청만 내며 로컬 지갑을 고치지 않습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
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
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceSelection.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class CharacterAppearanceComponent;
    class EconomyClient;
    class OfferCatalog;
    struct HubCashShopReplyState;
    struct OfferDef;

    /**
     * @class HubCashShopComponent
     * @brief `_kind` 가 `Shop` 이면 캐시 상점, `Market` 이면 거래소 화면을 엽니다.
     */
    REFLECT( Category = "FeatureDemo", DisplayName = "Hub Cash Shop", Tooltip = "Cash shop or player market counter", TickMode = Main )
    class HubCashShopComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit HubCashShopComponent( GameObject& owner );
        ~HubCashShopComponent() override;

        void onBeginPlay() override;
        void onEndPlay() override;
        /** @brief 입어 보는 동안만 돕니다. 화면이 닫히면 외형을 되돌립니다. */
        void onTick( TickContext& context ) override;

        /** @brief 마지막 거래 요청의 결과 이름입니다. 거절도 남습니다. 비면 아직 답이 없습니다. */
        FUNCTION( Watch = "Hub.CashShopLastReply", Tooltip = "Outcome name of the last trade request of this counter" )
        string getLastReply() const;

        /** @brief 화면을 열고 지갑 · 구매 내역(거래소는 목록)을 새로 청합니다. 로그인한 세션이 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Demo", Exec ) bool openPanel();
        /** @brief @p action(`Command` 이름)의 @p nth 번째 줄을 누릅니다. 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Demo", Exec ) bool pickAction( const string& action, int32 nth );
        /** @brief 열린 화면의 글 칸(받는 이 이름 · 판매 가격)에 @p text 를 넣습니다. 화면이 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Demo", Exec ) bool typeText( const string& text );

        /** @brief 줄을 눌렀을 때 하는 일입니다. `pickAction` 이 이 이름을 받습니다. */
        ENUM()
        enum class Command : uint8
        {
            None = 0,
            Refresh,
            Buy,
            TryOn,
            EndTryOn,
            Gift,
            Refund,
            ToggleMine,
            Sell,
            BuyListing,
            CancelListing,
            ClaimMail
        };

    private:
        void               handleUsed( const GameObject& user );
        void               populateRows( vector<PanelRow>& outListRow );
        void               handleRow( int32 row );
        uint64             computeRevision() const;
        void               populateShopRows( const EconomyClient& economy );
        void               populateMarketRows( const EconomyClient& economy );
        void               addRow( string label, Command verb, string id = string{} );
        void               requestRefresh( EconomyClient& economy ) const;
        void               tryOn( const OfferDef& offer );
        void               endTryOn();
        string             getTypedText() const; ///< 열린 화면의 글 칸. 화면이 없으면 빈 글
        [[nodiscard]] bool isMarket() const;
        /** @brief 입어 보기를 입힐 외형입니다(`_previewObject`). 없으면 nullptr 입니다. */
        CharacterAppearanceComponent* findPreviewAppearance() const;

    private:
        PROPERTY( Category = "UI", DisplayName = "Panel Document", Tooltip = "RowPanelScreen document of the counter screen (needs the Input text field)" )
        AssetRef<UIDocumentAsset> _panelDocument{};
        PROPERTY( Category = "Counter", DisplayName = "Kind", Tooltip = "Shop or Market" )
        hashed_string _kind{};
        PROPERTY( Category = "Counter", DisplayName = "Preview Object", Tooltip = "Object whose Character Appearance shows the tried-on item" )
        string _previewObject{};
        PROPERTY( Transient )
        vector<PanelRow> _listRow; ///< 마지막에 만든 줄(누름은 보이는 줄로 푼다)
        PROPERTY( Transient )
        vector<string> _listShownID; ///< 줄의 `_argument` 가 가리키는 상품 · 등록 · 내역 키 · 자산 id
        PROPERTY( Transient )
        UIOwnedScreen _screen;
        PROPERTY( Transient )
        shared_ptr<const OfferCatalog> _offers;
        PROPERTY( Transient )
        shared_ptr<HubCashShopReplyState> _replyState; ///< 요청 답이 약한 참조로 잡는다
        PROPERTY( Transient )
        AppearanceSelection _baseline; ///< 입어 보기 전의 외형
        PROPERTY( Transient )
        string _armedOffer; ///< 한 번 눌러 확인을 기다리는 상품. 비면 없다
        PROPERTY( Transient )
        string       _notification; ///< 요청을 내지 못한 까닭(가격 · 이름이 없다)
        Subscription _usedSubscription;
        PROPERTY( Transient )
        uint32 _pressCount; ///< 누를 때마다 올라 줄을 다시 만든다
        PROPERTY( Transient )
        Command _armedVerb; ///< `_armedOffer` 를 어느 줄에서 눌렀나
        PROPERTY( Transient )
        uint8 _bPreviewActive : 1;
        PROPERTY( Transient )
        uint8 _bMineOnly : 1;
    };
} // namespace sw
