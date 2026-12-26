#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyShopPurchaseProvider.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Container/EnumArray.h"
#include "Core/Log/Logger.h"
#include "Core/String/formatString.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyClient.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/OfferCatalog.h"
#include "Game/Framework/Runtime/Base/ContentRule/ContentRatingSubsystem.h"

namespace sw
{
    /** @brief 공급자와 답 사이에 나누는 상태입니다. 공급자가 먼저 사라지면 답의 약한 참조가 끊긴다. */
    struct EconomyShopPurchaseProvider::PurchaseState
    {
        EconomyClient*        _pClient{ nullptr };
        const OfferCatalog*   _pOffers{ nullptr };
        ShopPurchaseDelegate  _onFinished{};
        string                _offerID{};
        vector<LedgerBalance> _listBefore{}; ///< 보내기 전 사본의 잔액(상품의 자산마다)
        int64                 _total{ 0 };
        int32                 _count{ 0 };
        uint32                _finishedCount{ 0 };
        uint8                 _bPending{ SW_FALSE };
    };

    namespace
    {
        struct EconomyShopPurchaseProviderInternal
        {
            /** @brief @p amount × @p count 가 원장 범위 안이면 @p outProduct 에 씁니다. */
            static bool multiplyInRange( int64 amount, int32 count, int64& outProduct )
            {
                const bool bValidInput = amount >= 0 && count >= 1;
                if ( bValidInput == false || amount > LedgerConstant::kMaxAmount / static_cast<int64>( count ) )
                    return false;
                outProduct = amount * static_cast<int64>( count );
                return true;
            }

            /** @brief 상품이 움직이는 자산(값 화폐 · 지급 자산, 확률 상품이면 뽑힌 항목 @p pDrop)과 그 기대 변화(값은 음수)입니다. */
            static bool collectExpectedChanges( const OfferDef& def, int32 count, const OfferDrop* pDrop, vector<LedgerBalance>& outListChange )
            {
                outListChange.clear();
                for ( const LedgerAssetAmount& price : def._listPrice )
                {
                    int64 total = 0;
                    if ( multiplyInRange( price._amount, count, total ) == false )
                        return false;
                    outListChange.push_back( LedgerBalance{ price._assetID, -total, 0 } );
                }
                for ( const LedgerAssetAmount& grant : def._listGrant )
                {
                    if ( addGain( grant._assetID, grant._amount, count, outListChange ) == false )
                        return false;
                }
                return pDrop == nullptr || addGain( pDrop->_assetID, pDrop->_amount, count, outListChange );
            }

            static bool addGain( const LedgerAssetID& assetID, int64 amount, int32 count, vector<LedgerBalance>& inoutListChange )
            {
                int64 total = 0;
                if ( multiplyInRange( amount, count, total ) == false )
                    return false;
                LedgerBalance* pSame = VectorUtil::findBy<&LedgerBalance::_assetID>( inoutListChange, assetID );
                if ( pSame != nullptr )
                    pSame->_amount += total; // 같은 자산을 내고 받는 상품(교환)은 순변화를 본다
                else
                    inoutListChange.push_back( LedgerBalance{ assetID, total, 0 } );
                return true;
            }

            /** @brief 성공 답의 잔액이 @p listChange 와 맞으면 true 입니다. */
            static bool matchesReply( const OfferDef& def, const vector<LedgerBalance>& listChange, const vector<LedgerBalance>& listBefore, const EconomyPurchaseReply& reply )
            {
                for ( const LedgerBalance& after : reply._listBalance )
                {
                    if ( after._assetID.getKind() == LedgerAssetKind::ItemInstance )
                    {
                        // 장비는 지급이 개체(`item.<정의>-<id>`, 양 1)로 온다 — 상품이 그 정의를 주는지만 보고 수는 아래에서 센다
                        const LedgerAssetID        definition = after._assetID.getDefinitionID();
                        const LedgerBalance* const pGrant     = VectorUtil::findBy<&LedgerBalance::_assetID>( listChange, definition );
                        const bool                 bIssued    = pGrant != nullptr && pGrant->_amount > 0 && after._amount == 1;
                        if ( bIssued == false )
                            return false;
                        const int64 issuedCount = ContainerUtil::countIf( reply._listBalance, [&definition]( const LedgerBalance& issued )
                        { return issued._assetID.getKind() == LedgerAssetKind::ItemInstance && issued._assetID.getDefinitionID() == definition; } );
                        if ( reply._bReplayed != SW_TRUE && issuedCount != pGrant->_amount )
                            return false;
                        continue;
                    }
                    const LedgerBalance* pChange  = VectorUtil::findBy<&LedgerBalance::_assetID>( listChange, after._assetID );
                    const bool           bInRange = -LedgerConstant::kMaxAmount <= after._amount && after._amount <= LedgerConstant::kMaxAmount;
                    if ( pChange == nullptr || bInRange == false )
                        return false; // 이 상품과 무관한 자산 · 범위 밖 잔액
                    if ( reply._bReplayed == SW_TRUE )
                        continue; // 같은 키의 지난 답 — 그 사이 다른 변화가 있어 차이로 대조할 수 없다
                    const LedgerBalance* pBefore = VectorUtil::findBy<&LedgerBalance::_assetID>( listBefore, after._assetID );
                    if ( pBefore == nullptr || after._amount - pBefore->_amount != pChange->_amount )
                        return false; // 값 · 수량만큼 움직이지 않았다
                }
                // 값 화폐가 답에 없으면 서버가 돈을 받았는지 모른다 — 대조할 수 없다.
                return def._listPrice.empty() == false && VectorUtil::containsBy<&LedgerBalance::_assetID>( reply._listBalance, def._listPrice[0]._assetID );
            }

