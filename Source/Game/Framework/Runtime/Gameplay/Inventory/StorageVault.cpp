#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/StorageVault.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Wallet.h"

namespace sw
{
    StorageVault::StorageVault( const ItemCatalog& catalog, const StorageVaultDesc& desc )
        : _listTab{}
        , _desc{ desc }
        , _pCatalog{ &catalog }
    {
        _listTab.push_back( Inventory{ catalog, desc._slotsPerTab } );
    }

    bool StorageVault::placePiece( vector<Inventory>& inoutListTab, const InventorySlot& piece )
    {
        for ( Inventory& tab : inoutListTab )
        {
            if ( tab.addStack( piece ) )
                return true;
        }
        return false;
    }

    StorageResult StorageVault::deposit( Inventory& bag, int32 bagSlot, int32 count )
    {
        const InventorySlot* pSlot      = bag.findFilledSlot( bagSlot );
        const bool           bNotEnough = pSlot == nullptr || pSlot->_count < count;
        if ( count <= 0 || bNotEnough )
            return StorageResult::NotOwned;
        if ( pSlot->isServerItem() )
            return StorageResult::NotOwned; // 서버 개체의 창고는 서버 창고뿐이다 — 옮기면 다음 지갑 반영이 가방에 되살린다
        InventorySlot piece = *pSlot;
        piece._count        = count;
        if ( placePiece( _listTab, piece ) == false )
            return StorageResult::NoRoom;
        (void)bag.takeFromSlot( bagSlot, count ); // 위에서 그 칸의 수를 확인했다
        return StorageResult::Ok;
    }

    StorageResult StorageVault::withdraw( Inventory& bag, int32 tab, int32 slot, int32 count )
    {
        if ( VectorUtil::isValidIndex( _listTab, tab ) == false )
            return StorageResult::NotOwned;
        Inventory&           source     = _listTab[static_cast<size_t>( tab )];
        const InventorySlot* pSlot      = source.findFilledSlot( slot );
        const bool           bNotEnough = pSlot == nullptr || pSlot->_count < count;
        if ( count <= 0 || bNotEnough )
            return StorageResult::NotOwned;
        InventorySlot piece = *pSlot;
        piece._count        = count;
        if ( bag.addStack( piece ) == false )
            return StorageResult::NoRoom;
        (void)source.takeFromSlot( slot, count );
        return StorageResult::Ok;
    }

    StorageResult StorageVault::receive( const vector<InventorySlot>& listPiece )
    {
        vector<Inventory> listTrial = _listTab;
        for ( const InventorySlot& piece : listPiece )
        {
            if ( placePiece( listTrial, piece ) == false )
                return StorageResult::NoRoom;
        }
        _listTab = std::move( listTrial );
        return StorageResult::Ok;
    }

    StorageResult StorageVault::buyTab( Wallet& wallet )
    {
        if ( getTabCount() >= _desc._maxTabs )
            return StorageResult::TabLimit;
        if ( _desc._tabPrice > 0 && wallet.trySpend( _desc._currency, _desc._tabPrice ) == false )
            return StorageResult::NotEnoughMoney;
        _listTab.push_back( Inventory{ *_pCatalog, _desc._slotsPerTab } );
        return StorageResult::Ok;
    }

    int32 StorageVault::getItemCount( const hashed_string& itemID ) const
    {
        int32 count = 0;
        for ( const Inventory& tab : _listTab )
        {
            count += tab.getItemCount( itemID );
        }
        return count;
    }

    void StorageVault::serializeState( StateIO& io )
    {
        io.header( kStateFormat );
        uint32 tabCount = static_cast<uint32>( _listTab.size() );
        io.count( Inventory::kSlotStateMinBytes, tabCount );
        // 설정이 줄어든 뒤의 저장도 탭을 버리지 않는다 — 산 탭은 플레이어의 것이다
        if ( io.check( 0 < tabCount ) == false || io.isOk() == false )
            return;
        if ( io.isReading() )
        {
            _listTab.clear();
            for ( uint32 tabIndex = 0; tabIndex < tabCount; ++tabIndex )
            {
                _listTab.push_back( Inventory{ *_pCatalog, _desc._slotsPerTab } );
            }
        }
        for ( Inventory& tab : _listTab )
        {
            tab.serializeState( io );
            if ( io.isOk() == false )
                return;
        }
    }
} // namespace sw
