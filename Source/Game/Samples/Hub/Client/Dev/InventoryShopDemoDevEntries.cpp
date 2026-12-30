#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Samples/Hub/Client/InventoryShopDemoComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kInventoryShopField{};
        template <>
        constexpr PrivateField<&InventoryShopDemoComponent::_wallet> kInventoryShopField<struct ShopWallet>{};
        template <>
        constexpr PrivateField<&InventoryShopDemoComponent::_currency> kInventoryShopField<struct ShopCurrency>{};
    } // namespace

    /**
     * @struct InventoryShopDemoDevEntries
     * @brief `InventoryShopDemoComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct InventoryShopDemoDevEntries final : DevEntryExtension<InventoryShopDemoDevEntries, InventoryShopDemoComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Demo.Gold", Tooltip = "Shop currency balance of the inventory shop demo wallet" )
        int64 getGold() const { return kInventoryShopField<ShopWallet>.read( getTarget() ).getBalance( kInventoryShopField<ShopCurrency>.read( getTarget() ) ); }
    };
} // namespace sw

#include "InventoryShopDemoDevEntries.cpp.gen.inl"
