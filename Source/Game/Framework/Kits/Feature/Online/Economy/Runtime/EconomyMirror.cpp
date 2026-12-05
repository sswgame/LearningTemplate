#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyMirror.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Wallet.h"

namespace sw
{
    namespace
    {
        struct EconomyMirrorInternal
        {
            /** @brief 화폐면 지갑 통화 이름, 아니면 비어 있습니다. */
            [[nodiscard]] static optional<hashed_string> findCurrencyName( const LedgerAssetID& assetID )
            {
                if ( assetID.getKind() != LedgerAssetKind::Currency )
                    return nullopt;
                return hashed_string( assetID.getName() );
            }

            /** @brief 아이템이나 인스턴스 아이템이면 아이템 id, 아니면 비어 있습니다. */
            [[nodiscard]] static optional<hashed_string> findItemName( const LedgerAssetID& assetID )
            {
                const LedgerAssetKind kind = assetID.getKind();
                if ( kind != LedgerAssetKind::Item && kind != LedgerAssetKind::ItemInstance )
                    return nullopt;
                return hashed_string( assetID.getName() );
            }

            static bool isListed( const vector<LedgerBalance>& listBalance, optional<hashed_string> ( *findName )( const LedgerAssetID& ), const hashed_string& name )
            {
                for ( const LedgerBalance& balance : listBalance )
                {
                    const optional<hashed_string> listedName = findName( balance._assetID );
                    if ( listedName.has_value() && *listedName == name )
                        return true;
                }
                return false;
            }

            static void setWalletBalance( Wallet& inoutWallet, const hashed_string& currency, int64 target )
            {
                const int64 current = inoutWallet.getBalance( currency );
                if ( target > current )
                    inoutWallet.add( currency, target - current );
                else if ( target < current )
                    inoutWallet.charge( currency, current - target ); // 빚(음수)까지 그대로 맞춘다. 원장이 원본이기 때문이다
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    void EconomyMirror::applyToWallet( const vector<LedgerBalance>& listBalance, bool bSnapshot, Wallet& inoutWallet )
    {
        for ( const LedgerBalance& balance : listBalance )
        {
            const optional<hashed_string> currency = EconomyMirrorInternal::findCurrencyName( balance._assetID );
            if ( currency.has_value() )
                EconomyMirrorInternal::setWalletBalance( inoutWallet, *currency, balance._amount );
        }
        if ( bSnapshot == false )
            return;
        const vector<WalletBalance> listWallet = inoutWallet.getBalances(); // 아래에서 바꾸므로 복사한다
        for ( const WalletBalance& walletBalance : listWallet )
        {
            const bool bListed = EconomyMirrorInternal::isListed( listBalance, &EconomyMirrorInternal::findCurrencyName, walletBalance._currency );
            if ( bListed == false && walletBalance._amount != 0 )
                EconomyMirrorInternal::setWalletBalance( inoutWallet, walletBalance._currency, 0 );
        }
    }

    int32 EconomyMirror::applyToInventory( const vector<LedgerBalance>& listBalance, bool bSnapshot, Inventory& inoutInventory )
    {
        // 스냅샷이면 원장에 없는 아이템을 먼저 뺀다. 빈 슬롯이 생긴 뒤에 넣어야 슬롯이 모자라지 않는다.
        if ( bSnapshot )
        {
            vector<hashed_string> listHeld;
            for ( int32 slot = 0; slot < inoutInventory.getSlotCount(); ++slot )
            {
                const InventorySlot& held = inoutInventory.getSlot( slot );
                if ( held.isEmpty() == false && VectorUtil::contains( listHeld, held._itemID ) == false )
                    listHeld.push_back( held._itemID );
            }
            for ( const hashed_string& itemID : listHeld )
            {
                if ( EconomyMirrorInternal::isListed( listBalance, &EconomyMirrorInternal::findItemName, itemID ) )
                    continue;
                const bool bRemoved = inoutInventory.consumeItem( itemID, inoutInventory.getItemCount( itemID ) );
                SW_ASSERT( bRemoved ); // 가진 개수를 그대로 빼므로 항상 성공한다
                (void)bRemoved;
            }
        }
        int32 overflowCount = 0;
        for ( const LedgerBalance& balance : listBalance )
        {
            const optional<hashed_string> foundItemID = EconomyMirrorInternal::findItemName( balance._assetID );
            if ( foundItemID.has_value() == false )
                continue;
            const hashed_string& itemID  = *foundItemID;
            const int64          target  = balance._amount > 0 ? balance._amount : 0; // 아이템의 빚은 0으로 반영한다
            const int64          current = inoutInventory.getItemCount( itemID );
            if ( target > current )
            {
                const int32 wanted = static_cast<int32>( target - current );
                overflowCount += wanted - inoutInventory.addItem( itemID, wanted );
            }
            else if ( target < current )
            {
                const bool bRemoved = inoutInventory.consumeItem( itemID, static_cast<int32>( current - target ) );
                SW_ASSERT( bRemoved ); // 가진 개수보다 적게 빼므로 항상 성공한다
                (void)bRemoved;
            }
        }
        return overflowCount;
    }
} // namespace sw