            /** @brief 서버에 보내지 않고 @p status 로 바로 답합니다(중복 누름 · 검사 실패). */
            static void reject( ShopPurchaseReceipt& inoutRefused, ShopPurchaseStatus status, const ShopPurchaseDelegate& onFinished )
            {
                inoutRefused._status = status;
                if ( onFinished.isBound() )
                    onFinished( inoutRefused );
            }

            static ShopPurchaseStatus toStatus( EconomyResult result )
            {
                // 줄 순서는 `EconomyResult` 열거자 순서다. 열거자를 더하면 항목 수가 어긋나 컴파일이 멈춘다.
                static constexpr auto kArrStatus = EnumArray<EconomyResult, ShopPurchaseStatus>::makeKeyed( {
                    {               EconomyResult::Ok,    ShopPurchaseStatus::Succeeded},
                    {     EconomyResult::UnknownOffer,     ShopPurchaseStatus::Rejected},
                    {        EconomyResult::NotOnSale,     ShopPurchaseStatus::Rejected},
                    {   EconomyResult::NotPurchasable,     ShopPurchaseStatus::Rejected},
                    {     EconomyResult::LimitReached, ShopPurchaseStatus::LimitReached},
                    {   EconomyResult::UnknownProduct,     ShopPurchaseStatus::Rejected},
                    {   EconomyResult::ReceiptInvalid,     ShopPurchaseStatus::Rejected},
                    {  EconomyResult::ReceiptRefunded,     ShopPurchaseStatus::Rejected},
                    {   EconomyResult::ReceiptPending,     ShopPurchaseStatus::Rejected},
                    {  EconomyResult::AlreadyRedeemed,     ShopPurchaseStatus::Rejected},
                    {  EconomyResult::AlreadyRefunded,     ShopPurchaseStatus::Rejected},
                    {EconomyResult::WithdrawalExpired,     ShopPurchaseStatus::Rejected},
                    {     EconomyResult::NotPurchaser,     ShopPurchaseStatus::Rejected},
                    {EconomyResult::NothingToWithdraw,     ShopPurchaseStatus::Rejected},
                    {EconomyResult::BuyerTokenMissing,     ShopPurchaseStatus::Rejected},
                    {        EconomyResult::StashFull,     ShopPurchaseStatus::Rejected},
                    {   EconomyResult::ExpansionLimit,     ShopPurchaseStatus::Rejected},
                    {  EconomyResult::NotTransferable,     ShopPurchaseStatus::Rejected},
                    {    EconomyResult::NotRefundable,     ShopPurchaseStatus::Rejected},
                    {    EconomyResult::RefundExpired,     ShopPurchaseStatus::Rejected},
                    {EconomyResult::RecipientNotFound,     ShopPurchaseStatus::Rejected},
                    {      EconomyResult::NotGiftable,     ShopPurchaseStatus::Rejected},
                    {      EconomyResult::ListingGone,     ShopPurchaseStatus::Rejected},
                    {   EconomyResult::ListingExpired,     ShopPurchaseStatus::Rejected},
                    {     EconomyResult::ListingLimit, ShopPurchaseStatus::LimitReached},
                    {  EconomyResult::PriceOutOfRange,     ShopPurchaseStatus::Rejected},
                    {       EconomyResult::OwnListing,     ShopPurchaseStatus::Rejected},
                    {      EconomyResult::NotListable,     ShopPurchaseStatus::Rejected},
                    {     EconomyResult::MarketClosed,     ShopPurchaseStatus::Rejected},
                    {   EconomyResult::WorkshopClosed,     ShopPurchaseStatus::Rejected},
                    {     EconomyResult::ItemNotOwned,     ShopPurchaseStatus::Rejected},
                    { EconomyResult::ActionNotAllowed,     ShopPurchaseStatus::Rejected},
                    {         EconomyResult::ItemUsed,     ShopPurchaseStatus::Rejected},
                } );
                return kArrStatus[result];
            }
        };
    } // namespace

