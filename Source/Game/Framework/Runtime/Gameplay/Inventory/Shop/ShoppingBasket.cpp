#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/ShoppingBasket.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"

namespace sw
{
    ShoppingBasket::ShoppingBasket( const hashed_string& shopID )
        : _items{}
        , _shopID{ shopID }
    {
    }

    bool ShoppingBasket::pick( const ShopManager& shop, const hashed_string& itemID, int32 count )
    {
        const int32 displayed = getDisplayedCount( shop, itemID );
        const bool  bEnough   = ShopStockDef::isFiniteStock( displayed ) == false || count <= displayed;
        const bool  bPickable = count > 0 && bEnough;
        if ( bPickable == false || shop.isOnDisplay( _shopID, itemID ) == false )
            return false;
        return _items.addItem( itemID, count );
    }

    bool ShoppingBasket::returnItem( const hashed_string& itemID, int32 count )
    {
        return _items.removeItem( itemID, count );
    }

    ShopResult ShoppingBasket::checkout( ShopManager& shop, Wallet& wallet, Inventory& inventory, int64* pOutPaid )
    {
        vector<ShopCartLine> listLine;
        for ( const ItemStack& stack : _items.getItems() )
        {
            listLine.push_back( ShopCartLine{ stack._itemID, stack._count } );
        }
        const ShopResult result = shop.buyCart( _shopID, listLine, wallet, inventory, pOutPaid );
        if ( result == ShopResult::Ok )
            _items.clear();
        return result;
    }

    int32 ShoppingBasket::getDisplayedCount( const ShopManager& shop, const hashed_string& itemID ) const
    {
        if ( shop.isOnDisplay( _shopID, itemID ) == false )
            return 0;
        const int32 stockCount = shop.getStockCount( _shopID, itemID );
        if ( ShopStockDef::isFiniteStock( stockCount ) == false )
            return stockCount;
        const int32 left = stockCount - _items.getItemCount( itemID );
        return left > 0 ? left : 0;
    }

    void ShoppingBasket::serializeState( StateIO& io )
    {
        io.value( _items );
    }
} // namespace sw
