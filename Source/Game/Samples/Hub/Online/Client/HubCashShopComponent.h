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
    struct HubReplyState;
    struct OfferDef;

    /**
     * @class HubCashShopComponent
     * @brief `_type` 가 `Shop` 이면 캐시 상점, `Market` 이면 거래소 화면을 엽니다.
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

        /** @brief 마지막 거래 요청의 결과 이름입니다. 거절도 남습니다. 비면 아직 답이 없습니다. 새로 고침의 거절은 화면 줄만 보입니다(`HubReplyState`). */
        FUNCTION( Watch = "Hub.CashShopLastReply", Tooltip = "Outcome name of the last trade request of this counter" )
        string getLastReply() const;

        /** @brief 화면을 열고 지갑 · 구매 내역(거래소는 목록)을 새로 청합니다. 로그인한 세션이 없으면 false 입니다. 청한 것이 거절되면 화면의 "마지막 요청" 줄이 까닭을 보입니다. */
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool openPanel();
        /** @brief @p action(줄 명령 함수 이름)의 @p nth 번째 줄을 누릅니다. 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool pickAction( const string& action, int32 nth );
        /** @brief 열린 화면의 글 칸(받는 이 이름 · 판매 가격)에 @p text 를 넣습니다. 화면이 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Demo", Exec )
        bool typeText( const string& text );

        // 줄 명령이다. 줄(`PanelRow::_command`)이 함수 이름으로 부른다(`RowPanelScreen::runCommand`) — 명령을 더하면 여기 함수 하나를 더하고 줄이 그 이름을 싣는다.
        // `pickAction` 이 이 이름을 받는다. @p argument 는 마지막에 만든 줄이 가리키는 상품 · 등록 · 내역 키 · 자산 id 의 자리(`_listShownID`)다. 로그인한 세션 · 대상이 없으면 false 이고, 요청의 결과는 서버 답이 알린다.
        FUNCTION( Category = "Cash Shop Row", Tooltip = "Request the wallet and the lists of this counter again" )
        bool refresh( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Cash Shop Row", Tooltip = "Buy the shown offer (press twice to confirm)" )
        bool buy( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Cash Shop Row", Tooltip = "Show the item of the shown offer on the preview object" )
        bool tryOn( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Cash Shop Row", Tooltip = "Put the preview object back" )
        bool endTryOn( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Cash Shop Row", Tooltip = "Gift the shown offer to the typed account name (press twice to confirm)" )
        bool gift( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Cash Shop Row", Tooltip = "Refund the shown purchase" )
        bool refund( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Cash Shop Row", Tooltip = "Show all listings or only mine" )
        bool toggleMine( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Cash Shop Row", Tooltip = "List one of the shown asset at the typed price" )
        bool sell( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Cash Shop Row", Tooltip = "Buy the shown listing" )
        bool buyListing( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Cash Shop Row", Tooltip = "Take the shown listing back" )
        bool cancelListing( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Cash Shop Row", Tooltip = "Claim every mail attachment" )
        bool claimMail( const hashed_string& id, int32 argument );

    private:
        void   handleUsed( const GameObject& user );
        void   populateRows( vector<PanelRow>& outListRow );
        void   handleRow( int32 row );
        uint64 computeRevision() const;
        void   populateShopRows( const EconomyClient& economy );
        void   populateMarketRows( const EconomyClient& economy );
        /** @brief 줄 하나를 붙입니다. @p pCommand 는 누르면 부를 줄 명령 함수 이름이고, 없으면 글자 줄입니다. */
        void addRow( string label, const utf8* pCommand = nullptr, string id = string{} );
        /** @brief 줄의 @p argument 자리가 가리키는 상품 · 등록 · 내역 키 · 자산 id 입니다. 없는 자리면 빈 글입니다. */
        string findShownID( int32 argument ) const;
        /** @brief 줄 명령 @p pCommand 가 @p id 에서 확인을 기다리는 중이면 true 입니다. */
        bool isArmed( const utf8* pCommand, const string& id ) const;
        /** @brief 값을 치르는 줄 명령 @p pCommand 를 @p id 에 두 번째로 눌렀으면 true 입니다. 처음이면 확인을 기다리게 걸고 false 입니다. */
        [[nodiscard]] bool confirmArmed( const utf8* pCommand, const string& id );
        void               requestRefresh( EconomyClient& economy ) const;
        void               previewOffer( const OfferDef& offer );
        void               endPreview();
        string             getTypedText() const; ///< 열린 화면의 글 칸. 화면이 없으면 빈 글
        [[nodiscard]] bool isMarket() const;
        /** @brief 입어 보기를 입힐 외형입니다(`_previewObject`). 없으면 nullptr 입니다. */
        CharacterAppearanceComponent* findPreviewAppearance() const;

    private:
        PROPERTY( Category = "UI", DisplayName = "Panel Document", Tooltip = "RowPanelScreen document of the counter screen (needs the Input text field)" )
        AssetRef<UIDocumentAsset> _panelDocument{};
        PROPERTY( Category = "Counter", DisplayName = "Type", Tooltip = "Shop or Market" )
        hashed_string _type{};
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
        shared_ptr<HubReplyState> _replyState; ///< 요청 답이 약한 참조로 잡는다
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
        hashed_string _armedVerb; ///< `_armedOffer` 를 어느 줄 명령으로 눌렀나
        PROPERTY( Transient )
        uint8 _bPreviewActive : 1;
        PROPERTY( Transient )
        uint8 _bMineOnly : 1;
    };
} // namespace sw
