#include "pch.h"

#include "Game/Samples/Hub/Online/Client/HubCashShopComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountClient.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyClient.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/OfferCatalog.h"
#include "Game/Framework/Runtime/Base/ContentRule/ContentRatingSubsystem.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Framework/Runtime/Online/Service/OnlineSessionSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct HubCashShopInternal
        {
            static constexpr const utf8* kShopKind   = "Shop";
            static constexpr const utf8* kMarketKind = "Market";

            /** @brief 로그인한 세션의 경제 클라이언트입니다. 없으면 nullptr 입니다. */
            static EconomyClient* findEconomy()
            {
                OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
                const AccountClient* const    pAccount = pSession != nullptr ? pSession->find<AccountClient>() : nullptr;
                const bool                    bSigned  = pAccount != nullptr && pAccount->isLoggedIn();
                return bSigned ? pSession->find<EconomyClient>() : nullptr;
            }

            /** @brief 답은 경제 클라이언트의 훅이 캐시에 넣는다. 화면은 갱신 번호를 보고 다시 그린다. */
            template <typename TMethod>
            static void send( EconomyClient& economy, const typename TMethod::Request& request )
            {
                (void)economy.call<TMethod>( request, OnlineReplyDelegate<TMethod>{}, NetIdempotencyKey{} );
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
        , _baseline{}
        , _armedOffer{}
        , _notification{}
        , _usedSubscription{}
        , _pressCount{ 0 }
        , _bPreviewActive{ SW_FALSE }
        , _bMineOnly{ SW_FALSE }
    {
        setCanEverTick( false );
    }

    HubCashShopComponent::~HubCashShopComponent() = default;

    void HubCashShopComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _usedSubscription     = InteractableComponent::listenCompleted<&HubCashShopComponent::handleUsed>( *this );
        const bool bKnownKind = isMarket() || _kind == hashed_string( HubCashShopInternal::kShopKind );
        if ( bKnownKind == false )
            SW_LOG_ERROR_ID( "HubCashShop.UnknownKind", "Cash shop counter '%#' has the unknown kind '%#' (Shop or Market)", getOwnerName().c_str(), _kind.c_str() );
    }

    void HubCashShopComponent::onEndPlay()
    {
        endTryOn();
        _usedSubscription.reset();
        _screen = UIOwnedScreen{};
        Component::onEndPlay();
    }

    void HubCashShopComponent::onTick( float32 deltaSeconds )
    {
        Component::onTick( deltaSeconds );
        if ( _screen.find() == nullptr )
            endTryOn();
    }

    bool HubCashShopComponent::isMarket() const
    {
        return _kind == hashed_string( HubCashShopInternal::kMarketKind );
    }

    bool HubCashShopComponent::openPanel()
    {
        UISubsystem* const            pUI      = game::findSubsystem<UISubsystem>();
        OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
        EconomyClient* const          pEconomy = HubCashShopInternal::findEconomy();
        const bool                    bMissing = pUI == nullptr || pSession == nullptr || pEconomy == nullptr;
        if ( bMissing )
            return false;
        const DataPath& offerCatalog = pSession->getGameSettings()._onlineOfferCatalog;
        if ( offerCatalog.isSet() == false )
            return false;
        _offers = SharedAssetCache<OfferCatalog>::acquire( offerCatalog.get() ).snapshot();
        if ( _offers == nullptr )
            return false;
        _armedOffer.clear();
        _notification.clear();
        requestRefresh( *pEconomy );
        // 화면은 `_screen` 이 쥐고 이 컴포넌트와 함께 닫히므로 this 를 그대로 붙인다.
        const RowPanelScreen::RowSource   source   = SW_DELEGATE_METHOD( RowPanelScreen::RowSource, &HubCashShopComponent::buildRows, this );
        const RowPanelScreen::RowAction   action   = SW_DELEGATE_METHOD( RowPanelScreen::RowAction, &HubCashShopComponent::handleRow, this );
        const RowPanelScreen::RowRevision revision = SW_DELEGATE_METHOD( RowPanelScreen::RowRevision, &HubCashShopComponent::computeRevision, this );
        _screen                                    = UIOwnedScreen{};
        _screen                                    = UIOwnedScreen( *pUI, RowPanelScreen::open( *pUI, _panelDocument.path(), source, action, revision ) );
        return _screen.isHeld();
    }

    void HubCashShopComponent::requestRefresh( EconomyClient& economy ) const
    {
        (void)economy.call<EconomyMethod::GetWallet>( OnlineReplyDelegate<EconomyMethod::GetWallet>{} );
        if ( isMarket() )
        {
            EconomyMarketRequest request;
            request._bMineOnly = _bMineOnly == SW_TRUE ? SW_TRUE : SW_FALSE;
            (void)economy.call<EconomyMethod::BrowseMarket>( request, OnlineReplyDelegate<EconomyMethod::BrowseMarket>{} );
            return;
        }
        (void)economy.call<EconomyMethod::GetHistory>( EconomyHistoryRequest{}, OnlineReplyDelegate<EconomyMethod::GetHistory>{} );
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

    uint64 HubCashShopComponent::computeRevision() const
    {
        const EconomyClient* const pEconomy = HubCashShopInternal::findEconomy();
        const uint64               revision = pEconomy != nullptr ? pEconomy->getRevision() + 1 : 0;
        return revision + _pressCount;
    }

    void HubCashShopComponent::handleUsed( const GameObject& /*user*/ )
    {
        if ( openPanel() == false )
            SW_LOG_WARNING_ID( "HubCashShop.OpenRefused", "Cash shop counter '%#' could not open - no signed-in online session or offer catalog", getOwnerName().c_str() );
    }

    void HubCashShopComponent::addRow( string label, Verb verb, string id )
    {
        _listRow.push_back( PanelRow{ std::move( label ), hashed_string{}, static_cast<int32>( verb ), static_cast<int32>( _listShownID.size() ) } );
        _listShownID.push_back( std::move( id ) );
    }

    void HubCashShopComponent::buildRows( vector<PanelRow>& outListRow )
    {
        _listRow.clear();
        _listShownID.clear();
        const EconomyClient* const pEconomy = HubCashShopInternal::findEconomy();
        if ( pEconomy == nullptr || _offers == nullptr )
        {
            addRow( "Not logged in", Verb::None );
            outListRow = _listRow;
            return;
        }
        StringBuilder<constant::buffer::kMax256> line;
        for ( const LedgerBalance& balance : pEconomy->getBalances() )
        {
            if ( balance._assetID.getKind() != LedgerAssetKind::Currency )
                continue;
            line.clear();
            line.appendFormat( "%#   %#", balance._assetID.getText(), balance._amount );
            addRow( string( line.view() ), Verb::None );
        }
        if ( _notification.empty() == false )
            addRow( _notification, Verb::None );
        else if ( pEconomy->getLastTradeResult().has_value() )
            addRow( string( "Last request: " ).append( getEnumName( *pEconomy->getLastTradeResult() ) ), Verb::None );
        addRow( "Refresh", Verb::Refresh );
        if ( isMarket() )
            buildMarketRows( *pEconomy );
        else
            buildShopRows( *pEconomy );
        outListRow = _listRow;
    }

    void HubCashShopComponent::buildShopRows( const EconomyClient& economy )
    {
        StringBuilder<constant::buffer::kMax256> line;
        // 월 결제 한도 — 금액을 아직 못 받았으면 모른다고 적는다
        static const hashed_string    s_limitRule( "commerce.monthlyPayLimit" );
        ContentRatingSubsystem* const pRating   = ContentRatingSubsystem::find();
        const optional<int32>         limit     = pRating != nullptr ? pRating->readRule( s_limitRule ) : nullopt;
        const optional<int64>&        monthPaid = economy.getMonthPaid();
        if ( limit.has_value() && monthPaid.has_value() )
        {
            line.appendFormat( "Paid this month %# / %# KRW (left %#)", *monthPaid, *limit, MathUtil::max( int64{ *limit } - *monthPaid, int64{ 0 } ) );
            addRow( string( line.view() ), Verb::None );
        }
        else
        {
            addRow( "Paid this month: unknown", Verb::None );
        }
        if ( _bPreviewActive == SW_TRUE )
            addRow( "Stop trying on", Verb::EndTryOn );

        vector<string> listCategory;
        for ( const OfferDef& offer : _offers->getOffers() )
        {
            if ( HubCashShopInternal::isDisplayed( offer ) )
                VectorUtil::addUnique( listCategory, offer._category );
        }
        for ( const string& category : listCategory )
        {
            addRow( category, Verb::None );
            for ( const OfferDef& offer : _offers->getOffers() )
            {
                if ( HubCashShopInternal::isDisplayed( offer ) == false || offer._category != category )
                    continue;
                line.clear();
                line.appendFormat( "%# %#   %# %#", _armedOffer == offer._id ? "Confirm buying" : "Buy", offer._id, offer._listPrice[0]._amount, offer._listPrice[0]._assetID.getText() );
                addRow( string( line.view() ), Verb::Buy, offer._id );
                if ( offer._tryOnItem.empty() == false && findPreviewAppearance() != nullptr )
                    addRow( string( "Try on " ).append( offer._id ), Verb::TryOn, offer._id );
                if ( offer._bGiftable )
                    addRow( string( "Gift " ).append( offer._id ).append( " to the typed name" ), Verb::Gift, offer._id );
            }
        }

        addRow( "Purchase history", Verb::None );
        for ( const EconomyHistoryEntry& entry : economy.getHistory() )
        {
            if ( entry._purchaseKey.empty() )
                continue;
            addRow( string( "Refund " ).append( entry._memo ), Verb::Refund, entry._purchaseKey );
        }
    }

    void HubCashShopComponent::buildMarketRows( const EconomyClient& economy )
    {
        StringBuilder<constant::buffer::kMax256> line;
        addRow( _bMineOnly == SW_TRUE ? "Show all listings" : "Show my listings", Verb::ToggleMine );
        for ( const EconomyListingView& listing : economy.getListings() )
        {
            const bool bMine = listing._bMine == SW_TRUE;
            line.clear();
            line.appendFormat( "%# %# x%#   %# %#", bMine ? "Take back" : "Buy", listing._assetID.getText(), listing._amount, listing._price, listing._currencyID.getText() );
            addRow( string( line.view() ), bMine ? Verb::CancelListing : Verb::BuyListing, listing._listingID );
        }
        for ( const LedgerBalance& balance : economy.getBalances() )
        {
            const string assetID = string( balance._assetID.getText() );
            if ( balance._assetID.getKind() != LedgerAssetKind::Item || balance._amount <= 0 )
                continue;
            line.clear();
            line.appendFormat( "Sell one %# (have %#) at the typed price", assetID, balance._amount );
            addRow( string( line.view() ), Verb::Sell, assetID );
        }
    }

    void HubCashShopComponent::handleRow( int32 row )
    {
        EconomyClient* const pEconomy = HubCashShopInternal::findEconomy();
        if ( pEconomy == nullptr || VectorUtil::isValidIndex( _listRow, row ) == false )
            return;
        const PanelRow& panelRow = _listRow[static_cast<size_t>( row )];
        const Verb      verb     = static_cast<Verb>( panelRow._verb );
        const string    id       = _listShownID[static_cast<size_t>( panelRow._argument )];
        const string    armed    = _armedOffer;
        _armedOffer.clear();
        _notification.clear();
        ++_pressCount;
        switch ( verb )
        {
            case Verb::None:
            {
                break;
            }
            case Verb::Refresh:
            {
                requestRefresh( *pEconomy );
                break;
            }
            case Verb::Buy:
            {
                if ( armed != id )
                {
                    _armedOffer = id; // 한 번 더 누르면 산다
                    break;
                }
                EconomyPurchaseRequest request;
                request._offerID = id;
                HubCashShopInternal::send<EconomyMethod::Purchase>( *pEconomy, request );
                break;
            }
            case Verb::TryOn:
            {
                if ( const OfferDef* const pOffer = _offers->findOffer( id ) )
                    tryOn( *pOffer );
                break;
            }
            case Verb::EndTryOn:
            {
                endTryOn();
                break;
            }
            case Verb::Gift:
            {
                EconomyGiftRequest request;
                request._offerID       = id;
                request._recipientName = getTypedText();
                if ( request._recipientName.empty() )
                    _notification = "Type the name of the account to gift to";
                else
                    HubCashShopInternal::send<EconomyMethod::GiftPurchase>( *pEconomy, request );
                break;
            }
            case Verb::Refund:
            {
                EconomyRefundRequest request;
                request._purchaseKey = id;
                HubCashShopInternal::send<EconomyMethod::RefundPurchase>( *pEconomy, request );
                break;
            }
            case Verb::ToggleMine:
            {
                _bMineOnly = _bMineOnly == SW_TRUE ? SW_FALSE : SW_TRUE;
                requestRefresh( *pEconomy );
                break;
            }
            case Verb::Sell:
            {
                const string text   = getTypedText();
                int64        price  = 0;
                const bool   bPrice = StringUtil::parseInt64( text, price ) && price > 0;
                if ( bPrice == false )
                {
                    _notification = "Type a price";
                    break;
                }
                EconomySellRequest request;
                request._assetID = LedgerAssetID::parseOrEmpty( id );
                request._price   = price;
                HubCashShopInternal::send<EconomyMethod::SellOnMarket>( *pEconomy, request );
                break;
            }
            case Verb::BuyListing:
            {
                EconomyListingRequest request;
                request._listingID = id;
                HubCashShopInternal::send<EconomyMethod::BuyFromMarket>( *pEconomy, request );
                break;
            }
            case Verb::CancelListing:
            {
                EconomyListingRequest request;
                request._listingID = id;
                HubCashShopInternal::send<EconomyMethod::CancelListing>( *pEconomy, request );
                break;
            }
        }
    }

    CharacterAppearanceComponent* HubCashShopComponent::findPreviewAppearance() const
    {
        GameObjectManager* const pManager = findMutableManager();
        GameObject* const        pObject  = pManager != nullptr ? pManager->findGameObjectByName( hashed_string( _previewObject.c_str() ) ) : nullptr;
        return pObject != nullptr ? pObject->getComponent<CharacterAppearanceComponent>() : nullptr;
    }

    void HubCashShopComponent::tryOn( const OfferDef& offer )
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

    void HubCashShopComponent::endTryOn()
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
