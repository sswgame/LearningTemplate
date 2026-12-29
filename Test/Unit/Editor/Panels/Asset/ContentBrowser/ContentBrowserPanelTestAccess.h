/**
 * @file ContentBrowserPanelTestAccess.h
 * @brief 테스트가 `ContentBrowserPanel` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Editor/Panels/Asset/ContentBrowser/ContentBrowserPanel.h"

#if defined( SW_SHIPPING )
    #error "ContentBrowserPanelTestAccess.h is test-only"
#endif

namespace sw::editor
{
    /** @struct ContentBrowserPanelTestAccess @brief `ContentBrowserPanel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ContentBrowserPanelTestAccess
    {
        static void   openFolder( ContentBrowserPanel& self, const AbsolutePath& absolutePath ) { self._model.openFolder( absolutePath ); }
        static uint32 getEntryCount( const ContentBrowserPanel& self ) { return static_cast<uint32>( self._model.getEntries().size() ); }
        static bool   isFolderRefreshPending( const ContentBrowserPanel& self ) { return self._model.isFolderRefreshPending(); }
        static void   clearFolderTreeCache( ContentBrowserPanel& self ) { self._model.clearFolderTreeCache(); }
        static bool   hasRoot( const ContentBrowserPanel& self, string_view displayName ) { return self._model.hasRoot( displayName ); }
        static void   requestDeleteAsset( ContentBrowserPanel& self, const AbsolutePath& absolutePath ) { self.requestDeleteAsset( absolutePath ); }
        static bool   confirmDeleteAsset( ContentBrowserPanel& self ) { return self.confirmDeleteAsset(); }
    };
} // namespace sw::editor
