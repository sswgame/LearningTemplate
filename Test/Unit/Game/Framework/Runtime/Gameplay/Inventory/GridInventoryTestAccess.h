/**
 * @file GridInventoryTestAccess.h
 * @brief 테스트가 `GridInventory` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/Gameplay/Inventory/GridInventory.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "GridInventoryTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct GridInventoryTestAccess @brief `GridInventory` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GridInventoryTestAccess
    {
        static constexpr const utf8* kPlaceItem = "placeItem";

        static optional<uint32> placeItem( GridInventory& self, const hashed_string& itemID, int32 count, int32 x, int32 y, bool bRotated, int32 quality = 0 ) { return test::ReflectedMethod<optional<uint32>( const hashed_string&, int32, int32, int32, bool, int32 )>::call( self, kPlaceItem, itemID, count, x, y, bRotated, quality ); }
    };
} // namespace sw
