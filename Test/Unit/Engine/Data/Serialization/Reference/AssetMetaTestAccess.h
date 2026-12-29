/**
 * @file AssetMetaTestAccess.h
 * @brief 테스트가 `AssetMeta` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Data/Serialization/Reference/AssetDatabase.h"

#if defined( SW_SHIPPING )
    #error "AssetMetaTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AssetMetaTestAccess @brief `AssetMeta` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AssetMetaTestAccess
    {
        static string makeText( string_view sourcePath, const AssetGUID& guid, const vector<AssetImportOverride>& overrides = {}, const vector<AssetImportOutput>& outputs = {}, const vector<AssetMaterialRemap>& materialRemaps = {} ) { return AssetMeta::makeText( sourcePath, guid, overrides, outputs, materialRemaps ); }
    };
} // namespace sw
