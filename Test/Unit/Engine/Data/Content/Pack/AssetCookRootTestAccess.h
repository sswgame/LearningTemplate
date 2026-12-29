/**
 * @file AssetCookRootTestAccess.h
 * @brief 테스트가 `AssetCookRoot` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Data/Content/Pack/AssetCookRoot.h"

#if defined( SW_SHIPPING )
    #error "AssetCookRootTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AssetCookRootTestAccess @brief `AssetCookRoot` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AssetCookRootTestAccess
    {
        static bool hasRoot( string_view assetID ) { return NamedEntryRegistry<AssetCookRoot>::find( assetID ) != nullptr; }
    };
} // namespace sw
