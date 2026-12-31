/**
 * @file ContentBrowserPanelTestAccess.h
 * @brief 테스트가 `ContentBrowserPanel` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Editor/Panels/Asset/ContentBrowser/ContentBrowserPanel.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "ContentBrowserPanelTestAccess.h is test-only"
#endif

namespace sw::editor
{
    /** @struct ContentBrowserPanelTestAccess @brief `ContentBrowserPanel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ContentBrowserPanelTestAccess
    {
        static constexpr const utf8* kModelField = "_model";
        static constexpr const utf8* kRequestDeleteAsset = "requestDeleteAsset";
        static constexpr const utf8* kConfirmDeleteAsset = "confirmDeleteAsset";

        static void   openFolder( ContentBrowserPanel& self, const AbsolutePath& absolutePath ) { test::ReflectedFieldRead::edit<ContentBrowserViewModel>( self, kModelField ).openFolder( absolutePath ); }
        static uint32 getEntryCount( const ContentBrowserPanel& self ) { return static_cast<uint32>( test::ReflectedFieldRead::readReference<ContentBrowserViewModel>( self, kModelField ).getEntries().size() ); }
        static bool   isFolderRefreshPending( const ContentBrowserPanel& self ) { return test::ReflectedFieldRead::readReference<ContentBrowserViewModel>( self, kModelField ).isFolderRefreshPending(); }
        static bool   isFolderTreePending( const ContentBrowserPanel& self ) { return test::ReflectedFieldRead::readReference<ContentBrowserViewModel>( self, kModelField ).isFolderTreePending(); }
        static void   clearFolderTreeCache( ContentBrowserPanel& self ) { test::ReflectedFieldRead::edit<ContentBrowserViewModel>( self, kModelField ).clearFolderTreeCache(); }
        static bool   hasRoot( const ContentBrowserPanel& self, string_view displayName ) { return test::ReflectedFieldRead::readReference<ContentBrowserViewModel>( self, kModelField ).hasRoot( displayName ); }
        static void   requestDeleteAsset( ContentBrowserPanel& self, const AbsolutePath& absolutePath ) { test::ReflectedMethod<void( const AbsolutePath& )>::call( self, kRequestDeleteAsset, absolutePath ); }
        static bool   confirmDeleteAsset( ContentBrowserPanel& self ) { return test::ReflectedMethod<bool()>::call( self, kConfirmDeleteAsset ); }
    };
} // namespace sw::editor
