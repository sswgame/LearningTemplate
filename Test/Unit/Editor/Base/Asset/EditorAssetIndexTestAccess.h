/**
 * @file EditorAssetIndexTestAccess.h
 * @brief 테스트가 `EditorAssetIndex` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Editor/Base/Asset/EditorAssetIndex.h"

#if defined( SW_SHIPPING )
    #error "EditorAssetIndexTestAccess.h is test-only"
#endif

namespace sw::editor
{
    /** @struct EditorAssetIndexTestAccess @brief `EditorAssetIndex` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorAssetIndexTestAccess
    {
        static void                applyText( EditorAssetIndex& self, string_view assetID, string_view text, const FileStat& fileStat = {} ) { self.applyText( assetID, text, fileStat ); }
        static bool                containsFile( const EditorAssetIndex& self, string_view assetID ) { return self.find( assetID ) != nullptr; }
        static optional<string>    findPath( const EditorAssetIndex& self, const AssetGUID& guid ) { return self.findPath( guid ); }
        static optional<AssetGUID> findGUID( const EditorAssetIndex& self, string_view assetID ) { return self.findGUID( assetID ); }
    };
} // namespace sw::editor
