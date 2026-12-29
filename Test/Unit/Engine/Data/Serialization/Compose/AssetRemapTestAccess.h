/**
 * @file AssetRemapTestAccess.h
 * @brief 테스트가 `AssetRemap` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Data/Serialization/Compose/AssetRemap.h"

#if defined( SW_SHIPPING )
    #error "AssetRemapTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AssetRemapTestAccess @brief `AssetRemap` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AssetRemapTestAccess
    {
        static bool loadFromDetachedText( string_view text, string_view sourceName ) { return AssetRemap::loadFromDetachedText( text, sourceName ); }
    };
} // namespace sw
