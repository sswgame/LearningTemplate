/**
 * @file PackPatchBuilderTestAccess.h
 * @brief 테스트가 `PackPatchBuilder` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Dev/Tools/Cook/PackPatchBuilder.h"

#if defined( SW_SHIPPING )
    #error "PackPatchBuilderTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct PackPatchBuilderTestAccess @brief `PackPatchBuilder` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PackPatchBuilderTestAccess
    {
        static string makePatchPackFileName( string_view build ) { return PackPatchBuilder::makePatchPackFileName( build ); }
        static string makeManifestFileName( string_view build ) { return PackPatchBuilder::makeManifestFileName( build ); }
        static bool   collectBuildEntries( const AbsolutePath& packsFolder, vector<PackContentEntry>& outListEntry ) { return PackPatchBuilder::collectBuildEntries( packsFolder, outListEntry ); }
    };
} // namespace sw