    EconomyShopPurchaseProvider::EconomyShopPurchaseProvider( EconomyClient& client, const OfferCatalog& offers )
        : _state{ make_shared<PurchaseState>() }
    {
        _state->_pClient = &client;
        _state->_pOffers = &offers;
    }

    EconomyShopPurchaseProvider::~EconomyShopPurchaseProvider() = default;

    bool EconomyShopPurchaseProvider::tryMakeOffer( const OfferDef& def, ShopOffer& outOffer )
    {
        const bool bHasReward       = def._listGrant.empty() == false || def.isRandom();
        const bool bOneVirtualPrice = def.isRealMoney() == false && def._listPrice.size() == 1 && bHasReward;
        const bool bPriceInRange    = bOneVirtualPrice && 1 <= def._listPrice[0]._amount && def._listPrice[0]._amount <= LedgerConstant::kMaxAmount;
        if ( bPriceInRange == false || def._maxCountPerPurchase < 1 )
            return false;
        outOffer              = ShopOffer{};
        outOffer._offerID     = def._id;
        outOffer._displayName = def._id; // 상품 id 가 현지화 키다(표에 없으면 id 그대로 보인다)
        outOffer._currency    = hashed_string( def._listPrice[0]._assetID.getText() );
        outOffer._unitPrice   = def._listPrice[0]._amount;
        outOffer._maxCount    = def._maxCountPerPurchase;
        outOffer._stock       = ShopOffer::kUnlimitedStock;
        outOffer._oddsText    = def.makeOddsText(); // 확률 상품은 확인 창에 확률을 공시한다
        return true;
    }

    void EconomyShopPurchaseProvider::collectOffers( vector<ShopOffer>& outListOffer ) const
    {
        outListOffer.clear();
        for ( const OfferDef& def : _state->_pOffers->getOffers() )
        {
            // 분류가 있는 상품은 캐시 상점 화면이 진열한다(입어 보기 · 선물 · 환불)
            ShopOffer offer{};
            if ( def._category.empty() && tryMakeOffer( def, offer ) )
                outListOffer.push_back( std::move( offer ) );
        }
    }

    int64 EconomyShopPurchaseProvider::getBalance( const hashed_string& currency ) const
    {
        return _state->_pClient->getBalance( currency.c_str() );
    }

    uint32 EconomyShopPurchaseProvider::getRevision() const
    {
        return _state->_pClient->getRevision() + _state->_finishedCount;
    }

    bool EconomyShopPurchaseProvider::isPurchasePending() const
    {
        return _state->_bPending == SW_TRUE;
    }

    void EconomyShopPurchaseProvider::startPurchase( const ShopOffer& offer, int32 count, const ShopPurchaseDelegate& onFinished )
    {
        using Internal = EconomyShopPurchaseProviderInternal;
        ShopPurchaseReceipt refused{};
        refused._offerID = offer._offerID;
        refused._count   = count;
        if ( _state->_bPending == SW_TRUE )
        {
            Internal::reject( refused, ShopPurchaseStatus::Busy, onFinished );
            return;
        }
        // 화면이 넘긴 줄이 아니라 카탈로그의 정의로 다시 셈한다 — 줄의 값 · 최대 수를 믿지 않는다.
        const OfferDef*       pDef = _state->_pOffers->findOffer( offer._offerID );
        ShopOffer             checked{};
        int64                 total = 0;
        vector<LedgerBalance> listChange;
        const bool            bValid = pDef != nullptr && tryMakeOffer( *pDef, checked ) && checked.tryComputeTotal( count, total ) && Internal::collectExpectedChanges( *pDef, count, nullptr, listChange );
        if ( bValid == false )
        {
            Internal::reject( refused, ShopPurchaseStatus::Rejected, onFinished );
            return;
        }
        // 확률 상품은 연령 규칙(`commerce.lootbox`)이 꺼진 기기에서 팔지 않는다(확인하지 않은 나이는 막는다). 연령 기록은 기기에만 있어 서버는 모른다
        static const hashed_string s_lootboxRule( "commerce.lootbox" );
        if ( pDef->isRandom() && ContentRatingSubsystem::isAllowed( s_lootboxRule ) == false )
        {
            Internal::reject( refused, ShopPurchaseStatus::AgeRestricted, onFinished );
            return;
        }
        // 뽑힌 항목은 답을 받아야 알므로, 대조할 이전 잔액은 모든 항목의 자산을 담는다
        for ( const OfferDrop& drop : pDef->_listDrop )
        {
            if ( VectorUtil::findBy<&LedgerBalance::_assetID>( listChange, drop._assetID ) == nullptr )
                listChange.push_back( LedgerBalance{ drop._assetID, 0, 0 } );
        }
        _state->_listBefore.clear();
        for ( const LedgerBalance& change : listChange )
        {
            _state->_listBefore.push_back( LedgerBalance{ change._assetID, _state->_pClient->getBalance( change._assetID.getText() ), 0 } );
        }
        _state->_onFinished = onFinished;
        _state->_offerID    = pDef->_id;
        _state->_count      = count;
        _state->_total      = total;
        _state->_bPending   = SW_TRUE;

        EconomyPurchaseRequest request{};
        request._offerID                   = pDef->_id;
        request._count                     = count;
        const weak_ptr<PurchaseState> weak = _state;
        // 멱등 키는 call 이 만든다 — 같은 구매를 다시 낼 때만 그 키를 넘긴다. 콜백은 정확히 한 번(보내지 못하면 이 안에서 바로) 온다.
        (void)_state->_pClient->call<EconomyMethod::Purchase>( request, SW_DELEGATE_LAMBDA( OnlineReplyDelegate<EconomyMethod::Purchase>, [weak]( const OnlineResult<EconomyPurchaseReply>& result )
        { onReply( weak, result ); } ) );
    }

