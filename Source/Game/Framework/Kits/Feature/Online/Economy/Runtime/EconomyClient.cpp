#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyClient.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyClientState.h"
#include "Game/Framework/Runtime/Online/Service/OnlineClientFactory.h"

namespace sw
{
    EconomyClient::EconomyClient()
        : _listBalance{}
        , _listStash{}
        , _stashSlotCount{ 0 }
        , _revision{ 0 }
    {
    }

    void EconomyClient::onPush( EconomyMethod::BalanceChanged, const EconomyBalanceChanged& body )
    {
        applyBalances( body._listBalance, EconomyBalanceUpdate::Changed );
    }

    void EconomyClient::onClientAccountChanged( OnlineServiceClient& /*client*/ )
    {
        _listBalance.clear();
        _listStash.clear();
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
        EconomyClientState::applyToWallet( _listBalance, true, inoutWallet );
    }

    int64 EconomyClient::getBalance( string_view assetID ) const
    {
        const LedgerBalance* pBalance = VectorUtil::findIf( _listBalance, [assetID]( const LedgerBalance& balance )
        { return balance._assetID.getText() == assetID; } );
        return pBalance != nullptr ? pBalance->_amount : 0;
    }

    void EconomyClient::applyChangedBalances( const vector<LedgerBalance>& listBalance )
    {
        if ( listBalance.empty() == false )
            applyBalances( listBalance, EconomyBalanceUpdate::Changed );
    }

    void EconomyClient::onCallSucceeded( EconomyMethod::GetWallet, const OnlineNoBody&, const EconomyWalletReply& reply )
    {
        applyBalances( reply._listBalance, EconomyBalanceUpdate::Snapshot ); // 지갑 응답은 전체 스냅샷이다
    }

    void EconomyClient::onCallSucceeded( EconomyMethod::Purchase, const EconomyPurchaseRequest&, const EconomyPurchaseReply& reply )
    {
        applyChangedBalances( reply._listBalance );
    }

    void EconomyClient::onCallSucceeded( EconomyMethod::RedeemReceipt, const EconomyRedeemRequest&, const EconomyRedeemReply& reply )
    {
        applyChangedBalances( reply._listBalance );
    }

    void EconomyClient::onCallSucceeded( EconomyMethod::WithdrawPurchase, const EconomyWithdrawRequest&, const EconomyWithdrawReply& reply )
    {
        applyChangedBalances( reply._listBalance );
    }
} // namespace sw

namespace sw
{
    SW_REGISTER_ONLINE_CLIENT( EconomyClient );
} // namespace sw
