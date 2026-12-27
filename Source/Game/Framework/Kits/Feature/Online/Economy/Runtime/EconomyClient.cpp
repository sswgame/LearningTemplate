#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyClient.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyBalanceSyncUtil.h"
#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"
#include "Game/Framework/Runtime/Online/Service/OnlineClientFactory.h"

namespace sw
{
    EconomyClient::EconomyClient()
        : _balances{}
        , _stashes{}
        , _listings{}
        , _monthPaid{}
        , _histories{}
        , _purchaseUses{}
        , _itemList{}
        , _pendingWears{}
        , _wearRequest{}
        , _wearKey{}
        , _maxWearPerReport{ 0.0f }
        , _stashSlotCount{ 0 }
        , _revision{ 0 }
        , _bWearSending{ SW_FALSE }
    {
    }

    void EconomyClient::onPush( EconomyMethod::BalanceChanged, const EconomyBalanceChanged& body )
    {
        applyChangedBalances( body._balances );
    }

    void EconomyClient::onClientAccountChanged( OnlineServiceClient& /*client*/ )
    {
        _balances.clear();
        _stashes.clear();
        _listings.clear();
        _monthPaid.reset();
        _histories.clear();
        _purchaseUses.clear();
        _itemList.clear();
        _pendingWears.clear(); // 앞 계정의 장비다
        _wearRequest      = EconomyWorkshopRequest{};
        _wearKey          = NetIdempotencyKey{};
        _bWearSending     = SW_FALSE;
        _maxWearPerReport = 0.0f;
        _stashSlotCount   = 0;
        ++_revision;
    }

    int64 EconomyClient::getStashAmount( string_view assetID ) const
    {
        const LedgerBalance* pBalance = VectorUtil::findIf( _stashes, [assetID]( const LedgerBalance& balance )
        { return balance._assetID.getText() == assetID; } );
        return pBalance != nullptr ? pBalance->_amount : 0;
    }

    void EconomyClient::applyStash( const EconomyStashReply& reply )
    {
        if ( reply._result == EconomyResult::Ok )
        {
            _stashes        = reply._stashes;
            _stashSlotCount = reply._slotCount;
            ++_revision;
        }
        applyChangedBalances( reply._balances );
    }

    void EconomyClient::applyBalances( const vector<LedgerBalance>& balances, EconomyBalanceUpdate update )
    {
        if ( update == EconomyBalanceUpdate::Snapshot )
        {
            _balances = balances;
        }
        else
        {
            for ( const LedgerBalance& balance : balances )
            {
                LedgerBalance* pCached = VectorUtil::findBy<&LedgerBalance::_assetID>( _balances, balance._assetID );
                if ( pCached != nullptr )
                    pCached->_amount = balance._amount;
                else
                    _balances.push_back( balance );
            }
        }
        ++_revision;
    }

    void EconomyClient::applyLedgerBalances( Wallet& inoutWallet ) const
    {
        EconomyBalanceSyncUtil::applyToWallet( _balances, true, inoutWallet );
    }

    int32 EconomyClient::applyLedgerEquipment( Inventory& inoutBag, Equipment* pEquipment ) const
    {
        vector<LedgerItem> items = _itemList;
        for ( LedgerItem& item : items )
        {
            (void)DepletionUtil::take( item._state._durability, computePendingWear( item._assetID ) );
        }
        return EconomyBalanceSyncUtil::applyItemsToInventory( _balances, items, true, inoutBag, pEquipment );
    }

    float32 EconomyClient::computePendingWear( const LedgerAssetID& assetID ) const
    {
        const PendingWear* const pPending = VectorUtil::findBy<&PendingWear::_assetID>( _pendingWears, assetID );
        const float32            pending  = pPending != nullptr ? pPending->_wear : 0.0f;
        const bool               bSent    = _wearKey.isValid() && _wearRequest._assetID == assetID;
        return pending + ( bSent ? _wearRequest._wear : 0.0f );
    }

    void EconomyClient::reportWear( uint64 instanceID, float32 wear )
    {
        if ( _maxWearPerReport <= 0.0f || wear <= 0.0f )
            return;
        const LedgerBalance* const pOwned = VectorUtil::findIf( _balances, [instanceID]( const LedgerBalance& balance )
        { return balance._amount > 0 && balance._assetID.getInstanceID() == optional<uint64>{ instanceID }; } );
        if ( pOwned == nullptr )
            return; // 닳은 뒤 팔았거나 부서진 개체다
        PendingWear* const pPending = VectorUtil::findBy<&PendingWear::_assetID>( _pendingWears, pOwned->_assetID );
        if ( pPending != nullptr )
            pPending->_wear += wear;
        else
            _pendingWears.push_back( PendingWear{ pOwned->_assetID, wear } );
        ++_revision;
    }

    bool EconomyClient::flushWear()
    {
        // shortcut: 아직 보내지 않은 마모는 종료 · 끊김이면 잃고, 고친 클라이언트는 보고하지 않을 수 있다. 전투가 서버 권위가 되면 서버가 직접 적는다
        if ( _bWearSending == SW_TRUE )
            return false;
        if ( _wearKey.isValid() == false )
        {
            if ( _pendingWears.empty() )
                return false;
            PendingWear& pending  = _pendingWears.front();
            _wearRequest          = EconomyWorkshopRequest{};
            _wearRequest._assetID = pending._assetID;
            _wearRequest._action  = EconomyWorkshopAction::Wear;
            _wearRequest._wear    = MathUtil::min( pending._wear, _maxWearPerReport );
            _wearKey              = NetIdempotencyKey::create();
            pending._wear -= _wearRequest._wear;
            if ( pending._wear <= 0.0f )
                VectorUtil::removeAt( _pendingWears, 0 );
        }
        _bWearSending = SW_TRUE; // 보내지 못한 요청은 `call` 안에서 바로 답한다
        (void)call<EconomyMethod::UseWorkshop>( _wearRequest, SW_DELEGATE_METHOD( OnlineReplyDelegate<EconomyMethod::UseWorkshop>, &EconomyClient::onWearReplied, this ), _wearKey );
        return true;
    }

