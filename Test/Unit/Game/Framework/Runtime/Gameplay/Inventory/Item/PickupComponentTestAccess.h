/**
 * @file PickupComponentTestAccess.h
 * @brief 테스트가 `PickupComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Item/PickupComponent.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "PickupComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct PickupComponentTestAccess @brief `PickupComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PickupComponentTestAccess
    {
        static constexpr const utf8* kSetItem = "setItem";
        static constexpr const utf8* kGiveTo = "giveTo";

        static void setItem( PickupComponent& self, const InventorySlot& item ) { test::ReflectedMethod<void( const InventorySlot& )>::call( self, kSetItem, item ); }
        static bool giveTo( PickupComponent& self, const GameObject& target ) { return test::ReflectedMethod<bool( const GameObject& )>::call( self, kGiveTo, target ); }
    };
} // namespace sw
