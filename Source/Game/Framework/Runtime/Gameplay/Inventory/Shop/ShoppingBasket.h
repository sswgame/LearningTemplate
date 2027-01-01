/**
 * @file ShoppingBasket.h
 * @brief 진열대에서 집어 계산대에서 치르는 장바구니입니다(레드 데드의 매장 쇼핑, GTA 6 의 것은 2 차 출처).
 * @details 재고의 정본은 `ShopManager` 하나입니다. 바구니는 집은 수만 들고, 진열대에 보이는 수는 재고에서 바구니 몫을 뺀 값입니다. 계산(`checkout`)할 때만 재고 · 돈 · 가방이 바뀝니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/ShopCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Inventory;
    class Wallet;

    /**
     * @class ShoppingBasket
     * @brief 가게 하나에서 집은 물건의 목록입니다.
     */
    REFLECT( DevReflect )
    class SW_GAME_API ShoppingBasket
    {
    public:
        REFLECT_BODY( DevReflect );

        explicit ShoppingBasket( const hashed_string& shopID );

        /** @brief 진열에서 @p count 개를 집습니다. 잠겼거나 진열에 없거나 남은 진열보다 많으면 아무것도 바꾸지 않고 false 입니다. */
        [[nodiscard]] bool pick( const ShopManager& shop, const hashed_string& itemID, int32 count );
        /** @brief 집은 것을 진열에 되돌립니다. 바구니에 그만큼 없으면 false 입니다. */
        [[nodiscard]] bool returnItem( const hashed_string& itemID, int32 count );
        /** @brief 바구니 전체를 계산합니다(`ShopManager::buyCart` — 전부 되거나 그대로). 성공하면 바구니가 빕니다. */
        ShopResult checkout( ShopManager& shop, Wallet& wallet, Inventory& inventory, int64* pOutPaid = nullptr );

        /** @brief 진열대에 보이는 수입니다. 재고에서 바구니 몫을 뺍니다. 무한 재고는 -1, 진열에 없으면 0 입니다. */
        int32                getDisplayedCount( const ShopManager& shop, const hashed_string& itemID ) const;
        int32                getPickedCount( const hashed_string& itemID ) const { return _items.getItemCount( itemID ); }
        const ItemStackList& getItems() const { return _items; }
        const hashed_string& getShopID() const { return _shopID; }

        /** @brief 집은 물건만 씁니다(가게 id 는 만든 쪽의 것). 재고 · 진열과는 대조하지 않는다 — 하루가 지난 바구니도 정상이고 계산이 다시 본다. */
        SW_DECLARE_STATE_IO();

    private:
        ItemStackList _items;
        hashed_string _shopID;
    };
} // namespace sw
