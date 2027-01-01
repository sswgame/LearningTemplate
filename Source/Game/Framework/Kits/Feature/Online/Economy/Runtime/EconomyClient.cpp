#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyClient.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyBalanceSyncUtil.h"
#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"
#include "Game/Framework/Runtime/Online/Service/OnlineClientFactory.h"

namespace sw
{
    EconomyClient::EconomyClient()
        : _listBalance{}
        , _listStash{}
        , _listListing{}
        , _monthPaid{}
        , _listHistory{}
        , _listPurchaseUse{}
        , _listItem{}
        , _walletPages{}
        , _listWalletChangedBalance{}
        , _listWalletChangedItem{}
        , _listPendingWear{}
        , _wearRequest{}
        , _wearKey{}
        , _maxWearPerReport{ 0.0f }
        , _stashSlotCount{ 0 }
        , _revision{ 0 }
        , _bWearSending{ SW_FALSE }
    {
    }

    void EconomyClient::onPush( NetMessageKey<EconomyBalanceChangedPush>, const EconomyBalanceChanged& body )
    {
        applyChangedBalances( body._listBalance );
    }

    void EconomyClient::onClientAccountChanged( OnlineServiceClient& /*client*/ )
    {
        _listBalance.clear();
        _listStash.clear();
        _listListing.clear();
        _monthPaid.reset();
        _listHistory.clear();
        _listPurchaseUse.clear();
        _listItem.clear();
        _walletPages = EconomyWalletReply{};
        _listWalletChangedBalance.clear();
        _listWalletChangedItem.clear();
        _listPendingWear.clear(); // 앞 계정의 장비다
        _wearRequest      = EconomyWorkshopRequest{};
        _wearKey          = NetIdempotencyKey{};
        _bWearSending     = SW_FALSE;
        _maxWearPerReport = 0.0f;
        _stashSlotCount   = 0;
        ++_revision;
    }

    int64 EconomyClient::getStashAmount( string_view assetID ) const
    {
        return getAmount( _listStash, assetID );
    }

    int64 EconomyClient::getAmount( const vector<LedgerBalance>& listBalance, string_view assetID )
    {
        const LedgerBalance* const pBalance = VectorUtil::findIf( listBalance, [assetID]( const LedgerBalance& balance )
        { return balance._assetID.getText() == assetID; } );
        return pBalance != nullptr ? pBalance->_amount : 0;
    }

    void EconomyClient::applyStash( const EconomyStashReply& reply )
    {
        _listStash      = reply._listStash;
        _stashSlotCount = reply._slotCount;
        ++_revision;
        applyChangedBalances( reply._listBalance );
    }

    void EconomyClient::applyBalances( const vector<LedgerBalance>& listBalance, EconomyBalanceUpdate update )
    {
        if ( update == EconomyBalanceUpdate::Snapshot )
            _listBalance = listBalance;
        else
            mergeBalances( listBalance, _listBalance );
        ++_revision;
    }

    void EconomyClient::mergeBalances( const vector<LedgerBalance>& listChange, vector<LedgerBalance>& inoutListBalance )
    {
        for ( const LedgerBalance& balance : listChange )
        {
            LedgerBalance* const pCached = VectorUtil::findBy<&LedgerBalance::_assetID>( inoutListBalance, balance._assetID );
            if ( pCached != nullptr )
                pCached->_amount = balance._amount;
            else
                inoutListBalance.push_back( balance );
        }
    }

    void EconomyClient::mergeItem( const LedgerItem& item, vector<LedgerItem>& inoutListItem )
    {
        LedgerItem* const pCached = VectorUtil::findBy<&LedgerItem::_assetID>( inoutListItem, item._assetID );
        if ( pCached != nullptr )
            pCached->_state = item._state;
        else
            inoutListItem.push_back( item );
    }

    void EconomyClient::applyLedgerBalances( Wallet& inoutWallet ) const
    {
        EconomyBalanceSyncUtil::applyToWallet( _listBalance, true, inoutWallet );
    }

    int32 EconomyClient::applyLedgerEquipment( Inventory& inoutBag, Equipment* pEquipment ) const
    {
        vector<LedgerItem> listItem = _listItem;
        for ( LedgerItem& item : listItem )
        {
            (void)DepletionUtil::take( item._state._durability, computePendingWear( item._assetID ) );
        }
        return EconomyBalanceSyncUtil::applyItemsToInventory( _listBalance, listItem, true, inoutBag, pEquipment );
    }

    float32 EconomyClient::computePendingWear( const LedgerAssetID& assetID ) const
    {
        const PendingWear* const pPending = VectorUtil::findBy<&PendingWear::_assetID>( _listPendingWear, assetID );
        const float32            pending  = pPending != nullptr ? pPending->_wear : 0.0f;
        const bool               bSent    = _wearKey.isValid() && _wearRequest._assetID == assetID;
        return pending + ( bSent ? _wearRequest._wear : 0.0f );
    }

