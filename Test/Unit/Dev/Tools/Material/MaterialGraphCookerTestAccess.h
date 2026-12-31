/**
 * @file MaterialGraphCookerTestAccess.h
 * @brief 테스트가 `MaterialGraphCooker` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Dev/Tools/Material/MaterialGraphCooker.h"

#include "Engine/Data/Content/AssetPaths.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "MaterialGraphCookerTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct MaterialGraphCookerTestAccess @brief `MaterialGraphCooker` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MaterialGraphCookerTestAccess
    {
        static constexpr const utf8* kClaimStem = "claimStem";
        static constexpr const utf8* kCookGraph = "cookGraph";

        static bool claimStem( unordered_map<string, string>& inoutMapStemOwner, const MaterialGraphCooker& paths, string_view graphID ) { return test::ReflectedMethod<bool( unordered_map<string, string>&, const MaterialGraphCooker&, string_view )>::callStatic<MaterialGraphCooker>( kClaimStem, inoutMapStemOwner, paths, graphID ); }
        static bool cookGraph( const AssetPaths& assetPaths, const MaterialGraphNodeLibrary& types, string_view graphID, WriteMode mode, unordered_map<string, string>& inoutMapStemOwner, uint32* pOutChangedCount ) { return test::ReflectedMethod<bool( const AssetPaths&, const MaterialGraphNodeLibrary&, string_view, WriteMode, unordered_map<string, string>&, uint32* )>::callStatic<MaterialGraphCooker>( kCookGraph, assetPaths, types, graphID, mode, inoutMapStemOwner, pOutChangedCount ); }
    };
} // namespace sw