    void EconomyClient::onWearReplied( const OnlineResult<EconomyWorkshopReply>& result )
    {
        if ( _wearKey != result._idempotencyKey )
            return; // 계정이 바뀌기 전에 보낸 보고다
        _bWearSending = SW_FALSE;
        if ( result.isRetryable() )
            return;
        const bool bAccepted = result.isOk() && result._reply._result == EconomyResult::Ok;
        if ( bAccepted == false )
            (void)VectorUtil::removeSingleBy<&PendingWear::_assetID>( _pendingWears, _wearRequest._assetID );
        _wearKey = NetIdempotencyKey{};
        ++_revision;
        if ( bAccepted && result._reply._bReplayed == SW_TRUE )
            (void)call<EconomyMethod::GetWallet>( OnlineReplyDelegate<EconomyMethod::GetWallet>{} ); // 재생 응답의 상태는 그때 것이다. 그 뒤에 고쳤을 수 있다
        (void)flushWear();
    }

    int64 EconomyClient::getBalance( string_view assetID ) const
    {
        const LedgerBalance* pBalance = VectorUtil::findIf( _balances, [assetID]( const LedgerBalance& balance )
        { return balance._assetID.getText() == assetID; } );
        return pBalance != nullptr ? pBalance->_amount : 0;
    }

    void EconomyClient::applyChangedBalances( const vector<LedgerBalance>& balances )
    {
        if ( balances.empty() )
            return;
        applyBalances( balances, EconomyBalanceUpdate::Changed );
        // 잔액에는 개체 상태가 없다 — 처음 보는 장비 개체가 들어오면 지갑을 다시 받는다
        const LedgerBalance* const pUnknown = VectorUtil::findIf( balances, [this]( const LedgerBalance& balance )
        {
            const bool bInstance = balance._assetID.getType() == LedgerAssetType::ItemInstance && balance._amount > 0;
            return bInstance && VectorUtil::findBy<&LedgerItem::_assetID>( _itemList, balance._assetID ) == nullptr;
        } );
        if ( pUnknown != nullptr )
            (void)call<EconomyMethod::GetWallet>( OnlineReplyDelegate<EconomyMethod::GetWallet>{} );
    }

    void EconomyClient::onCallSucceeded( EconomyMethod::GetWallet, const OnlineNoBody&, const EconomyWalletReply& reply )
    {
        _monthPaid        = reply._monthPaid;
        _purchaseUses     = reply._purchaseUses;
        _itemList         = reply._itemList;
        _maxWearPerReport = reply._maxWearPerReport;
        applyBalances( reply._balances, EconomyBalanceUpdate::Snapshot ); // 지갑 응답은 전체 스냅샷이다
    }

    void EconomyClient::onCallSucceeded( EconomyMethod::BrowseMarket, const EconomyMarketRequest& request, const EconomyMarketReply& reply )
    {
        if ( reply._result != EconomyResult::Ok )
            return;
        if ( request._cursor.empty() )
            _listings.clear();
        _listings.insert( _listings.end(), reply._listings.begin(), reply._listings.end() );
        ++_revision;
    }

    void EconomyClient::onCallSucceeded( EconomyMethod::UseWorkshop, const EconomyWorkshopRequest&, const EconomyWorkshopReply& reply )
    {
        // 잔액보다 먼저 넣는다 — 진화로 생긴 개체의 상태를 아는 채로 잔액을 받아야 지갑을 다시 부르지 않는다
        LedgerItem* const pCached = VectorUtil::findBy<&LedgerItem::_assetID>( _itemList, reply._item._assetID );
        if ( pCached != nullptr )
            pCached->_state = reply._item._state;
        else if ( reply._item._assetID.isEmpty() == false )
            _itemList.push_back( reply._item );
        ++_revision;
        applyChangedBalances( reply._balances );
    }

    void EconomyClient::onCallSucceeded( EconomyMethod::Purchase, const EconomyPurchaseRequest&, const EconomyPurchaseReply& reply )
    {
        applyTradeReply( reply );
    }

    void EconomyClient::onCallSucceeded( EconomyMethod::GetHistory, const EconomyHistoryRequest& request, const EconomyHistoryReply& reply )
    {
        if ( request._cursor.empty() == false )
            return; // 화면은 첫 쪽만 든다
        _histories = reply._histories;
        ++_revision;
    }

    void EconomyClient::applyTradeReply( const EconomyPurchaseReply& reply )
    {
        ++_revision;
        applyChangedBalances( reply._balances );
    }

    void EconomyClient::onCallSucceeded( EconomyMethod::RedeemReceipt, const EconomyRedeemRequest&, const EconomyRedeemReply& reply )
    {
        // 지급 응답은 이번 달 결제 금액을 싣지 않는다 — 지갑을 다시 받을 때까지 "모름" 이다
        if ( reply._result == EconomyResult::Ok )
            _monthPaid.reset();
        applyChangedBalances( reply._balances );
    }

    void EconomyClient::onCallSucceeded( EconomyMethod::WithdrawPurchase, const EconomyWithdrawRequest&, const EconomyWithdrawReply& reply )
    {
        applyChangedBalances( reply._balances );
    }

    SW_GAME_REGISTER_ONLINE_CLIENT( EconomyClient );
} // namespace sw
