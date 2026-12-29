/**
 * @file ModuleCatalogTestAccess.h
 * @brief 테스트가 `ModuleCatalog` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/System/Module/ModuleCatalog.h"

#if defined( SW_SHIPPING )
    #error "ModuleCatalogTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ModuleCatalogTestAccess @brief `ModuleCatalog` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ModuleCatalogTestAccess
    {
        static size_t getManifestCount( const ModuleCatalog& self ) { return self._listManifest.size(); }
    };
} // namespace sw
