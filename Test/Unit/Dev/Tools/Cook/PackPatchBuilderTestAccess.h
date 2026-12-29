/**
 * @file PackPatchBuilderTestAccess.h
 * @brief 테스트가 `PackPatchBuilder` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Dev/Tools/Cook/PackPatchBuilder.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "PackPatchBuilderTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct PackPatchBuilderTestAccess @brief `PackPatchBuilder` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PackPatchBuilderTestAccess
    {
        static constexpr const utf8* kMakePatchPackFileName = "makePatchPackFileName";
        static constexpr const utf8* kMakeManifestFileName = "makeManifestFileName";
        static constexpr const utf8* kCollectBuildEntries = "collectBuildEntries";

        static string makePatchPackFileName( string_view build ) { return test::ReflectedMethod<string( string_view )>::callStatic<PackPatchBuilder>( kMakePatchPackFileName, build ); }
        static string makeManifestFileName( string_view build ) { return test::ReflectedMethod<string( string_view )>::callStatic<PackPatchBuilder>( kMakeManifestFileName, build ); }
        static bool   collectBuildEntries( const AbsolutePath& packsFolder, vector<PackContentEntry>& outListEntry ) { return test::ReflectedMethod<bool( const AbsolutePath&, vector<PackContentEntry>& )>::callStatic<PackPatchBuilder>( kCollectBuildEntries, packsFolder, outListEntry ); }
    };
} // namespace sw
