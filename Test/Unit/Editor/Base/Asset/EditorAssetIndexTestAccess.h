/**
 * @file EditorAssetIndexTestAccess.h
 * @brief 테스트가 `EditorAssetIndex` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Editor/Base/Asset/EditorAssetIndex.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "EditorAssetIndexTestAccess.h is test-only"
#endif

namespace sw::editor
{
    /** @struct EditorAssetIndexTestAccess @brief `EditorAssetIndex` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorAssetIndexTestAccess
    {
        static constexpr const utf8* kApplyText = "applyText";
        static constexpr const utf8* kFind = "find";
        static constexpr const utf8* kFindPath = "findPath";
        static constexpr const utf8* kFindGUID = "findGUID";

        static void                applyText( EditorAssetIndex& self, string_view assetID, string_view text, const FileStat& fileStat = {} ) { test::ReflectedMethod<void( string_view, string_view, const FileStat& )>::call( self, kApplyText, assetID, text, fileStat ); }
        static bool                containsFile( const EditorAssetIndex& self, string_view assetID ) { return test::ReflectedMethod<const EditorAssetEntry*( string_view )>::call( self, kFind, assetID ) != nullptr; }
        static optional<string>    findPath( const EditorAssetIndex& self, const AssetGUID& guid ) { return test::ReflectedMethod<optional<string>( const AssetGUID& )>::call( self, kFindPath, guid ); }
        static optional<AssetGUID> findGUID( const EditorAssetIndex& self, string_view assetID ) { return test::ReflectedMethod<optional<AssetGUID>( string_view )>::call( self, kFindGUID, assetID ); }
    };
} // namespace sw::editor
