#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyClient.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyBalanceSyncUtil.h"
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
        , _stashSlotCount{ 0 }
        , _revision{ 0 }
    {
    }

    void EconomyClient::onPush( EconomyMethod::BalanceChanged, const EconomyBalanceChanged& body )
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
        _stashSlotCount = 0;
        ++_revision;
    }

    int64 EconomyClient::getStashAmount( string_view assetID ) const
    {
        const LedgerBalance* pBalance = VectorUtil::findIf( _listStash, [assetID]( const LedgerBalance& balance )
        { return balance._assetID.getText() == assetID; } );
        return pBalance != nullptr ? pBalance->_amount : 0;
    }

    void EconomyClient::applyStash( const EconomyStashReply& reply )
    {
        if ( reply._result == EconomyResult::Ok )
        {
            _listStash      = reply._listStash;
            _stashSlotCount = reply._slotCount;
            ++_revision;
        }
        applyChangedBalances( reply._listBalance );
    }

    void EconomyClient::applyBalances( const vector<LedgerBalance>& listBalance, EconomyBalanceUpdate update )
    {
        if ( update == EconomyBalanceUpdate::Snapshot )
        {
            _listBalance = listBalance;
        }
        else
        {
            for ( const LedgerBalance& balance : listBalance )
            {
                LedgerBalance* pCached = VectorUtil::findBy<&LedgerBalance::_assetID>( _listBalance, balance._assetID );
                if ( pCached != nullptr )
                    pCached->_amount = balance._amount;
                else
                    _listBalance.push_back( balance );
            }
        }
        ++_revision;
    }

    void EconomyClient::applyLedgerBalances( Wallet& inoutWallet ) const
    {
        EconomyBalanceSyncUtil::applyToWallet( _listBalance, true, inoutWallet );
    }

    int32 EconomyClient::applyLedgerEquipment( Inventory& inoutBag, Equipment* pEquipment ) const
    {
        return EconomyBalanceSyncUtil::applyItemsToInventory( _listBalance, _listItem, true, inoutBag, pEquipment );
    }

    int64 EconomyClient::getBalance( string_view assetID ) const
    {
        const LedgerBalance* pBalance = VectorUtil::findIf( _listBalance, [assetID]( const LedgerBalance& balance )
        { return balance._assetID.getText() == assetID; } );
        return pBalance != nullptr ? pBalance->_amount : 0;
    }

    void EconomyClient::applyChangedBalances( const vector<LedgerBalance>& listBalance )
    {
        if ( listBalance.empty() )
            return;
        applyBalances( listBalance, EconomyBalanceUpdate::Changed );
        // 잔액에는 개체 상태가 없다 — 처음 보는 장비 개체가 들어오면 지갑을 다시 받는다
        const LedgerBalance* const pUnknown = VectorUtil::findIf( listBalance, [this]( const LedgerBalance& balance )
        {
            const bool bInstance = balance._assetID.getKind() == LedgerAssetKind::ItemInstance && balance._amount > 0;
            return bInstance && VectorUtil::findBy<&LedgerItem::_assetID>( _listItem, balance._assetID ) == nullptr;
        } );
        if ( pUnknown != nullptr )
            (void)call<EconomyMethod::GetWallet>( OnlineReplyDelegate<EconomyMethod::GetWallet>{} );
    }

    void EconomyClient::onCallSucceeded( EconomyMethod::GetWallet, const OnlineNoBody&, const EconomyWalletReply& reply )
    {
        _monthPaid       = reply._monthPaid;
        _listPurchaseUse = reply._listPurchaseUse;
        _listItem        = reply._listItem;
        applyBalances( reply._listBalance, EconomyBalanceUpdate::Snapshot ); // 지갑 응답은 전체 스냅샷이다
    }

    void EconomyClient::onCallSucceeded( EconomyMethod::BrowseMarket, const EconomyMarketRequest& request, const EconomyMarketReply& reply )
    {
        if ( reply._result != EconomyResult::Ok )
            return;
        if ( request._cursor.empty() )
            _listListing.clear();
        _listListing.insert( _listListing.end(), reply._listListing.begin(), reply._listListing.end() );
        ++_revision;
    }

    void EconomyClient::onCallSucceeded( EconomyMethod::UseWorkshop, const EconomyWorkshopRequest&, const EconomyWorkshopReply& reply )
    {
        // 잔액보다 먼저 넣는다 — 진화로 생긴 개체의 상태를 아는 채로 잔액을 받아야 지갑을 다시 부르지 않는다
        LedgerItem* const pCached = VectorUtil::findBy<&LedgerItem::_assetID>( _listItem, reply._item._assetID );
        if ( pCached != nullptr )
            pCached->_state = reply._item._state;
        else if ( reply._item._assetID.isEmpty() == false )
            _listItem.push_back( reply._item );
        ++_revision;
        applyChangedBalances( reply._listBalance );
    }

    void EconomyClient::onCallSucceeded( EconomyMethod::Purchase, const EconomyPurchaseRequest&, const EconomyPurchaseReply& reply )
    {
        applyTradeReply( reply );
    }

    void EconomyClient::onCallSucceeded( EconomyMethod::GetHistory, const EconomyHistoryRequest& request, const EconomyHistoryReply& reply )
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

    void EconomyClient::onCallSucceeded( EconomyMethod::RedeemReceipt, const EconomyRedeemRequest&, const EconomyRedeemReply& reply )
    {
        // 지급 응답은 이번 달 결제 금액을 싣지 않는다 — 지갑을 다시 받을 때까지 "모름" 이다
        if ( reply._result == EconomyResult::Ok )
            _monthPaid.reset();
        applyChangedBalances( reply._listBalance );
    }

    void EconomyClient::onCallSucceeded( EconomyMethod::WithdrawPurchase, const EconomyWithdrawRequest&, const EconomyWithdrawReply& reply )
    {
        applyChangedBalances( reply._listBalance );
    }

    SW_GAME_REGISTER_ONLINE_CLIENT( EconomyClient );
} // namespace sw
