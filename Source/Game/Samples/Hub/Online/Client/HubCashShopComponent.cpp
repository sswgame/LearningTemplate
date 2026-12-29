/**
 * @file HubCashShopComponent.cpp
 * @brief 캐시 상점(진열 · 입어 보기 · 선물 · 환불 · 구매 내역)과 거래소(위탁 판매) 창구입니다. 줄은 경제 클라이언트의 캐시로 만들고, 누른 줄은 서버 요청이 됩니다.
 * @details 가격 · 잔액 · 소유 · 한도 · 환불 기한은 서버가 판정합니다. 여기는 요청만 내며 로컬 지갑을 고치지 않습니다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Screen/UIOwnedScreen.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Client/Panel/RowPanelScreen.h"
#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountClient.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyClient.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/OfferCatalog.h"
#include "Game/Framework/Kits/Feature/Online/Mailbox/Runtime/MailboxClient.h"
#include "Game/Framework/Runtime/Base/ContentRule/ContentRatingSubsystem.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceSelection.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Framework/Runtime/Online/Service/OnlineSessionSubsystem.h"
#include "Game/Samples/Hub/Online/Client/HubReplyState.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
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
        [[nodiscard]] FUNCTION( Category = "Demo", DevCommand )
        bool openPanel();
        /** @brief @p action(줄 명령 함수 이름)의 @p nth 번째 줄을 누릅니다. 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Demo", DevCommand )
        bool pickAction( const string& action, int32 nth );
        /** @brief 열린 화면의 글 칸(받는 이 이름 · 판매 가격)에 @p text 를 넣습니다. 화면이 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Demo", DevCommand )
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
        PROPERTY( NoSave )
        vector<PanelRow> _listRow; ///< 마지막에 만든 줄(누름은 보이는 줄로 푼다)
        PROPERTY( NoSave )
        vector<string> _listShownID; ///< 줄의 `_argument` 가 가리키는 상품 · 등록 · 내역 키 · 자산 id
        PROPERTY( NoSave )
        UIOwnedScreen _screen;
        PROPERTY( NoSave )
        shared_ptr<const OfferCatalog> _offers;
        PROPERTY( NoSave )
        shared_ptr<HubReplyState> _replyState; ///< 요청 답이 약한 참조로 잡는다
        PROPERTY( NoSave )
        AppearanceSelection _baseline; ///< 입어 보기 전의 외형
        PROPERTY( NoSave )
        string _armedOffer; ///< 한 번 눌러 확인을 기다리는 상품. 비면 없다
        PROPERTY( NoSave )
        string       _notification; ///< 요청을 내지 못한 까닭(가격 · 이름이 없다)
        Subscription _usedSubscription;
        PROPERTY( NoSave )
        uint32 _pressCount; ///< 누를 때마다 올라 줄을 다시 만든다
        PROPERTY( NoSave )
        hashed_string _armedVerb; ///< `_armedOffer` 를 어느 줄 명령으로 눌렀나
        PROPERTY( NoSave )
        uint8 _bPreviewActive : 1;
        PROPERTY( NoSave )
        uint8 _bMineOnly : 1;
    };

    namespace
    {
        struct HubCashShopComponentInternal
        {
            static constexpr const utf8* kShopType   = "Shop";
            static constexpr const utf8* kMarketType = "Market";

            static EconomyClient* findEconomy()
            {
                OnlineSessionSubsystem* const pSession = AccountClient::findSignedSession();
                return pSession != nullptr ? pSession->find<EconomyClient>() : nullptr;
            }

            template <typename TReply>
            static void recordReply( const weak_ptr<HubReplyState>& weakState, const OnlineResult<TReply>& result )
            {
                const shared_ptr<HubReplyState> state = weakState.lock();
                if ( state == nullptr )
                    return;
                if ( result._errorCode != OnlineError::kOk )
                    state->recordResult( OnlineError::getName( result._errorCode ) );
                else
                    state->recordResult( EnumNameCache::getEnumName( result._reply._result ) );
            }

            /**
             * @brief 잔액 · 소유는 경제 클라이언트의 훅이 캐시에 넣는다. 거절 답은 훅에 오지 않아 결과 이름은 여기서 남긴다.
             * @details 성공하면 지갑을 다시 받는다 — 상품마다 산 수와 월 결제 금액은 지갑 응답만 싣는다. 답은 @p economy 가 부르므로 그 안에서 살아 있다.
             */
            template <typename TKey>
            static void send( EconomyClient& economy, const typename EconomyClient::MethodOf<TKey>::Request& request, const shared_ptr<HubReplyState>& replyState )
            {
                const weak_ptr<HubReplyState> weak     = replyState;
                EconomyClient* const          pEconomy = &economy;
                const auto                    onReply  = [weak, pEconomy]( const OnlineResult<typename EconomyClient::MethodOf<TKey>::Reply>& result )
                {
                    recordReply( weak, result );
                    if ( result.isOk() )
                        HubReplyState::sendRead<EconomyGetWalletMethod>( *pEconomy, OnlineNoBody{}, weak );
                };
                (void)economy.call<TKey>( request, SW_DELEGATE_LAMBDA( OnlineReplyDelegate<typename EconomyClient::MethodOf<TKey>::Reply>, onReply ), NetIdempotencyKey{} );
            }

            /** @brief 캐시 상점에 진열하는 상품입니다: 분류가 있는 가상 재화 고정 상품(확률 상품은 확률을 공시하는 상점 화면이 판다). */
            [[nodiscard]] static bool isDisplayed( const OfferDef& offer )
            {
                const bool bCategorized = offer._category.empty() == false && offer._listPrice.size() == 1;
                return bCategorized && offer.isRealMoney() == false && offer.isRandom() == false;
            }
        };
    } // namespace

    HubCashShopComponent::HubCashShopComponent( GameObject& owner )
        : Component{ owner }
        , _listRow{}
        , _listShownID{}
        , _screen{}
        , _offers{}
        , _replyState{ make_shared<HubReplyState>() }
        , _baseline{}
        , _armedOffer{}
        , _notification{}
        , _usedSubscription{}
        , _pressCount{ 0 }
        , _armedVerb{}
        , _bPreviewActive{ SW_FALSE }
        , _bMineOnly{ SW_FALSE }
    {
        setCanEverTick( false );
    }

    HubCashShopComponent::~HubCashShopComponent() = default;

    void HubCashShopComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _usedSubscription     = InteractableComponent::registerCompleted<&HubCashShopComponent::handleUsed>( *this );
        const bool bKnownType = isMarket() || _type == hashed_string( HubCashShopComponentInternal::kShopType );
        if ( bKnownType == false )
            SW_LOG_ERROR_ID( "HubCashShop.UnknownType", "Cash shop counter '%#' has the unknown type '%#' (Shop or Market)", getOwnerName().c_str(), _type.c_str() );
    }

    void HubCashShopComponent::onEndPlay()
    {
        endPreview();
        _usedSubscription.reset();
        _screen.reset();
        Component::onEndPlay();
    }

    void HubCashShopComponent::onTick( TickContext& context )
    {
        if ( _screen.find() != nullptr )
            return;
        // 마네킹은 남의 오브젝트라 틱 뒤에 되돌린다
        context.deferPostTickOnComponent( *this, []( HubCashShopComponent& shop, GameObjectManager& )
        { shop.endPreview(); } );
    }

    bool HubCashShopComponent::isMarket() const
    {
        return _type == hashed_string( HubCashShopComponentInternal::kMarketType );
    }

    string HubCashShopComponent::getLastReply() const
    {
        return _replyState->_lastResult;
    }

    bool HubCashShopComponent::openPanel()
    {
        UISubsystem* const            pUI      = GameInstanceSubsystem::findSubsystem<UISubsystem>();
        OnlineSessionSubsystem* const pSession = GameInstanceSubsystem::findSubsystem<OnlineSessionSubsystem>();
        EconomyClient* const          pEconomy = HubCashShopComponentInternal::findEconomy();
        const bool                    bMissing = pUI == nullptr || pSession == nullptr || pEconomy == nullptr;
        if ( bMissing )
            return false;
        const DataPath& offerCatalog = pSession->getGameSettings()._onlineOfferCatalog;
        if ( offerCatalog.isSet() == false )
            return false;
        _offers = SharedAssetCache<OfferCatalog>::load( offerCatalog.get() ).snapshot();
        if ( _offers == nullptr )
            return false;
        _armedOffer.clear();
        _armedVerb = hashed_string{};
        _notification.clear();
        _replyState->_lastResult.clear();
        requestRefresh( *pEconomy );
        const RowPanelScreen::RowRevisionDelegate revision = SW_DELEGATE_METHOD( RowPanelScreen::RowRevisionDelegate, &HubCashShopComponent::computeRevision, this );
        _screen.reset(); // 앞 화면을 닫고 연다
        _screen = RowPanelScreen::openOwned<&HubCashShopComponent::populateRows, &HubCashShopComponent::handleRow>( *pUI, _panelDocument.path(), *this, revision );
        return _screen.isHeld();
    }

    void HubCashShopComponent::requestRefresh( EconomyClient& economy ) const
    {
        _replyState->beginRefresh();
        HubReplyState::sendRead<EconomyGetWalletMethod>( economy, OnlineNoBody{}, _replyState );
        if ( isMarket() )
        {
            EconomyMarketRequest request;
            request._bMineOnly = _bMineOnly;
            HubReplyState::sendRead<EconomyBrowseMarketMethod>( economy, request, _replyState );
            return;
        }
        HubReplyState::sendRead<EconomyGetHistoryMethod>( economy, EconomyHistoryRequest{}, _replyState );
    }

    bool HubCashShopComponent::typeText( const string& text )
    {
        RowPanelScreen* const pScreen = static_cast<RowPanelScreen*>( _screen.find() ); // 이 컴포넌트는 `RowPanelScreen` 만 연다
        return pScreen != nullptr && pScreen->setInputText( text );
    }

    string HubCashShopComponent::getTypedText() const
    {
        RowPanelScreen* const pScreen = static_cast<RowPanelScreen*>( _screen.find() );
        return pScreen != nullptr ? pScreen->getInputText() : string{};
    }

    bool HubCashShopComponent::pickAction( const string& action, int32 nth )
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

    uint64 HubCashShopComponent::computeRevision() const
    {
        const EconomyClient* const pEconomy = HubCashShopComponentInternal::findEconomy();
        const uint64               revision = pEconomy != nullptr ? pEconomy->getRevision() + 1 : 0;
        return revision + _pressCount + _replyState->_replyCount;
    }

    void HubCashShopComponent::handleUsed( const GameObject& /*user*/ )
    {
        if ( openPanel() == false )
            SW_LOG_WARNING_ID( "HubCashShop.OpenRefused", "Cash shop counter '%#' could not open - no signed-in online session or offer catalog", getOwnerName().c_str() );
    }

    void HubCashShopComponent::addRow( string label, const utf8* pCommand, string id )
    {
        _listRow.push_back( PanelRow{ std::move( label ), hashed_string{}, PanelRow::makeCommand( pCommand ), static_cast<int32>( _listShownID.size() ) } );
        _listShownID.push_back( std::move( id ) );
    }

    string HubCashShopComponent::findShownID( int32 argument ) const
    {
        return VectorUtil::isValidIndex( _listShownID, argument ) ? _listShownID[static_cast<size_t>( argument )] : string{};
    }

    bool HubCashShopComponent::isArmed( const utf8* pCommand, const string& id ) const
    {
        return _armedVerb == hashed_string( pCommand ) && _armedOffer == id;
    }

    bool HubCashShopComponent::confirmArmed( const utf8* pCommand, const string& id )
    {
        if ( isArmed( pCommand, id ) )
            return true;
        _armedVerb  = hashed_string( pCommand );
        _armedOffer = id;
        return false;
    }

    void HubCashShopComponent::populateRows( vector<PanelRow>& outListRow )
    {
        _listRow.clear();
        _listShownID.clear();
        const EconomyClient* const pEconomy = HubCashShopComponentInternal::findEconomy();
        if ( pEconomy == nullptr || _offers == nullptr )
        {
            addRow( SW_LOCKEY( "HubShop", "NotLoggedIn" ) );
            outListRow = _listRow;
            return;
        }
        StringBuilder<constant::buffer::kMax256> line;
        for ( const LedgerBalance& balance : pEconomy->getBalances() )
        {
            if ( balance._assetID.getType() != LedgerAssetType::Currency )
                continue;
            line.clear();
            line.appendFormat( "%#   %#", balance._assetID.getText(), balance._amount ); // 자산 id 와 수라 문구가 아니다
            addRow( line.toString() );
        }
        if ( _notification.empty() == false )
            addRow( _notification );
        else if ( _replyState->getShownResult().empty() == false )
            addRow( SW_LOCKEYFORMAT( "HubShop", "LastRequest", TextArgumentList().addText( "result", _replyState->getShownResult() ) ) );
        addRow( SW_LOCKEY( "HubShop", "Refresh" ), SW_FUNCTION_NAME_TEXT( HubCashShopComponent, refresh ) );
        if ( isMarket() )
            populateMarketRows( *pEconomy );
        else
            populateShopRows( *pEconomy );
        outListRow = _listRow;
    }

    void HubCashShopComponent::populateShopRows( const EconomyClient& economy )
    {
        // 월 결제 한도 — 금액을 아직 못 받았으면 모른다고 적는다
        static const hashed_string    s_limitRule( "commerce.monthlyPayLimit" );
        ContentRatingSubsystem* const pRating   = GameInstanceSubsystem::findSubsystem<ContentRatingSubsystem>();
        const optional<int32>         limit     = pRating != nullptr ? pRating->readRule( s_limitRule ) : nullopt;
        const optional<int64>&        monthPaid = economy.getMonthPaid();
        if ( limit.has_value() && monthPaid.has_value() )
        {
            const int64 left = MathUtil::max( int64{ *limit } - *monthPaid, int64{ 0 } );
            addRow( SW_LOCKEYFORMAT( "HubShop", "MonthPaid", TextArgumentList().addInteger( "paid", *monthPaid ).addInteger( "limit", *limit ).addInteger( "left", left ) ) );
        }
        else
        {
            addRow( SW_LOCKEY( "HubShop", "MonthPaidUnknown" ) );
        }
        addRow( SW_LOCKEY( "HubShop", "ClaimMail" ), SW_FUNCTION_NAME_TEXT( HubCashShopComponent, claimMail ) );
        if ( _bPreviewActive == SW_TRUE )
            addRow( SW_LOCKEY( "HubShop", "StopTryOn" ), SW_FUNCTION_NAME_TEXT( HubCashShopComponent, endTryOn ) );

        vector<string> listCategory;
        for ( const OfferDef& offer : _offers->getOffers() )
        {
            if ( HubCashShopComponentInternal::isDisplayed( offer ) )
                VectorUtil::addUnique( listCategory, offer._category );
        }
        for ( const string& category : listCategory )
        {
            addRow( category );
            for ( const OfferDef& offer : _offers->getOffers() )
            {
                if ( HubCashShopComponentInternal::isDisplayed( offer ) == false || offer._category != category )
                    continue;
                TextArgumentList arguments;
                arguments.addText( "item", offer._id ).addInteger( "price", offer._listPrice[0]._amount ).addText( "currency", offer._listPrice[0]._assetID.getText() );
                const bool bBuyArmed  = isArmed( SW_FUNCTION_NAME_TEXT( HubCashShopComponent, buy ), offer._id );
                const bool bGiftArmed = isArmed( SW_FUNCTION_NAME_TEXT( HubCashShopComponent, gift ), offer._id );
                addRow( bBuyArmed ? SW_LOCKEYFORMAT( "HubShop", "ConfirmBuy", arguments ) : SW_LOCKEYFORMAT( "HubShop", "Buy", arguments ), SW_FUNCTION_NAME_TEXT( HubCashShopComponent, buy ), offer._id );
                const bool bUsesKnown = offer._limitPerAccount > 0 && monthPaid.has_value(); // 지갑을 받기 전에는 산 수를 모른다
                if ( bUsesKnown )
                {
                    const EconomyPurchaseUse* const pUse = VectorUtil::findBy<&EconomyPurchaseUse::_offerID>( economy.getPurchaseUses(), offer._id );
                    const int64                     left = MathUtil::max( int64{ offer._limitPerAccount } - ( pUse != nullptr ? pUse->_count : 0 ), int64{ 0 } );
                    addRow( SW_LOCKEYFORMAT( "HubShop", "LimitLeft", TextArgumentList().addInteger( "left", left ).addInteger( "limit", offer._limitPerAccount ) ) );
                }
                if ( offer._tryOnItem.empty() == false && findPreviewAppearance() != nullptr )
                    addRow( SW_LOCKEYFORMAT( "HubShop", "TryOn", arguments ), SW_FUNCTION_NAME_TEXT( HubCashShopComponent, tryOn ), offer._id );
                if ( offer._bGiftable )
                    addRow( bGiftArmed ? SW_LOCKEYFORMAT( "HubShop", "ConfirmGift", arguments ) : SW_LOCKEYFORMAT( "HubShop", "Gift", arguments ), SW_FUNCTION_NAME_TEXT( HubCashShopComponent, gift ), offer._id );
            }
        }

        addRow( SW_LOCKEY( "HubShop", "History" ) );
        for ( const EconomyHistoryEntry& entry : economy.getHistory() )
        {
            if ( entry._purchaseKey.empty() )
                continue;
            addRow( SW_LOCKEYFORMAT( "HubShop", "Refund", TextArgumentList().addText( "item", entry._memo ) ), SW_FUNCTION_NAME_TEXT( HubCashShopComponent, refund ), entry._purchaseKey );
        }
    }

    void HubCashShopComponent::populateMarketRows( const EconomyClient& economy )
    {
        addRow( _bMineOnly == SW_TRUE ? SW_LOCKEY( "HubShop", "ShowAll" ) : SW_LOCKEY( "HubShop", "ShowMine" ), SW_FUNCTION_NAME_TEXT( HubCashShopComponent, toggleMine ) );
        for ( const EconomyListingView& listing : economy.getListings() )
        {
            const bool       bMine = listing._bMine == SW_TRUE;
            TextArgumentList arguments;
            arguments.addText( "item", listing._assetID.getText() ).addInteger( "amount", listing._amount ).addInteger( "price", listing._price ).addText( "currency", listing._currencyID.getText() );
            addRow( bMine ? SW_LOCKEYFORMAT( "HubShop", "TakeBack", arguments ) : SW_LOCKEYFORMAT( "HubShop", "BuyListing", arguments ), bMine ? SW_FUNCTION_NAME_TEXT( HubCashShopComponent, cancelListing ) : SW_FUNCTION_NAME_TEXT( HubCashShopComponent, buyListing ),
                    listing._listingID );
        }
        for ( const LedgerBalance& balance : economy.getBalances() )
        {
            if ( balance._assetID.getType() != LedgerAssetType::Item || balance._amount <= 0 )
                continue;
            const string assetID = string( balance._assetID.getText() );
            addRow( SW_LOCKEYFORMAT( "HubShop", "Sell", TextArgumentList().addText( "item", assetID ).addInteger( "amount", balance._amount ) ), SW_FUNCTION_NAME_TEXT( HubCashShopComponent, sell ), assetID );
        }
    }

    void HubCashShopComponent::handleRow( int32 row )
    {
        if ( VectorUtil::isValidIndex( _listRow, row ) == false )
            return;
        // 값을 치르는 줄(구매 · 선물)은 두 번 눌러야 낸다. 이번 누름이 확인 대기를 새로 걸지 않았으면 푼다(다른 줄을 누르면 풀린다).
        const hashed_string armedVerb  = _armedVerb;
        const string        armedOffer = _armedOffer;
        _notification.clear();
        ++_pressCount;
        (void)RowPanelScreen::pressRow( *this, _listRow, row ); // 로그인한 세션 · 대상이 없으면 명령이 거절한다
        if ( _armedVerb == armedVerb && _armedOffer == armedOffer )
        {
            _armedOffer.clear();
            _armedVerb = hashed_string{};
        }
    }

    bool HubCashShopComponent::refresh( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        EconomyClient* const pEconomy = HubCashShopComponentInternal::findEconomy();
        if ( pEconomy == nullptr )
            return false;
        requestRefresh( *pEconomy );
        return true;
    }

    bool HubCashShopComponent::buy( const hashed_string& /*id*/, int32 argument )
    {
        EconomyClient* const pEconomy = HubCashShopComponentInternal::findEconomy();
        if ( pEconomy == nullptr )
            return false;
        const string offerID = findShownID( argument );
        if ( confirmArmed( SW_CURRENT_FUNCTION_NAME, offerID ) == false )
            return true; // 한 번 더 누르면 낸다
        EconomyPurchaseRequest request;
        request._offerID = offerID;
        HubCashShopComponentInternal::send<EconomyPurchaseMethod>( *pEconomy, request, _replyState );
        return true;
    }

    bool HubCashShopComponent::tryOn( const hashed_string& /*id*/, int32 argument )
    {
        const OfferDef* const pOffer = _offers != nullptr ? _offers->findOffer( findShownID( argument ) ) : nullptr;
        if ( pOffer == nullptr )
            return false;
        previewOffer( *pOffer );
        return true;
    }

    bool HubCashShopComponent::endTryOn( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        endPreview();
        return true;
    }

    bool HubCashShopComponent::gift( const hashed_string& /*id*/, int32 argument )
    {
        EconomyClient* const pEconomy = HubCashShopComponentInternal::findEconomy();
        if ( pEconomy == nullptr )
            return false;
        EconomyGiftRequest request;
        request._offerID       = findShownID( argument );
        request._recipientName = getTypedText();
        if ( request._recipientName.empty() )
        {
            _notification = SW_LOCKEY( "HubShop", "NeedName" );
            return false;
        }
        if ( confirmArmed( SW_CURRENT_FUNCTION_NAME, request._offerID ) == false )
            return true; // 한 번 더 누르면 낸다
        HubCashShopComponentInternal::send<EconomyGiftPurchaseMethod>( *pEconomy, request, _replyState );
        return true;
    }

    bool HubCashShopComponent::refund( const hashed_string& /*id*/, int32 argument )
    {
        EconomyClient* const pEconomy = HubCashShopComponentInternal::findEconomy();
        if ( pEconomy == nullptr )
            return false;
        EconomyRefundRequest request;
        request._purchaseKey = findShownID( argument );
        HubCashShopComponentInternal::send<EconomyRefundPurchaseMethod>( *pEconomy, request, _replyState );
        return true;
    }

    bool HubCashShopComponent::toggleMine( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        EconomyClient* const pEconomy = HubCashShopComponentInternal::findEconomy();
        if ( pEconomy == nullptr )
            return false;
        _bMineOnly = _bMineOnly == SW_TRUE ? SW_FALSE : SW_TRUE;
        requestRefresh( *pEconomy );
        return true;
    }

    bool HubCashShopComponent::sell( const hashed_string& /*id*/, int32 argument )
    {
        EconomyClient* const pEconomy = HubCashShopComponentInternal::findEconomy();
        if ( pEconomy == nullptr )
            return false;
        const string text   = getTypedText();
        int64        price  = 0;
        const bool   bPrice = StringUtil::parseInt64( text, price ) && price > 0;
        if ( bPrice == false )
        {
            _notification = SW_LOCKEY( "HubShop", "NeedPrice" );
            return false;
        }
        EconomySellRequest request;
        request._assetID = LedgerAssetID::parseOrEmpty( findShownID( argument ) );
        request._amount  = 1; // 줄 하나가 한 개를 판다
        request._price   = price;
        HubCashShopComponentInternal::send<EconomySellOnMarketMethod>( *pEconomy, request, _replyState );
        return true;
    }

    bool HubCashShopComponent::buyListing( const hashed_string& /*id*/, int32 argument )
    {
        EconomyClient* const pEconomy = HubCashShopComponentInternal::findEconomy();
        if ( pEconomy == nullptr )
            return false;
        EconomyListingRequest request;
        request._listingID = findShownID( argument );
        HubCashShopComponentInternal::send<EconomyBuyFromMarketMethod>( *pEconomy, request, _replyState );
        return true;
    }

    bool HubCashShopComponent::cancelListing( const hashed_string& /*id*/, int32 argument )
    {
        EconomyClient* const pEconomy = HubCashShopComponentInternal::findEconomy();
        if ( pEconomy == nullptr )
            return false;
        EconomyListingRequest request;
        request._listingID = findShownID( argument );
        HubCashShopComponentInternal::send<EconomyCancelListingMethod>( *pEconomy, request, _replyState );
        return true;
    }

    bool HubCashShopComponent::claimMail( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        // 선물은 우편으로 온다. 받은 재화 · 물건은 서버의 잔액 알림이 지갑에 반영한다
        OnlineSessionSubsystem* const pSession = AccountClient::findSignedSession();
        MailboxClient* const          pMailbox = pSession != nullptr ? pSession->find<MailboxClient>() : nullptr;
        if ( pMailbox == nullptr )
            return false;
        const weak_ptr<HubReplyState> weak    = _replyState;
        const auto                    onReply = [weak]( const OnlineResult<MailboxClaimReply>& result )
        { HubCashShopComponentInternal::recordReply( weak, result ); };
        (void)pMailbox->call<MailboxClaimAllMethod>( SW_DELEGATE_LAMBDA( OnlineReplyDelegate<MailboxClaimReply>, onReply ) );
        return true;
    }

    CharacterAppearanceComponent* HubCashShopComponent::findPreviewAppearance() const
    {
        GameObjectManager* const pManager = findMutableManager();
        GameObject* const        pObject  = pManager != nullptr ? pManager->findGameObjectByName( hashed_string( _previewObject.c_str() ) ) : nullptr;
        return pObject != nullptr ? pObject->getComponent<CharacterAppearanceComponent>() : nullptr;
    }

    void HubCashShopComponent::previewOffer( const OfferDef& offer )
    {
        CharacterAppearanceComponent* const pAppearance = findPreviewAppearance();
        if ( pAppearance == nullptr )
            return;
        if ( _bPreviewActive == SW_FALSE )
            pAppearance->captureSelection( _baseline );
        _bPreviewActive = SW_TRUE;
        setCanEverTick( true );
        AppearanceSelection   preview = _baseline;
        AppearanceSlotRequest slot;
        slot._slot   = hashed_string( offer._tryOnSlot.c_str() );
        slot._itemID = hashed_string( offer._tryOnItem.c_str() );
        VectorUtil::upsertBy<&AppearanceSlotRequest::_slot>( preview._listSlot, slot );
        pAppearance->applySelection( preview );
    }

    void HubCashShopComponent::endPreview()
    {
        if ( _bPreviewActive == SW_FALSE )
            return;
        _bPreviewActive = SW_FALSE;
        setCanEverTick( false );
        CharacterAppearanceComponent* const pAppearance = findPreviewAppearance();
        if ( pAppearance != nullptr )
            pAppearance->applySelection( _baseline );
    }
} // namespace sw

#include "HubCashShopComponent.cpp.gen.inl"
