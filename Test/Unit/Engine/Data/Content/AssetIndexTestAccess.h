/**
 * @file AssetIndexTestAccess.h
 * @brief 테스트가 `AssetIndex` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Data/Content/AssetIndex.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "AssetIndexTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AssetIndexTestAccess @brief `AssetIndex` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AssetIndexTestAccess
    {
        static constexpr const utf8* kInstall = "install";
        static constexpr const utf8* kAssign = "assign";

        static AssetIndex install( AssetIndex index ) { return test::ReflectedMethod<AssetIndex( AssetIndex )>::callStatic<AssetIndex>( kInstall, index ); }
        static void       assign( AssetIndex& self, const AssetGUID& guid, string_view assetID ) { test::ReflectedMethod<void( const AssetGUID&, string_view )>::call( self, kAssign, guid, assetID ); }
    };
} // namespace sw
