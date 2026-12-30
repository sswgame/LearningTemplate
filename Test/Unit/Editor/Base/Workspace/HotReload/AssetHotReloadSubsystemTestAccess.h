/**
 * @file AssetHotReloadSubsystemTestAccess.h
 * @brief 테스트가 `AssetHotReloadSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Editor/Base/Workspace/HotReload/AssetHotReloadSubsystem.h"

#include "Engine/Base/Module/IModuleStateTable.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "AssetHotReloadSubsystemTestAccess.h is test-only"
#endif

namespace sw::editor
{
    /** @struct AssetHotReloadSubsystemTestAccess @brief `AssetHotReloadSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AssetHotReloadSubsystemTestAccess
    {
        static constexpr const utf8* kShutdown = "shutdown";
        static constexpr const utf8* kStorePendingPaths = "storePendingPaths";
        static constexpr const utf8* kTakePendingPaths = "takePendingPaths";
        static constexpr const utf8* kRequestSourceImport = "requestSourceImport";
        static constexpr const utf8* kAppendQuestionPaths = "appendQuestionPaths";
        static constexpr const utf8* kOnAssetTreeChanged = "onAssetTreeChanged";

        static void shutdown( AssetHotReloadSubsystem& self ) { test::ReflectedMethod<void()>::call( self, kShutdown ); }
        static void storePendingPaths( IModuleStateTable& store, const vector<string>& listPath ) { test::ReflectedMethod<void( IModuleStateTable&, const vector<string>& )>::callStatic<AssetHotReloadSubsystem>( kStorePendingPaths, store, listPath ); }
        static void takePendingPaths( IModuleStateTable& store, vector<string>& outListPath ) { test::ReflectedMethod<void( IModuleStateTable&, vector<string>& )>::callStatic<AssetHotReloadSubsystem>( kTakePendingPaths, store, outListPath ); }
        static void requestSourceImport( AssetHotReloadSubsystem& self, string_view relativePath, AssetSourceBatchImporterFunction pfnImport ) { test::ReflectedMethod<void( string_view, AssetSourceBatchImporterFunction )>::call( self, kRequestSourceImport, relativePath, pfnImport ); }
        static void appendQuestionPaths( const vector<AssetHotReloadSubsystem::OverwriteQuestion>& listQuestion, vector<string>& inoutListPath ) { test::ReflectedMethod<void( const vector<AssetHotReloadSubsystem::OverwriteQuestion>&, vector<string>& )>::callStatic<AssetHotReloadSubsystem>( kAppendQuestionPaths, listQuestion, inoutListPath ); }
        static void onAssetTreeChanged( AssetHotReloadSubsystem& self, const vector<FileChangeEvent>& listEvent ) { test::ReflectedMethod<void( const vector<FileChangeEvent>& )>::call( self, kOnAssetTreeChanged, listEvent ); }
    };
} // namespace sw::editor
