/**
 * @file AppearanceDatabaseTestAccess.h
 * @brief 테스트가 `AppearanceDatabase` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "AppearanceDatabaseTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AppearanceDatabaseTestAccess @brief `AppearanceDatabase` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AppearanceDatabaseTestAccess
    {
        static constexpr const utf8* kFinishLoad = "finishLoad";

        static bool finishLoad( AppearanceDatabase& self, const ItemCatalog& itemCatalog, const vector<hashed_string>* pListKnownBodyRegion = nullptr ) { return test::ReflectedMethod<bool( const ItemCatalog&, const vector<hashed_string>* )>::call( self, kFinishLoad, itemCatalog, pListKnownBodyRegion ); }
    };
} // namespace sw
