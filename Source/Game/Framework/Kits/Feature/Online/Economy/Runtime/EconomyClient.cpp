#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyClient.h"

#include "Core/Registry/RegistrationList.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyMirror.h"
#include "Game/Framework/Runtime/Online/Service/OnlineClientFactory.h"

namespace sw
{
    EconomyClient::EconomyClient()
        : _listBalance{}
        , _revision{ 0 }
    {
    }

    void EconomyClient::onPush( EconomyMethod::BalanceChanged, const EconomyBalanceChanged& body )
    {
        applyBalances( body._listBalance, EconomyBalanceUpdate::Changed );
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
                LedgerBalance* pCached = nullptr;
                for ( LedgerBalance& cached : _listBalance )
                {
                    if ( cached._assetID == balance._assetID )
                        pCached = &cached;
                }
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
        EconomyMirror::applyToWallet( _listBalance, true, inoutWallet );
    }

    int64 EconomyClient::getBalance( string_view assetID ) const
    {
        for ( const LedgerBalance& balance : _listBalance )
        {
            if ( balance._assetID.getText() == assetID )
                return balance._amount;
        }
        return 0;
    }

    void EconomyClient::onCallSucceeded( EconomyMethod::GetWallet, const OnlineNoBody& request, const EconomyWalletReply& reply )
    {
        (void)request;
        applyBalances( reply._listBalance, EconomyBalanceUpdate::Snapshot ); // 지갑 응답은 전체 스냅샷이다
    }

    void EconomyClient::onCallSucceeded( EconomyMethod::Purchase, const EconomyPurchaseRequest& request, const EconomyPurchaseReply& reply )
    {
        (void)request;
        if ( reply._listBalance.empty() == false )
            applyBalances( reply._listBalance, EconomyBalanceUpdate::Changed );
    }

    void EconomyClient::onCallSucceeded( EconomyMethod::RedeemReceipt, const EconomyRedeemRequest& request, const EconomyRedeemReply& reply )
    {
        (void)request;
        if ( reply._listBalance.empty() == false )
            applyBalances( reply._listBalance, EconomyBalanceUpdate::Changed );
    }

    void EconomyClient::onCallSucceeded( EconomyMethod::WithdrawPurchase, const EconomyWithdrawRequest& request, const EconomyWithdrawReply& reply )
    {
        (void)request;
        if ( reply._listBalance.empty() == false )
            applyBalances( reply._listBalance, EconomyBalanceUpdate::Changed );
    }
} // namespace sw

namespace sw
{
    SW_REGISTER_ONLINE_CLIENT( EconomyClient );
} // namespace sw
