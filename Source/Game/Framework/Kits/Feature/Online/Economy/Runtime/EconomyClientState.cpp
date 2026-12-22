#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyClientState.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Wallet.h"

namespace sw
{
    namespace
    {
        struct EconomyClientStateInternal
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

            /** @brief 원장 잔액 가운데 @p findName 이 이름을 내는 것의 이름들입니다. 이름을 한 번만 만들어(hashed_string 은 만들 때마다 이름 표를 찾는다) 보유 항목마다 견준다. */
            static vector<hashed_string> collectNames( const vector<LedgerBalance>& listBalance, optional<hashed_string> ( *findName )( const LedgerAssetID& ) )
            {
                vector<hashed_string> listName;
                listName.reserve( listBalance.size() );
                for ( const LedgerBalance& balance : listBalance )
                {
                    const optional<hashed_string> listedName = findName( balance._assetID );
                    if ( listedName.has_value() )
                        listName.push_back( *listedName );
                }
                return listName;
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
    void EconomyClientState::applyToWallet( const vector<LedgerBalance>& listBalance, bool bSnapshot, Wallet& inoutWallet )
    {
        for ( const LedgerBalance& balance : listBalance )
        {
            const optional<hashed_string> currency = EconomyClientStateInternal::findCurrencyName( balance._assetID );
            if ( currency.has_value() )
                EconomyClientStateInternal::setWalletBalance( inoutWallet, *currency, balance._amount );
        }
        if ( bSnapshot == false )
            return;
        const vector<WalletBalance> listWallet = inoutWallet.getBalances(); // 아래에서 바꾸므로 복사한다
        const vector<hashed_string> listListed = EconomyClientStateInternal::collectNames( listBalance, &EconomyClientStateInternal::findCurrencyName );
        for ( const WalletBalance& walletBalance : listWallet )
        {
            const bool bListed = VectorUtil::contains( listListed, walletBalance._currency );
            if ( bListed == false && walletBalance._amount != 0 )
                EconomyClientStateInternal::setWalletBalance( inoutWallet, walletBalance._currency, 0 );
        }
    }

    int32 EconomyClientState::applyToInventory( const vector<LedgerBalance>& listBalance, bool bSnapshot, Inventory& inoutInventory )
    {
        // 스냅샷이면 원장에 없는 아이템을 먼저 뺀다. 빈 슬롯이 생긴 뒤에 넣어야 슬롯이 모자라지 않는다.
        if ( bSnapshot )
        {
            vector<hashed_string> listHeld;
            for ( int32 slot = 0; slot < inoutInventory.getSlotCount(); ++slot )
            {
                const InventorySlot& held = inoutInventory.getSlot( slot );
                if ( held.isEmpty() == false )
                    VectorUtil::addUnique( listHeld, held._itemID );
            }
            const vector<hashed_string> listListed = EconomyClientStateInternal::collectNames( listBalance, &EconomyClientStateInternal::findItemName );
            for ( const hashed_string& itemID : listHeld )
            {
                if ( VectorUtil::contains( listListed, itemID ) )
                    continue;
                [[maybe_unused]] const bool bRemoved = inoutInventory.consumeItem( itemID, inoutInventory.getItemCount( itemID ) );
                SW_ASSERT( bRemoved ); // 가진 개수를 그대로 빼므로 항상 성공한다
            }
        }
        int32 overflowCount = 0;
        for ( const LedgerBalance& balance : listBalance )
        {
            const optional<hashed_string> foundItemID = EconomyClientStateInternal::findItemName( balance._assetID );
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
                [[maybe_unused]] const bool bRemoved = inoutInventory.consumeItem( itemID, static_cast<int32>( current - target ) );
                SW_ASSERT( bRemoved ); // 가진 개수보다 적게 빼므로 항상 성공한다
            }
        }
        return overflowCount;
    }
} // namespace sw
