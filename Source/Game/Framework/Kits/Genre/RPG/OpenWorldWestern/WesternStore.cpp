#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternStore.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Wallet.h"

namespace sw
{
    namespace
    {
        struct WesternStoreInternal
        {
            static void addAll( const ItemStackList& from, ItemStackList& to )
            {
                for ( const ItemStack& stack : from.getItems() )
                {
                    (void)to.addItem( stack._itemID, stack._count );
                }
            }
        };
    } // namespace

    WesternStore::WesternStore( const WesternStoreDef& rules, const ShopCatalog& shopCatalog, const ItemCatalog& itemCatalog, const hashed_string& shopID, Wallet& wallet, Inventory& inventory )
        : _shop{ shopCatalog, itemCatalog }
        , _basket{ shopID }
        , _carried{}
        , _loaded{}
        , _styles{}
        , _pRules{ &rules }
        , _pShopCatalog{ &shopCatalog }
        , _pItemCatalog{ &itemCatalog }
        , _pWallet{ &wallet }
        , _pInventory{ &inventory }
        , _lastResult{ ShopResult::Ok }
        , _bServing{ SW_TRUE }
    {
    }

    void WesternStore::relink( const WesternStoreDef& rules, const ShopCatalog& shopCatalog, const ItemCatalog& itemCatalog )
    {
        _shop         = ShopManager{ shopCatalog, itemCatalog };
        _pRules       = &rules;
        _pShopCatalog = &shopCatalog;
        _pItemCatalog = &itemCatalog;
    }

    bool WesternStore::performInteraction( WesternInteractionKind kind, const hashed_string& itemID )
    {
        switch ( kind )
        {
            case WesternInteractionKind::PickGoods:
                return pick( itemID );
            case WesternInteractionKind::ReturnGoods:
                return returnAll();
            case WesternInteractionKind::Checkout:
                return checkout();
            case WesternInteractionKind::Cargo:
                return toggleCargo();
            case WesternInteractionKind::Crime:
            case WesternInteractionKind::HonorAction:
            case WesternInteractionKind::Hunt:
            case WesternInteractionKind::Skin:
            case WesternInteractionKind::SellPelts:
            case WesternInteractionKind::PayBounty:
            case WesternInteractionKind::Eat:
            case WesternInteractionKind::ChangeClothes:
            case WesternInteractionKind::SellCarcasses:
            case WesternInteractionKind::SilenceWitness:
            case WesternInteractionKind::Surrender:
            case WesternInteractionKind::ServeSentence:
            case WesternInteractionKind::PayBail:
            case WesternInteractionKind::Escape:
            case WesternInteractionKind::CleanWeapon:
            case WesternInteractionKind::BuyProperty:
                return false;
        }
        return false;
    }

    bool WesternStore::isStyle( const hashed_string& itemID ) const
    {
        const ItemDef* pDef = _pItemCatalog->find( itemID );
        return pDef != nullptr && VectorUtil::contains( _pRules->_listStyleCategory, pDef->_category );
    }

    void WesternStore::dropSameStyle( const hashed_string& itemID, ItemStackList& inoutItems ) const
    {
        if ( isStyle( itemID ) == false )
            return;
        const hashed_string category = _pItemCatalog->find( itemID )->_category;
        const ItemStackList before   = inoutItems;
        for ( const ItemStack& stack : before.getItems() )
        {
            const ItemDef* pOther = _pItemCatalog->find( stack._itemID );
            if ( pOther != nullptr && pOther->_category == category )
                (void)inoutItems.removeItem( stack._itemID, stack._count );
        }
    }

    bool WesternStore::pick( const hashed_string& itemID )
    {
        const ItemStackList before = _basket.getItems();
        if ( _basket.pick( _shop, itemID, 1 ) == false )
            return false;
        // 걸쳐 보던 같은 분류의 시술은 새로 고른 것으로 바꾼다
        ItemStackList kept = before;
        dropSameStyle( itemID, kept );
        for ( const ItemStack& stack : before.getItems() )
        {
            if ( kept.getItemCount( stack._itemID ) == 0 )
                (void)_basket.returnItem( stack._itemID, stack._count );
        }
        return true;
    }

    bool WesternStore::returnAll()
    {
        if ( _basket.getItems().isEmpty() )
            return false;
        _basket = ShoppingBasket{ _basket.getShopID() };
        return true;
    }

    bool WesternStore::checkout()
    {
        const ItemStackList picked = _basket.getItems();
        if ( picked.isEmpty() || _bServing == SW_FALSE )
            return false;
        _lastResult = _basket.checkout( _shop, *_pWallet, *_pInventory );
        if ( _lastResult != ShopResult::Ok )
            return false;
        for ( const ItemStack& stack : picked.getItems() )
        {
            if ( isStyle( stack._itemID ) )
            {
                dropSameStyle( stack._itemID, _styles );
                (void)_styles.addItem( stack._itemID, stack._count );
                continue;
            }
            (void)_carried.addItem( stack._itemID, stack._count );
        }
        return true;
    }

    bool WesternStore::toggleCargo()
    {
        if ( canToggleCargo() == false )
            return false;
        if ( _carried.isEmpty() )
        {
            _carried = _loaded;
            _loaded.clear();
            return true;
        }
        WesternStoreInternal::addAll( _carried, _loaded );
        _carried.clear();
        return true;
    }

    bool WesternStore::takeUnpaid()
    {
        ItemStackList stolen;
        for ( const ItemStack& stack : _basket.getItems().getItems() )
        {
            if ( isStyle( stack._itemID ) == false )
                (void)stolen.addItem( stack._itemID, stack._count );
        }
        _basket = ShoppingBasket{ _basket.getShopID() };
        if ( stolen.isEmpty() || _shop.takeStock( _basket.getShopID(), stolen ) == false )
            return false;
        for ( const ItemStack& stack : stolen.getItems() )
        {
            (void)_pInventory->addItem( stack._itemID, stack._count ); // 가방이 차면 손에만 든다
        }
        WesternStoreInternal::addAll( stolen, _carried );
        return true;
    }

    void WesternStore::advanceDay()
    {
        _shop.advanceDay();
        vector<ShopEvent> listEvent; // 재입고 알림은 진열 메시가 대신한다 — 버퍼만 비운다
        _shop.pollEvents( listEvent );
    }

    void WesternStore::computeShelf( ItemStackList& outItems ) const
    {
        outItems.clear();
        const ShopDef* pShop = _pShopCatalog->find( _basket.getShopID() );
        if ( pShop == nullptr )
            return;
        for ( const ShopStockDef& stock : pShop->_listStock )
        {
            const int32 count = getShelfCount( stock._itemID.key() );
            if ( count != 0 )
                (void)outItems.addItem( stock._itemID.key(), count < 0 ? 1 : count );
        }
    }

    void WesternStore::computeWorn( ItemStackList& outItems ) const
    {
        outItems = _carried;
        if ( _carried.isEmpty() == false )
            (void)outItems.addItem( _pRules->_bagItem, 1 );
        ItemStackList styles = _styles;
        for ( const ItemStack& stack : _basket.getItems().getItems() )
        {
            dropSameStyle( stack._itemID, styles ); // 걸쳐 보는 시술이 받은 시술을 가린다
            (void)outItems.addItem( stack._itemID, stack._count );
        }
        WesternStoreInternal::addAll( styles, outItems );
    }

    void WesternStore::serializeState( StateIO& io )
    {
        io.value( _shop );
        io.value( _basket );
        io.value( _carried );
        io.value( _loaded );
        io.value( _styles );
    }
} // namespace sw