    ShopPurchaseStatus EconomyShopPurchaseProvider::evaluateReply( const OfferDef& def, int32 count, const vector<LedgerBalance>& listBefore, const OnlineResult<EconomyPurchaseReply>& result )
    {
        using Internal = EconomyShopPurchaseProviderInternal;
        if ( result._errorCode == OnlineError::kInsufficientFunds )
            return ShopPurchaseStatus::NotEnoughMoney;
        if ( result._errorCode == OnlineError::kCapExceeded )
            return ShopPurchaseStatus::Rejected;
        if ( result._errorCode != OnlineError::kOk )
            return ShopPurchaseStatus::ServerError;
        const ShopPurchaseStatus status = Internal::toStatus( result._reply._result );
        if ( status != ShopPurchaseStatus::Succeeded )
            return status;
        // 확률 상품은 항목 하나를 가정한 기대값 중 하나와 맞아야 한다(공시한 표 밖의 지급은 `Unverified`)
        const size_t candidateCount = def.isRandom() ? def._listDrop.size() : size_t{ 1 };
        for ( size_t index = 0; index < candidateCount; ++index )
        {
            vector<LedgerBalance> listChange;
            const OfferDrop*      pDrop = def.isRandom() ? &def._listDrop[index] : nullptr;
            if ( Internal::collectExpectedChanges( def, count, pDrop, listChange ) && Internal::matchesReply( def, listChange, listBefore, result._reply ) )
                return ShopPurchaseStatus::Succeeded;
        }
        return ShopPurchaseStatus::Unverified;
    }

    void EconomyShopPurchaseProvider::onReply( const weak_ptr<PurchaseState>& weakState, const OnlineResult<EconomyPurchaseReply>& result )
    {
        const shared_ptr<PurchaseState> state = weakState.lock();
        if ( state == nullptr )
            return; // 공급자가 먼저 사라졌다 — 정본은 서버, 다음 지갑 받기가 맞춘다
        ShopPurchaseReceipt receipt{};
        receipt._offerID     = state->_offerID;
        receipt._count       = state->_count;
        receipt._receiptID   = result._idempotencyKey.toString();
        const OfferDef* pDef = state->_pOffers->findOffer( state->_offerID );
        receipt._status      = pDef != nullptr ? evaluateReply( *pDef, state->_count, state->_listBefore, result ) : ShopPurchaseStatus::Unverified;
        receipt._paid        = receipt._status == ShopPurchaseStatus::Succeeded ? state->_total : 0;
        if ( receipt._status == ShopPurchaseStatus::Unverified )
        {
            SW_LOG_WARNING_ID( "EconomyShop.PurchaseReplyMismatch", "Purchase reply for '%#' x%# did not match the offer - refreshing the wallet from the server", state->_offerID.c_str(), state->_count );
            (void)state->_pClient->call<EconomyMethod::GetWallet>( SW_DELEGATE_LAMBDA( OnlineReplyDelegate<EconomyMethod::GetWallet>, []( const OnlineResult<EconomyWalletReply>& ) {} ) ); // 스냅샷은 클라이언트 훅(onCallSucceeded)이 캐시에 넣는다
        }
        state->_bPending = SW_FALSE;
        ++state->_finishedCount;
        const ShopPurchaseDelegate onFinished = std::move( state->_onFinished ); // 옮기면 칸은 빈 델리게이트다 — 콜백이 새 구매를 시작해 칸을 다시 채워도 안전하다
        if ( onFinished.isBound() )
            onFinished( receipt );
    }
} // namespace sw
