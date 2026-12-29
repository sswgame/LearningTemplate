/**
 * @file AssetCompositionTestAccess.h
 * @brief 테스트가 `AssetComposition` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Data/Serialization/Compose/AssetComposition.h"

#if defined( SW_SHIPPING )
    #error "AssetCompositionTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AssetCompositionTestAccess @brief `AssetComposition` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AssetCompositionTestAccess
    {
        static void clear( AssetComposition& self ) { self.clear(); }
        static void notifyLayersChanged( AssetComposition& self, const vector<string>& listRoot ) { self.notifyLayersChanged( listRoot ); }
    };
} // namespace sw
