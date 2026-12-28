#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/StorageVault.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"

namespace sw
{
    StorageVault::StorageVault( const ItemCatalog& catalog, const StorageVaultDesc& desc )
        : _tabs{}
        , _desc{ desc }
        , _pCatalog{ &catalog }
    {
        _tabs.push_back( Inventory{ catalog, desc._slotsPerTab } );
    }

    bool StorageVault::placePiece( vector<Inventory>& inoutTabs, const InventorySlot& piece )
    {
        for ( Inventory& tab : inoutTabs )
        {
            if ( tab.addStack( piece ) )
                return true;
        }
        return false;
    }

    StorageResult StorageVault::deposit( Inventory& bag, int32 bagSlot, int32 count )
    {
        const InventorySlot* pSlot = bag.findSlotWithCount( bagSlot, count );
        if ( pSlot == nullptr )
            return StorageResult::NotOwned;
        if ( pSlot->isServerItem() )
            return StorageResult::NotOwned; // 서버 개체의 창고는 서버 창고뿐이다 — 옮기면 다음 지갑 반영이 가방에 되살린다
        InventorySlot piece = *pSlot;
        piece._count        = count;
        if ( placePiece( _tabs, piece ) == false )
            return StorageResult::NoRoom;
        (void)bag.takeFromSlot( bagSlot, count ); // 위에서 그 칸의 수를 확인했다
        return StorageResult::Ok;
    }

    StorageResult StorageVault::withdraw( Inventory& bag, int32 tab, int32 slot, int32 count )
    {
        if ( VectorUtil::isValidIndex( _tabs, tab ) == false )
            return StorageResult::NotOwned;
        Inventory&           source = _tabs[static_cast<size_t>( tab )];
        const InventorySlot* pSlot  = source.findSlotWithCount( slot, count );
        if ( pSlot == nullptr )
            return StorageResult::NotOwned;
        InventorySlot piece = *pSlot;
        piece._count        = count;
        if ( bag.addStack( piece ) == false )
            return StorageResult::NoRoom;
        (void)source.takeFromSlot( slot, count );
        return StorageResult::Ok;
    }

    StorageResult StorageVault::receive( const vector<InventorySlot>& pieces )
    {
        vector<Inventory> trials = _tabs;
        for ( const InventorySlot& piece : pieces )
        {
            if ( placePiece( trials, piece ) == false )
                return StorageResult::NoRoom;
        }
        _tabs = std::move( trials );
        return StorageResult::Ok;
    }

    StorageResult StorageVault::buyTab( Wallet& wallet )
    {
        if ( getTabCount() >= _desc._maxTabs )
            return StorageResult::TabLimit;
        if ( _desc._tabPrice > 0 && wallet.trySpend( _desc._currency, _desc._tabPrice ) == false )
            return StorageResult::NotEnoughMoney;
        _tabs.push_back( Inventory{ *_pCatalog, _desc._slotsPerTab } );
        return StorageResult::Ok;
    }

    int32 StorageVault::getItemCount( const hashed_string& itemID ) const
    {
        int32 count = 0;
        for ( const Inventory& tab : _tabs )
        {
            count += tab.getItemCount( itemID );
        }
        return count;
    }

    void StorageVault::serializeState( StateIO& io )
    {
        io.header( kStateFormat );
        uint32 tabCount = static_cast<uint32>( _tabs.size() );
        io.serializeCount( Inventory::kSlotStateMinBytes, tabCount );
        // 설정이 줄어든 뒤의 저장도 탭을 버리지 않는다 — 산 탭은 플레이어의 것이다
        if ( io.validate( 0 < tabCount ) == false || io.isOk() == false )
            return;
        if ( io.isReading() )
        {
            _tabs.clear();
            for ( uint32 tabIndex = 0; tabIndex < tabCount; ++tabIndex )
            {
                _tabs.push_back( Inventory{ *_pCatalog, _desc._slotsPerTab } );
            }
        }
        for ( Inventory& tab : _tabs )
        {
            tab.serializeState( io );
            if ( io.isOk() == false )
                return;
        }
    }
} // namespace sw
