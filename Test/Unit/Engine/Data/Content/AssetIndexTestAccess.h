/**
 * @file AssetIndexTestAccess.h
 * @brief 테스트가 `AssetIndex` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Data/Content/AssetIndex.h"

#if defined( SW_SHIPPING )
    #error "AssetIndexTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AssetIndexTestAccess @brief `AssetIndex` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AssetIndexTestAccess
    {
        static AssetIndex install( AssetIndex index ) { return AssetIndex::install( index ); }
        static void       assign( AssetIndex& self, const AssetGUID& guid, string_view assetID ) { self.assign( guid, assetID ); }
    };
} // namespace sw
