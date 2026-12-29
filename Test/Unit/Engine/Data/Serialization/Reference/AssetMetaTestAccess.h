/**
 * @file AssetMetaTestAccess.h
 * @brief 테스트가 `AssetMeta` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Data/Serialization/Reference/AssetDatabase.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "AssetMetaTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AssetMetaTestAccess @brief `AssetMeta` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AssetMetaTestAccess
    {
        static constexpr const utf8* kMakeText = "makeText";

        static string makeText( string_view sourcePath, const AssetGUID& guid, const vector<AssetImportOverride>& listOverride = {}, const vector<AssetImportOutput>& listOutput = {}, const vector<AssetMaterialRemap>& listMaterialRemap = {} ) { return test::ReflectedMethod<string( string_view, const AssetGUID&, const vector<AssetImportOverride>&, const vector<AssetImportOutput>&, const vector<AssetMaterialRemap>& )>::callStatic<AssetMeta>( kMakeText, sourcePath, guid, listOverride, listOutput, listMaterialRemap ); }
    };
} // namespace sw
