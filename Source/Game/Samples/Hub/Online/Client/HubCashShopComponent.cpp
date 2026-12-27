#include "pch.h"

#include "Game/Samples/Hub/Online/Client/HubCashShopComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountClient.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyClient.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/OfferCatalog.h"
#include "Game/Framework/Kits/Feature/Online/Mailbox/Runtime/MailboxClient.h"
#include "Game/Framework/Runtime/Base/ContentRule/ContentRatingSubsystem.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Framework/Runtime/Online/Service/OnlineSessionSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    /** @brief 거래 요청의 답이 남기는 상태입니다. 컴포넌트가 먼저 사라지면 답의 약한 참조가 끊깁니다. */
    struct HubCashShopReplyState
    {
        string _resultName{};    ///< 마지막 거래 요청의 결과 이름(`Ok` · 업무 결과 · 공통 오류). 비면 아직 없다
        uint32 _replyCount{ 0 }; ///< 답마다 올라 화면이 줄을 다시 만든다
    };

    namespace
    {
        struct HubCashShopComponentInternal
        {
            static constexpr const utf8* kShopKind   = "Shop";
            static constexpr const utf8* kMarketKind = "Market";

            /** @brief 로그인한 세션입니다. 없으면 nullptr 입니다. */
            static OnlineSessionSubsystem* findSignedSession()
            {
                OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
                const AccountClient* const    pAccount = pSession != nullptr ? pSession->find<AccountClient>() : nullptr;
                const bool                    bSigned  = pAccount != nullptr && pAccount->isLoggedIn();
                return bSigned ? pSession : nullptr;
            }

            static EconomyClient* findEconomy()
            {
                OnlineSessionSubsystem* const pSession = findSignedSession();
                return pSession != nullptr ? pSession->find<EconomyClient>() : nullptr;
            }

            template <typename TReply>
            static void recordReply( const weak_ptr<HubCashShopReplyState>& weakState, const OnlineResult<TReply>& result )
            {
                const shared_ptr<HubCashShopReplyState> state = weakState.lock();
                if ( state == nullptr )
                    return;
                if ( result._errorCode != OnlineError::kOk )
                    state->_resultName = OnlineError::getName( result._errorCode );
                else
                    state->_resultName = getEnumName( result._reply._result );
                ++state->_replyCount;
            }

            /**
             * @brief 잔액 · 소유는 경제 클라이언트의 훅이 캐시에 넣는다. 거절 답은 훅에 오지 않아 결과 이름은 여기서 남긴다.
             * @details 성공하면 지갑을 다시 받는다 — 상품마다 산 수와 월 결제 금액은 지갑 응답만 싣는다. 답은 @p economy 가 부르므로 그 안에서 살아 있다.
             */
            template <typename TMethod>
            static void send( EconomyClient& economy, const typename TMethod::Request& request, const shared_ptr<HubCashShopReplyState>& replyState )
            {
                const weak_ptr<HubCashShopReplyState> weak     = replyState;
                EconomyClient* const                  pEconomy = &economy;
                const auto                            onReply  = [weak, pEconomy]( const OnlineResult<typename TMethod::Reply>& result )
                {
                    recordReply( weak, result );
                    if ( result.isOk() )
                        (void)pEconomy->call<EconomyMethod::GetWallet>( OnlineReplyDelegate<EconomyMethod::GetWallet>{} );
                };
                (void)economy.call<TMethod>( request, SW_DELEGATE_LAMBDA( OnlineReplyDelegate<TMethod>, onReply ), NetIdempotencyKey{} );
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
        , _replyState{ make_shared<HubCashShopReplyState>() }
        , _baseline{}
        , _armedOffer{}
        , _notification{}
        , _usedSubscription{}
        , _pressCount{ 0 }
        , _armedVerb{ Command::None }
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
        const bool bKnownKind = isMarket() || _kind == hashed_string( HubCashShopComponentInternal::kShopKind );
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

    void HubCashShopComponent::onTick( TickContext& context )
    {
        if ( _screen.find() != nullptr )
            return;
        // 마네킹은 남의 오브젝트라 틱 뒤에 되돌린다
        context.deferPostTickOnComponent( *this, []( HubCashShopComponent& shop, GameObjectManager& )
        { shop.endTryOn(); } );
    }

    bool HubCashShopComponent::isMarket() const
    {
        return _kind == hashed_string( HubCashShopComponentInternal::kMarketKind );
    }

    string HubCashShopComponent::getLastReply() const
    {
        return _replyState->_resultName;
    }

    bool HubCashShopComponent::openPanel()
    {
        UISubsystem* const            pUI      = game::findSubsystem<UISubsystem>();
        OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
        EconomyClient* const          pEconomy = HubCashShopComponentInternal::findEconomy();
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
        _armedVerb = Command::None;
        _notification.clear();
        _replyState->_resultName.clear();
        requestRefresh( *pEconomy );
        // 화면은 `_screen` 이 쥐고 이 컴포넌트와 함께 닫히므로 this 를 그대로 붙인다.
        const RowPanelScreen::FillRowsDelegate    source   = SW_DELEGATE_METHOD( RowPanelScreen::FillRowsDelegate, &HubCashShopComponent::populateRows, this );
        const RowPanelScreen::RowClickedDelegate  action   = SW_DELEGATE_METHOD( RowPanelScreen::RowClickedDelegate, &HubCashShopComponent::handleRow, this );
        const RowPanelScreen::RowRevisionDelegate revision = SW_DELEGATE_METHOD( RowPanelScreen::RowRevisionDelegate, &HubCashShopComponent::computeRevision, this );
        _screen                                            = UIOwnedScreen{};
        _screen                                            = UIOwnedScreen( *pUI, RowPanelScreen::open( *pUI, _panelDocument.path(), source, action, revision ) );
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
        const optional<Command> verb = tryParseEnum<Command>( action.c_str() );
        if ( verb.has_value() == false || *verb == Command::None )
            return false;
        vector<PanelRow> listRow;
        populateRows( listRow );
        const optional<int32> row = RowPanelScreen::findNthRow( listRow, static_cast<int32>( *verb ), nth );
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

    void HubCashShopComponent::addRow( string label, Command verb, string id )
    {
        _listRow.push_back( PanelRow{ std::move( label ), hashed_string{}, static_cast<int32>( verb ), static_cast<int32>( _listShownID.size() ) } );
        _listShownID.push_back( std::move( id ) );
    }

    void HubCashShopComponent::populateRows( vector<PanelRow>& outListRow )
    {
        _listRow.clear();
        _listShownID.clear();
        const EconomyClient* const pEconomy = HubCashShopComponentInternal::findEconomy();
        if ( pEconomy == nullptr || _offers == nullptr )
        {
            addRow( SW_LOCKEY( "HubShop", "NotLoggedIn" ), Command::None );
            outListRow = _listRow;
            return;
        }
        StringBuilder<constant::buffer::kMax256> line;
        for ( const LedgerBalance& balance : pEconomy->getBalances() )
        {
            if ( balance._assetID.getKind() != LedgerAssetKind::Currency )
                continue;
            line.clear();
            line.appendFormat( "%#   %#", balance._assetID.getText(), balance._amount ); // 자산 id 와 수라 문구가 아니다
            addRow( string( line.view() ), Command::None );
        }
        if ( _notification.empty() == false )
            addRow( _notification, Command::None );
        else if ( _replyState->_resultName.empty() == false )
            addRow( SW_LOCKEYFORMAT( "HubShop", "LastRequest", TextArgumentList().addText( "result", _replyState->_resultName ) ), Command::None );
        addRow( SW_LOCKEY( "HubShop", "Refresh" ), Command::Refresh );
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
        ContentRatingSubsystem* const pRating   = game::findSubsystem<ContentRatingSubsystem>();
        const optional<int32>         limit     = pRating != nullptr ? pRating->readRule( s_limitRule ) : nullopt;
        const optional<int64>&        monthPaid = economy.getMonthPaid();
        if ( limit.has_value() && monthPaid.has_value() )
        {
            const int64 left = MathUtil::max( int64{ *limit } - *monthPaid, int64{ 0 } );
            addRow( SW_LOCKEYFORMAT( "HubShop", "MonthPaid", TextArgumentList().addInteger( "paid", *monthPaid ).addInteger( "limit", *limit ).addInteger( "left", left ) ), Command::None );
        }
        else
        {
            addRow( SW_LOCKEY( "HubShop", "MonthPaidUnknown" ), Command::None );
        }
        addRow( SW_LOCKEY( "HubShop", "ClaimMail" ), Command::ClaimMail );
        if ( _bPreviewActive == SW_TRUE )
            addRow( SW_LOCKEY( "HubShop", "StopTryOn" ), Command::EndTryOn );

        vector<string> listCategory;
        for ( const OfferDef& offer : _offers->getOffers() )
        {
            if ( HubCashShopComponentInternal::isDisplayed( offer ) )
                VectorUtil::addUnique( listCategory, offer._category );
        }
        for ( const string& category : listCategory )
        {
            addRow( category, Command::None );
            for ( const OfferDef& offer : _offers->getOffers() )
            {
                if ( HubCashShopComponentInternal::isDisplayed( offer ) == false || offer._category != category )
                    continue;
                TextArgumentList arguments;
                arguments.addText( "item", offer._id ).addInteger( "price", offer._listPrice[0]._amount ).addText( "currency", offer._listPrice[0]._assetID.getText() );
                const bool bBuyArmed  = _armedVerb == Command::Buy && _armedOffer == offer._id;
                const bool bGiftArmed = _armedVerb == Command::Gift && _armedOffer == offer._id;
                addRow( bBuyArmed ? SW_LOCKEYFORMAT( "HubShop", "ConfirmBuy", arguments ) : SW_LOCKEYFORMAT( "HubShop", "Buy", arguments ), Command::Buy, offer._id );
                const bool bUsesKnown = offer._limitPerAccount > 0 && monthPaid.has_value(); // 지갑을 받기 전에는 산 수를 모른다
                if ( bUsesKnown )
                {
                    const EconomyPurchaseUse* const pUse = VectorUtil::findBy<&EconomyPurchaseUse::_offerID>( economy.getPurchaseUses(), offer._id );
                    const int64                     left = MathUtil::max( int64{ offer._limitPerAccount } - ( pUse != nullptr ? pUse->_count : 0 ), int64{ 0 } );
                    addRow( SW_LOCKEYFORMAT( "HubShop", "LimitLeft", TextArgumentList().addInteger( "left", left ).addInteger( "limit", offer._limitPerAccount ) ), Command::None );
                }
                if ( offer._tryOnItem.empty() == false && findPreviewAppearance() != nullptr )
                    addRow( SW_LOCKEYFORMAT( "HubShop", "TryOn", arguments ), Command::TryOn, offer._id );
                if ( offer._bGiftable )
                    addRow( bGiftArmed ? SW_LOCKEYFORMAT( "HubShop", "ConfirmGift", arguments ) : SW_LOCKEYFORMAT( "HubShop", "Gift", arguments ), Command::Gift, offer._id );
            }
        }

        addRow( SW_LOCKEY( "HubShop", "History" ), Command::None );
        for ( const EconomyHistoryEntry& entry : economy.getHistory() )
        {
            if ( entry._purchaseKey.empty() )
                continue;
            addRow( SW_LOCKEYFORMAT( "HubShop", "Refund", TextArgumentList().addText( "item", entry._memo ) ), Command::Refund, entry._purchaseKey );
        }
    }

    void HubCashShopComponent::populateMarketRows( const EconomyClient& economy )
    {
        addRow( _bMineOnly == SW_TRUE ? SW_LOCKEY( "HubShop", "ShowAll" ) : SW_LOCKEY( "HubShop", "ShowMine" ), Command::ToggleMine );
        for ( const EconomyListingView& listing : economy.getListings() )
        {
            const bool       bMine = listing._bMine == SW_TRUE;
            TextArgumentList arguments;
            arguments.addText( "item", listing._assetID.getText() ).addInteger( "amount", listing._amount ).addInteger( "price", listing._price ).addText( "currency", listing._currencyID.getText() );
            addRow( bMine ? SW_LOCKEYFORMAT( "HubShop", "TakeBack", arguments ) : SW_LOCKEYFORMAT( "HubShop", "BuyListing", arguments ), bMine ? Command::CancelListing : Command::BuyListing,
                    listing._listingID );
        }
        for ( const LedgerBalance& balance : economy.getBalances() )
        {
            if ( balance._assetID.getKind() != LedgerAssetKind::Item || balance._amount <= 0 )
                continue;
            const string assetID = string( balance._assetID.getText() );
            addRow( SW_LOCKEYFORMAT( "HubShop", "Sell", TextArgumentList().addText( "item", assetID ).addInteger( "amount", balance._amount ) ), Command::Sell, assetID );
        }
    }

    void HubCashShopComponent::handleRow( int32 row )
    {
        OnlineSessionSubsystem* const pSession = HubCashShopComponentInternal::findSignedSession();
        EconomyClient* const          pEconomy = HubCashShopComponentInternal::findEconomy();
        const bool                    bUsable  = pSession != nullptr && pEconomy != nullptr;
        if ( bUsable == false || VectorUtil::isValidIndex( _listRow, row ) == false )
            return;
        const PanelRow& panelRow   = _listRow[static_cast<size_t>( row )];
        const Command   verb       = static_cast<Command>( panelRow._command );
        const string    id         = _listShownID[static_cast<size_t>( panelRow._argument )];
        const bool      bConfirmed = _armedVerb == verb && _armedOffer == id; // 값을 치르는 줄(구매 · 선물)은 두 번 눌러야 낸다
        _armedOffer.clear();
        _armedVerb = Command::None;
        _notification.clear();
        ++_pressCount;
        switch ( verb )
        {
            case Command::None:
            {
                break;
            }
            case Command::Refresh:
            {
                requestRefresh( *pEconomy );
                break;
            }
            case Command::Buy:
            {
                if ( bConfirmed == false )
                {
                    _armedOffer = id;
                    _armedVerb  = verb;
                    break;
                }
                EconomyPurchaseRequest request;
                request._offerID = id;
                HubCashShopComponentInternal::send<EconomyMethod::Purchase>( *pEconomy, request, _replyState );
                break;
            }
            case Command::TryOn:
            {
                if ( const OfferDef* const pOffer = _offers->findOffer( id ) )
                    tryOn( *pOffer );
                break;
            }
            case Command::EndTryOn:
            {
                endTryOn();
                break;
            }
            case Command::Gift:
            {
                EconomyGiftRequest request;
                request._offerID       = id;
                request._recipientName = getTypedText();
                if ( request._recipientName.empty() )
                {
                    _notification = SW_LOCKEY( "HubShop", "NeedName" );
                }
                else if ( bConfirmed == false )
                {
                    _armedOffer = id;
                    _armedVerb  = verb;
                }
                else
                {
                    HubCashShopComponentInternal::send<EconomyMethod::GiftPurchase>( *pEconomy, request, _replyState );
                }
                break;
            }
            case Command::Refund:
            {
                EconomyRefundRequest request;
                request._purchaseKey = id;
                HubCashShopComponentInternal::send<EconomyMethod::RefundPurchase>( *pEconomy, request, _replyState );
                break;
            }
            case Command::ToggleMine:
            {
                _bMineOnly = _bMineOnly == SW_TRUE ? SW_FALSE : SW_TRUE;
                requestRefresh( *pEconomy );
                break;
            }
            case Command::Sell:
            {
                const string text   = getTypedText();
                int64        price  = 0;
                const bool   bPrice = StringUtil::parseInt64( text, price ) && price > 0;
                if ( bPrice == false )
                {
                    _notification = SW_LOCKEY( "HubShop", "NeedPrice" );
                    break;
                }
                EconomySellRequest request;
                request._assetID = LedgerAssetID::parseOrEmpty( id );
                request._amount  = 1; // 줄 하나가 한 개를 판다
                request._price   = price;
                HubCashShopComponentInternal::send<EconomyMethod::SellOnMarket>( *pEconomy, request, _replyState );
                break;
            }
            case Command::BuyListing:
            {
                EconomyListingRequest request;
                request._listingID = id;
                HubCashShopComponentInternal::send<EconomyMethod::BuyFromMarket>( *pEconomy, request, _replyState );
                break;
            }
            case Command::CancelListing:
            {
                EconomyListingRequest request;
                request._listingID = id;
                HubCashShopComponentInternal::send<EconomyMethod::CancelListing>( *pEconomy, request, _replyState );
                break;
            }
            case Command::ClaimMail:
            {
                // 선물은 우편으로 온다. 받은 재화 · 물건은 서버의 잔액 알림이 지갑에 반영한다
                if ( MailboxClient* const pMailbox = pSession->find<MailboxClient>() )
                    (void)pMailbox->call<MailboxMethod::ClaimAll>( OnlineReplyDelegate<MailboxMethod::ClaimAll>{} );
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
