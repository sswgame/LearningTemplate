/**
 * @file MaterialGraphCookerTestAccess.h
 * @brief 테스트가 `MaterialGraphCooker` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Dev/Tools/Material/MaterialGraphCooker.h"

#include "Engine/Data/Content/AssetPaths.h"

#if defined( SW_SHIPPING )
    #error "MaterialGraphCookerTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct MaterialGraphCookerTestAccess @brief `MaterialGraphCooker` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MaterialGraphCookerTestAccess
    {
        static bool claimStem( unordered_map<string, string>& inoutMapStemOwner, const MaterialGraphCooker& paths, string_view graphID ) { return MaterialGraphCooker::claimStem( inoutMapStemOwner, paths, graphID ); }
        static bool cookGraph( const AssetPaths& assetPaths, string_view graphID, WriteMode mode, unordered_map<string, string>& inoutMapStemOwner, uint32* pOutChangedCount ) { return MaterialGraphCooker::cookGraph( assetPaths, graphID, mode, inoutMapStemOwner, pOutChangedCount ); }
    };
} // namespace sw
