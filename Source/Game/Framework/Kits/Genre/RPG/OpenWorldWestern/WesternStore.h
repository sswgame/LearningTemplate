/**
 * @file WesternStore.h
 * @brief 마을 가게에서 집고 · 계산하고 · 들고 나가 말에 싣는 규칙입니다(레드 데드 2 의 매장 쇼핑 · 말 짐, GTA 6 의 바로 입어 보기).
 * @details 재고의 정본은 `ShopManager` 하나입니다. 진열대 · 계산대 · 몸 · 말의 메시는 여기서 낸 목록(`computeShelf` · 바구니 · `computeWorn` · `getLoadedItems`)만 그립니다.
 *          분류가 카탈로그의 시술 분류(`WesternStoreDef::_listStyleCategory`)인 아이템은 시술이라 분류마다 하나만 걸치고, 짐으로 싣지 않으며, 계산 없이 나가면 훔치지 못하고 원래대로 돌아옵니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternOutlaw.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/ShopCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/ShoppingBasket.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Inventory;
    class ItemCatalog;
    class Wallet;
    struct WesternStoreDef;

    /**
     * @class WesternStore
     * @brief 가게 하나와 플레이어 한 명의 장바구니 · 짐입니다. 지갑 · 가방은 빌려 씁니다.
     */
    REFLECT( DevReflect )
    class SW_KIT_API WesternStore
    {
    public:
        REFLECT_BODY( DevReflect );
        static constexpr int32 kMaxLoadedCount = 6; ///< 말 한 마리에 싣는 짐 수

        /** @brief @p rules(`WesternCatalog::findStore`)와 카탈로그 · 지갑 · 가방은 가게보다 오래 살아야 합니다. */
        WesternStore( const WesternStoreDef& rules, const ShopCatalog& shopCatalog, const ItemCatalog& itemCatalog, const hashed_string& shopID, Wallet& wallet, Inventory& inventory );

        /** @brief 가게가 열렸는지입니다(카탈로그에 그 가게가 있고 진열이 되팔기 차익을 내지 않는다). */
        bool isOpenable() const { return _shop.findRuntime( _basket.getShopID() ) != nullptr; }
        /** @brief 다시 읽힌 카탈로그로 가게를 새로 엽니다. 상태를 읽기 전에 부릅니다(재고는 읽는 상태가 덮는다). */
        void relink( const WesternStoreDef& rules, const ShopCatalog& shopCatalog, const ItemCatalog& itemCatalog );

        /** @brief 행동 자리의 가게 행동(`PickGoods` · `ReturnGoods` · `Checkout` · `Cargo`)을 합니다. 가게 행동이 아니거나 거절되면 false 입니다. 게임은 `WesternOutlaw::performInteraction` 를 거쳐 부른다(갇힘 제한이 거기 있다). */
        [[nodiscard]] bool performInteraction( WesternInteractionType type, const hashed_string& itemID );
        /** @brief 계산하지 않고 가게를 나갑니다. 물건은 값 없이 재고에서 빠져 손에 들리고, 시술은 원래대로 돌아옵니다. 훔친 물건이 있으면 true 입니다. */
        [[nodiscard]] bool takeUnpaid();
        /** @brief 가게 주인이 손님을 받는지입니다. 받지 않으면 계산이 거절됩니다(주인의 기분이 정본이라 저장하지 않는다). */
        void setServing( bool bServing ) { _bServing = bServing ? SW_TRUE : SW_FALSE; }
        /** @brief 하루를 넘깁니다(재입고). */
        void advanceDay();

        /** @brief 계산대에서 마지막으로 받은 답입니다. */
        ShopResult           getLastResult() const { return _lastResult; }
        const ItemStackList& getBasketItems() const { return _basket.getItems(); }
        const ItemStackList& getLoadedItems() const { return _loaded; }
        /** @brief `Cargo` 행동이 할 일이 있는지입니다 — 든 짐이 남은 자리에 들어가거나, 든 것이 없고 실은 것이 있다. */
        bool canToggleCargo() const
        {
            return _carried.isEmpty() ? _loaded.isEmpty() == false : _loaded.getTotalCount() + _carried.getTotalCount() <= kMaxLoadedCount;
        }
        /** @brief 진열대에 그릴 목록입니다. 무한 재고(시술)는 1 입니다. */
        void computeShelf( ItemStackList& outItems ) const;
        /** @brief 몸에 그릴 목록입니다 — 든 물건 · 받은 시술 · 걸쳐 보는 바구니 물건, 든 것이 있으면 봉투(`WesternStoreDef::_bagItem`). */
        void computeWorn( ItemStackList& outItems ) const;

        SW_DECLARE_STATE_IO();

    private:
        bool pick( const hashed_string& itemID );
        bool returnAll();
        bool checkout();
        bool toggleCargo();
        bool isStyle( const hashed_string& itemID ) const;
        /** @brief @p inoutItems 에서 @p itemID 와 같은 시술 분류를 뺍니다. 시술이 아니면 그대로 둡니다. */
        void dropSameStyle( const hashed_string& itemID, ItemStackList& inoutItems ) const;
        /** @brief 진열대에 보이는 수입니다(`ShoppingBasket::getDisplayedCount` — 무한 재고는 -1). */
        FUNCTION( TestCallable )
        int32 getShelfCount( const hashed_string& itemID ) const { return _basket.getDisplayedCount( _shop, itemID ); }

    private:
        ShopManager            _shop;
        ShoppingBasket         _basket;
        ItemStackList          _carried; ///< 계산했거나 들고 나온, 손 · 몸의 짐
        ItemStackList          _loaded;  ///< 말에 실은 짐
        ItemStackList          _styles;  ///< 값을 치른 시술
        const WesternStoreDef* _pRules;
        const ShopCatalog*     _pShopCatalog;
        const ItemCatalog*     _pItemCatalog;
        Wallet*                _pWallet;
        Inventory*             _pInventory;
        ShopResult             _lastResult;
        uint8                  _bServing;
    };
} // namespace sw