    void EconomyClient::reportWear( uint64 instanceID, float32 wear )
    {
        if ( _maxWearPerReport <= 0.0f || wear <= 0.0f )
            return;
        const LedgerBalance* const pOwned = VectorUtil::findIf( _listBalance, [instanceID]( const LedgerBalance& balance )
        { return balance._amount > 0 && balance._assetID.getInstanceID() == optional<uint64>{ instanceID }; } );
        if ( pOwned == nullptr )
            return; // 닳은 뒤 팔았거나 부서진 개체다
        PendingWear* const pPending = VectorUtil::findBy<&PendingWear::_assetID>( _listPendingWear, pOwned->_assetID );
        if ( pPending != nullptr )
            pPending->_wear += wear;
        else
            _listPendingWear.push_back( PendingWear{ pOwned->_assetID, wear } );
        ++_revision;
    }

    bool EconomyClient::flushWear()
    {
        // shortcut: 아직 보내지 않은 마모는 종료 · 끊김이면 잃고, 고친 클라이언트는 보고하지 않을 수 있다. 전투가 서버 권위가 되면 서버가 직접 적는다
        if ( _bWearSending == SW_TRUE )
            return false;
        if ( _wearKey.isValid() == false )
        {
            if ( _listPendingWear.empty() )
                return false;
            PendingWear& pending  = _listPendingWear.front();
            _wearRequest          = EconomyWorkshopRequest{};
            _wearRequest._assetID = pending._assetID;
            _wearRequest._action  = EconomyWorkshopAction::Wear;
            _wearRequest._wear    = MathUtil::min( pending._wear, _maxWearPerReport );
            _wearKey              = NetIdempotencyKey::create();
            pending._wear -= _wearRequest._wear;
            if ( pending._wear <= 0.0f )
                VectorUtil::removeAt( _listPendingWear, 0 );
        }
        _bWearSending = SW_TRUE; // 보내지 못한 요청은 `call` 안에서 바로 답한다
        (void)call<EconomyUseWorkshopMethod>( _wearRequest, SW_DELEGATE_METHOD( OnlineReplyDelegate<EconomyWorkshopReply>, &EconomyClient::onWearReplied, this ), _wearKey );
        return true;
    }

    void EconomyClient::onWearReplied( const OnlineResult<EconomyWorkshopReply>& result )
    {
        if ( _wearKey != result._idempotencyKey )
            return; // 계정이 바뀌기 전에 보낸 보고다
        _bWearSending = SW_FALSE;
        if ( result.isRetryable() )
            return;
        const bool bAccepted = result.isOk();
        if ( bAccepted == false )
            (void)VectorUtil::removeSingleBy<&PendingWear::_assetID>( _listPendingWear, _wearRequest._assetID );
        _wearKey = NetIdempotencyKey{};
        ++_revision;
        if ( bAccepted && result._reply._bReplayed == SW_TRUE )
            (void)call<EconomyGetWalletMethod>( OnlineReplyDelegate<EconomyWalletReply>{} ); // 재생 응답의 상태는 그때 것이다. 그 뒤에 고쳤을 수 있다
        (void)flushWear();
    }

    int64 EconomyClient::getBalance( string_view assetID ) const
    {
        return getAmount( _listBalance, assetID );
    }

    void EconomyClient::applyChangedBalances( const vector<LedgerBalance>& listBalance )
    {
        if ( listBalance.empty() )
            return;
        applyBalances( listBalance, EconomyBalanceUpdate::Changed );
        if ( isCollectingWallet() )
        {
            mergeBalances( listBalance, _listWalletChangedBalance );
            return; // 모르는 개체는 다 모은 뒤에 본다
        }
        // 잔액에는 개체 상태가 없다 — 처음 보는 장비 개체가 들어오면 지갑을 다시 받는다
        const LedgerBalance* const pUnknown = VectorUtil::findIf( listBalance, [this]( const LedgerBalance& balance )
        {
            const bool bInstance = balance._assetID.getType() == LedgerAssetType::ItemInstance && balance._amount > 0;
            return bInstance && VectorUtil::findBy<&LedgerItem::_assetID>( _listItem, balance._assetID ) == nullptr;
        } );
        if ( pUnknown != nullptr )
            (void)call<EconomyGetWalletMethod>( OnlineReplyDelegate<EconomyWalletReply>{} );
    }

