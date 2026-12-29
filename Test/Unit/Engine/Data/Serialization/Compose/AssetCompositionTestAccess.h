/**
 * @file AssetCompositionTestAccess.h
 * @brief 테스트가 `AssetComposition` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Data/Serialization/Compose/AssetComposition.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "AssetCompositionTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AssetCompositionTestAccess @brief `AssetComposition` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AssetCompositionTestAccess
    {
        static constexpr const utf8* kClear = "clear";
        static constexpr const utf8* kNotifyLayersChanged = "notifyLayersChanged";

        static void clear( AssetComposition& self ) { test::ReflectedMethod<void()>::call( self, kClear ); }
        static void notifyLayersChanged( AssetComposition& self, const vector<string>& listRoot ) { test::ReflectedMethod<void( const vector<string>& )>::call( self, kNotifyLayersChanged, listRoot ); }
    };
} // namespace sw
