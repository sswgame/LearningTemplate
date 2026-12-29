/**
 * @file AssetTypeRegistryTestAccess.h
 * @brief 테스트가 `AssetTypeRegistry` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Data/Content/AssetTypeRegistry.h"

#if defined( SW_SHIPPING )
    #error "AssetTypeRegistryTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AssetTypeRegistryTestAccess @brief `AssetTypeRegistry` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AssetTypeRegistryTestAccess
    {
        static void                         collectPathMatches( string_view assetID, vector<const AssetTypeDesc*>& outListType ) { AssetTypeRegistry::collectPathMatches( assetID, outListType ); }
        static vector<const AssetTypeDesc*> collectTypes() { return AssetTypeRegistry::collectTypes(); }
        static void                         collectProblems( vector<string>& outListProblem ) { AssetTypeRegistry::collectProblems( outListProblem ); }
    };
} // namespace sw
