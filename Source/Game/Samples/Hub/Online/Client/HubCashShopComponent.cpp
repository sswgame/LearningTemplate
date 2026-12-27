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
#include "Game/Samples/Hub/Online/Client/HubCashShopReplyState.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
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
                    state->recordTrade( OnlineError::getName( result._errorCode ) );
                else
                    state->recordTrade( getEnumName( result._reply._result ) );
            }

            /**
             * @brief 읽기 요청(지갑 · 내역 · 거래소 목록)을 보냅니다. 받은 값은 경제 클라이언트의 훅이 캐시에 넣고, 거절이면 까닭을 남겨 화면이 보입니다.
             * @details 답을 받지 않고 보내면 거절(빈도 제한 · 서버 내려감)이 사라져 낡은 잔액 · 목록이 까닭 없이 그대로 보인다.
             */
            template <typename TMethod>
            static void sendRead( EconomyClient& economy, const typename TMethod::Request& request, const weak_ptr<HubCashShopReplyState>& weakState )
            {
                const auto onReply = [weakState]( const OnlineResult<typename TMethod::Reply>& result )
                {
                    const shared_ptr<HubCashShopReplyState> state = weakState.lock();
                    if ( state != nullptr && result._errorCode != OnlineError::kOk )
                        state->recordRefreshRefusal( OnlineError::getName( result._errorCode ) );
                };
                (void)economy.call<TMethod>( request, SW_DELEGATE_LAMBDA( OnlineReplyDelegate<TMethod>, onReply ) );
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
                        sendRead<EconomyMethod::GetWallet>( *pEconomy, OnlineNoBody{}, weak );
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
        const bool bKnownKind = isMarket() || _kind == hashed_string( HubCashShopComponentInternal::kShopKind );
        if ( bKnownKind == false )
            SW_LOG_ERROR_ID( "HubCashShop.UnknownKind", "Cash shop counter '%#' has the unknown kind '%#' (Shop or Market)", getOwnerName().c_str(), _kind.c_str() );
    }

    void HubCashShopComponent::onEndPlay()
    {
        endPreview();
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
        { shop.endPreview(); } );
    }

    bool HubCashShopComponent::isMarket() const
    {
        return _kind == hashed_string( HubCashShopComponentInternal::kMarketKind );
    }

    string HubCashShopComponent::getLastReply() const
    {
        return _replyState->_tradeResult;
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
        _armedVerb = hashed_string{};
        _notification.clear();
        _replyState->_tradeResult.clear();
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
        _replyState->beginRefresh();
        HubCashShopComponentInternal::sendRead<EconomyMethod::GetWallet>( economy, OnlineNoBody{}, _replyState );
        if ( isMarket() )
        {
            EconomyMarketRequest request;
            request._bMineOnly = _bMineOnly == SW_TRUE ? SW_TRUE : SW_FALSE;
            HubCashShopComponentInternal::sendRead<EconomyMethod::BrowseMarket>( economy, request, _replyState );
            return;
        }
        HubCashShopComponentInternal::sendRead<EconomyMethod::GetHistory>( economy, EconomyHistoryRequest{}, _replyState );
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
        _listRow.push_back( PanelRow{ std::move( label ), hashed_string{}, pCommand != nullptr ? hashed_string( pCommand ) : hashed_string{}, static_cast<int32>( _listShownID.size() ) } );
        _listShownID.push_back( std::move( id ) );
    }

    string HubCashShopComponent::findShownID( int32 argument ) const
    {
        return VectorUtil::isValidIndex( _listShownID, argument ) ? _listShownID[static_cast<size_t>( argument )] : string{};
    }

    bool HubCashShopComponent::confirmArmed( const utf8* pCommand, const string& id )
    {
        const hashed_string verb( pCommand );
        if ( _armedVerb == verb && _armedOffer == id )
            return true;
        _armedVerb  = verb;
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
            if ( balance._assetID.getKind() != LedgerAssetKind::Currency )
                continue;
            line.clear();
            line.appendFormat( "%#   %#", balance._assetID.getText(), balance._amount ); // 자산 id 와 수라 문구가 아니다
            addRow( string( line.view() ) );
        }
        if ( _notification.empty() == false )
            addRow( _notification );
        else if ( _replyState->getShownResult().empty() == false )
            addRow( SW_LOCKEYFORMAT( "HubShop", "LastRequest", TextArgumentList().addText( "result", _replyState->getShownResult() ) ) );
        addRow( SW_LOCKEY( "HubShop", "Refresh" ), "refresh" );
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
            addRow( SW_LOCKEYFORMAT( "HubShop", "MonthPaid", TextArgumentList().addInteger( "paid", *monthPaid ).addInteger( "limit", *limit ).addInteger( "left", left ) ) );
        }
        else
        {
            addRow( SW_LOCKEY( "HubShop", "MonthPaidUnknown" ) );
        }
        addRow( SW_LOCKEY( "HubShop", "ClaimMail" ), "claimMail" );
        if ( _bPreviewActive == SW_TRUE )
            addRow( SW_LOCKEY( "HubShop", "StopTryOn" ), "endTryOn" );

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
                const bool bBuyArmed  = _armedVerb == hashed_string( "buy" ) && _armedOffer == offer._id;
                const bool bGiftArmed = _armedVerb == hashed_string( "gift" ) && _armedOffer == offer._id;
                addRow( bBuyArmed ? SW_LOCKEYFORMAT( "HubShop", "ConfirmBuy", arguments ) : SW_LOCKEYFORMAT( "HubShop", "Buy", arguments ), "buy", offer._id );
                const bool bUsesKnown = offer._limitPerAccount > 0 && monthPaid.has_value(); // 지갑을 받기 전에는 산 수를 모른다
                if ( bUsesKnown )
                {
                    const EconomyPurchaseUse* const pUse = VectorUtil::findBy<&EconomyPurchaseUse::_offerID>( economy.getPurchaseUses(), offer._id );
                    const int64                     left = MathUtil::max( int64{ offer._limitPerAccount } - ( pUse != nullptr ? pUse->_count : 0 ), int64{ 0 } );
                    addRow( SW_LOCKEYFORMAT( "HubShop", "LimitLeft", TextArgumentList().addInteger( "left", left ).addInteger( "limit", offer._limitPerAccount ) ) );
                }
                if ( offer._tryOnItem.empty() == false && findPreviewAppearance() != nullptr )
                    addRow( SW_LOCKEYFORMAT( "HubShop", "TryOn", arguments ), "tryOn", offer._id );
                if ( offer._bGiftable )
                    addRow( bGiftArmed ? SW_LOCKEYFORMAT( "HubShop", "ConfirmGift", arguments ) : SW_LOCKEYFORMAT( "HubShop", "Gift", arguments ), "gift", offer._id );
            }
        }

        addRow( SW_LOCKEY( "HubShop", "History" ) );
        for ( const EconomyHistoryEntry& entry : economy.getHistory() )
        {
            if ( entry._purchaseKey.empty() )
                continue;
            addRow( SW_LOCKEYFORMAT( "HubShop", "Refund", TextArgumentList().addText( "item", entry._memo ) ), "refund", entry._purchaseKey );
        }
    }

    void HubCashShopComponent::populateMarketRows( const EconomyClient& economy )
    {
        addRow( _bMineOnly == SW_TRUE ? SW_LOCKEY( "HubShop", "ShowAll" ) : SW_LOCKEY( "HubShop", "ShowMine" ), "toggleMine" );
        for ( const EconomyListingView& listing : economy.getListings() )
        {
            const bool       bMine = listing._bMine == SW_TRUE;
            TextArgumentList arguments;
            arguments.addText( "item", listing._assetID.getText() ).addInteger( "amount", listing._amount ).addInteger( "price", listing._price ).addText( "currency", listing._currencyID.getText() );
            addRow( bMine ? SW_LOCKEYFORMAT( "HubShop", "TakeBack", arguments ) : SW_LOCKEYFORMAT( "HubShop", "BuyListing", arguments ), bMine ? "cancelListing" : "buyListing",
                    listing._listingID );
        }
        for ( const LedgerBalance& balance : economy.getBalances() )
        {
            if ( balance._assetID.getKind() != LedgerAssetKind::Item || balance._amount <= 0 )
                continue;
            const string assetID = string( balance._assetID.getText() );
            addRow( SW_LOCKEYFORMAT( "HubShop", "Sell", TextArgumentList().addText( "item", assetID ).addInteger( "amount", balance._amount ) ), "sell", assetID );
        }
    }

    void HubCashShopComponent::handleRow( int32 row )
    {
        if ( VectorUtil::isValidIndex( _listRow, row ) == false )
            return;
        const PanelRow pressed = _listRow[static_cast<size_t>( row )]; // 사본 — 명령이 줄을 다시 만들 수 있다
        // 값을 치르는 줄(구매 · 선물)은 두 번 눌러야 낸다. 이번 누름이 확인 대기를 새로 걸지 않았으면 푼다(다른 줄을 누르면 풀린다).
        const hashed_string armedVerb  = _armedVerb;
        const string        armedOffer = _armedOffer;
        _notification.clear();
        ++_pressCount;
        if ( pressed._command.empty() == false )
            (void)RowPanelScreen::runCommand( *this, pressed._command, pressed._id, pressed._argument ); // 로그인한 세션 · 대상이 없으면 명령이 거절한다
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
        if ( confirmArmed( "buy", offerID ) == false )
            return true; // 한 번 더 누르면 낸다
        EconomyPurchaseRequest request;
        request._offerID = offerID;
        HubCashShopComponentInternal::send<EconomyMethod::Purchase>( *pEconomy, request, _replyState );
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
        if ( confirmArmed( "gift", request._offerID ) == false )
            return true; // 한 번 더 누르면 낸다
        HubCashShopComponentInternal::send<EconomyMethod::GiftPurchase>( *pEconomy, request, _replyState );
        return true;
    }

    bool HubCashShopComponent::refund( const hashed_string& /*id*/, int32 argument )
    {
        EconomyClient* const pEconomy = HubCashShopComponentInternal::findEconomy();
        if ( pEconomy == nullptr )
            return false;
        EconomyRefundRequest request;
        request._purchaseKey = findShownID( argument );
        HubCashShopComponentInternal::send<EconomyMethod::RefundPurchase>( *pEconomy, request, _replyState );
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
        HubCashShopComponentInternal::send<EconomyMethod::SellOnMarket>( *pEconomy, request, _replyState );
        return true;
    }

    bool HubCashShopComponent::buyListing( const hashed_string& /*id*/, int32 argument )
    {
        EconomyClient* const pEconomy = HubCashShopComponentInternal::findEconomy();
        if ( pEconomy == nullptr )
            return false;
        EconomyListingRequest request;
        request._listingID = findShownID( argument );
        HubCashShopComponentInternal::send<EconomyMethod::BuyFromMarket>( *pEconomy, request, _replyState );
        return true;
    }

    bool HubCashShopComponent::cancelListing( const hashed_string& /*id*/, int32 argument )
    {
        EconomyClient* const pEconomy = HubCashShopComponentInternal::findEconomy();
        if ( pEconomy == nullptr )
            return false;
        EconomyListingRequest request;
        request._listingID = findShownID( argument );
        HubCashShopComponentInternal::send<EconomyMethod::CancelListing>( *pEconomy, request, _replyState );
        return true;
    }

    bool HubCashShopComponent::claimMail( const hashed_string& /*id*/, int32 /*argument*/ )
    {
        // 선물은 우편으로 온다. 받은 재화 · 물건은 서버의 잔액 알림이 지갑에 반영한다
        OnlineSessionSubsystem* const pSession = HubCashShopComponentInternal::findSignedSession();
        MailboxClient* const          pMailbox = pSession != nullptr ? pSession->find<MailboxClient>() : nullptr;
        if ( pMailbox == nullptr )
            return false;
        const weak_ptr<HubCashShopReplyState> weak    = _replyState;
        const auto                            onReply = [weak]( const OnlineResult<MailboxMethod::ClaimAll::Reply>& result )
        { HubCashShopComponentInternal::recordReply( weak, result ); };
        (void)pMailbox->call<MailboxMethod::ClaimAll>( SW_DELEGATE_LAMBDA( OnlineReplyDelegate<MailboxMethod::ClaimAll>, onReply ) );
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
