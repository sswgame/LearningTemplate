/**
 * @file AssetTypeRegistryTestAccess.h
 * @brief 테스트가 `AssetTypeRegistry` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Data/Content/AssetTypeRegistry.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "AssetTypeRegistryTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AssetTypeRegistryTestAccess @brief `AssetTypeRegistry` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AssetTypeRegistryTestAccess
    {
        static constexpr const utf8* kCollectPathMatches = "collectPathMatches";
        static constexpr const utf8* kCollectTypes = "collectTypes";
        static constexpr const utf8* kCollectProblems = "collectProblems";

        static void                         collectPathMatches( string_view assetID, vector<const AssetTypeDesc*>& outListType ) { test::ReflectedMethod<void( string_view, vector<const AssetTypeDesc*>& )>::callStatic<AssetTypeRegistry>( kCollectPathMatches, assetID, outListType ); }
        static vector<const AssetTypeDesc*> collectTypes() { return test::ReflectedMethod<vector<const AssetTypeDesc*>()>::callStatic<AssetTypeRegistry>( kCollectTypes ); }
        static void                         collectProblems( vector<string>& outListProblem ) { test::ReflectedMethod<void( vector<string>& )>::callStatic<AssetTypeRegistry>( kCollectProblems, outListProblem ); }
    };
} // namespace sw