    void EconomyClient::onCallSucceeded( NetMessageKey<EconomyGetWalletMethod>, const EconomyWalletRequest& request, const EconomyWalletReply& reply )
    {
        if ( request._afterAssetID.isEmpty() )
        {
            _walletPages = reply;
            _listWalletChangedBalance.clear();
            _listWalletChangedItem.clear();
        }
        else if ( request._afterAssetID == _walletPages._nextAssetID )
        {
            _walletPages._listBalance.insert( _walletPages._listBalance.end(), reply._listBalance.begin(), reply._listBalance.end() );
            _walletPages._listItem.insert( _walletPages._listItem.end(), reply._listItem.begin(), reply._listItem.end() );
            _walletPages._nextAssetID = reply._nextAssetID;
        }
        else
        {
            return; // 함께 청한 다른 지갑이 먼저 다 모였다
        }
        if ( isCollectingWallet() )
        {
            (void)call<EconomyGetWalletMethod>( EconomyWalletRequest{ _walletPages._nextAssetID }, SW_DELEGATE_METHOD( OnlineReplyDelegate<EconomyWalletReply>, &EconomyClient::onWalletPageReplied, this ) );
            return;
        }
        // 다 모은 뒤에 한 번에 바꾼다 — 앞 쪽만 넣으면 뒤 쪽의 장비를 잃은 것으로 보고 가방에서 뺀다
        _monthPaid        = _walletPages._monthPaid;
        _listPurchaseUse  = std::move( _walletPages._listPurchaseUse );
        _listItem         = std::move( _walletPages._listItem );
        _maxWearPerReport = _walletPages._maxWearPerReport;
        for ( const LedgerItem& item : _listWalletChangedItem )
        {
            mergeItem( item, _listItem );
        }
        const vector<LedgerBalance> listChanged = std::move( _listWalletChangedBalance );
        applyBalances( _walletPages._listBalance, EconomyBalanceUpdate::Snapshot );
        _walletPages = EconomyWalletReply{};
        _listWalletChangedBalance.clear();
        _listWalletChangedItem.clear();
        applyChangedBalances( listChanged );
    }

    void EconomyClient::onWalletPageReplied( const OnlineResult<EconomyWalletReply>& result )
    {
        if ( result.isOk() || isCollectingWallet() == false )
            return;
        // 모으는 중으로 남으면 모르는 장비가 들어와도 지갑을 다시 청하지 않는다. 캐시는 그동안의 변경까지 이미 들어 있다
        SW_LOG_WARNING_ID( "EconomyClient.WalletPageFailed", "지갑의 다음 쪽을 받지 못해 모으던 지갑을 버립니다(오류 %#)", result._errorCode );
        _walletPages = EconomyWalletReply{};
    }

    void EconomyClient::onCallSucceeded( NetMessageKey<EconomyBrowseMarketMethod>, const EconomyMarketRequest& request, const EconomyMarketReply& reply )
    {
        if ( request._cursor.empty() )
            _listListing.clear();
        _listListing.insert( _listListing.end(), reply._listListing.begin(), reply._listListing.end() );
        ++_revision;
    }

    void EconomyClient::onCallSucceeded( NetMessageKey<EconomyUseWorkshopMethod>, const EconomyWorkshopRequest&, const EconomyWorkshopReply& reply )
    {
        // 잔액보다 먼저 넣는다 — 진화로 생긴 개체의 상태를 아는 채로 잔액을 받아야 지갑을 다시 부르지 않는다
        if ( reply._item._assetID.isEmpty() == false )
        {
            mergeItem( reply._item, _listItem );
            if ( isCollectingWallet() )
                mergeItem( reply._item, _listWalletChangedItem );
        }
        ++_revision;
        applyChangedBalances( reply._listBalance );
    }

    void EconomyClient::onCallSucceeded( NetMessageKey<EconomyPurchaseMethod>, const EconomyPurchaseRequest&, const EconomyPurchaseReply& reply )
    {
        applyTradeReply( reply );
    }

    void EconomyClient::onCallSucceeded( NetMessageKey<EconomyGetHistoryMethod>, const EconomyHistoryRequest& request, const EconomyHistoryReply& reply )
    {
        if ( request._cursor.empty() == false )
            return; // 화면은 첫 쪽만 든다
        _listHistory = reply._listHistory;
        ++_revision;
    }

    void EconomyClient::applyTradeReply( const EconomyPurchaseReply& reply )
    {
        ++_revision;
        applyChangedBalances( reply._listBalance );
    }

    void EconomyClient::onCallSucceeded( NetMessageKey<EconomyRedeemReceiptMethod>, const EconomyRedeemRequest&, const EconomyRedeemReply& reply )
    {
        // 지급 응답은 이번 달 결제 금액을 싣지 않는다 — 지갑을 다시 받을 때까지 "모름" 이다
        _monthPaid.reset();
        _walletPages = EconomyWalletReply{}; // 모으던 지갑의 금액은 결제 전 것이다
        applyChangedBalances( reply._listBalance );
    }

    void EconomyClient::onCallSucceeded( NetMessageKey<EconomyWithdrawPurchaseMethod>, const EconomyWithdrawRequest&, const EconomyWithdrawReply& reply )
    {
        applyChangedBalances( reply._listBalance );
    }

    SW_GAME_REGISTER_ONLINE_CLIENT( EconomyClient );
} // namespace sw
