/**
 * @file AssetHotReloadSubsystemTestAccess.h
 * @brief 테스트가 `AssetHotReloadSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Editor/Base/Workspace/HotReload/AssetHotReloadSubsystem.h"

#include "Engine/Base/Module/IModuleStateTable.h"

#if defined( SW_SHIPPING )
    #error "AssetHotReloadSubsystemTestAccess.h is test-only"
#endif

namespace sw::editor
{
    /** @struct AssetHotReloadSubsystemTestAccess @brief `AssetHotReloadSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AssetHotReloadSubsystemTestAccess
    {
        static void shutdown( AssetHotReloadSubsystem& self ) { self.shutdown(); }
        static void storePendingPaths( IModuleStateTable& store, const vector<string>& listPath ) { AssetHotReloadSubsystem::storePendingPaths( store, listPath ); }
        static void takePendingPaths( IModuleStateTable& store, vector<string>& outListPath ) { AssetHotReloadSubsystem::takePendingPaths( store, outListPath ); }
        static void requestSourceImport( AssetHotReloadSubsystem& self, string_view relativePath, AssetSourceBatchImporterFunction pfnImport ) { self.requestSourceImport( relativePath, pfnImport ); }
        static void appendQuestionPaths( const vector<AssetHotReloadSubsystem::OverwriteQuestion>& listQuestion, vector<string>& inoutListPath ) { AssetHotReloadSubsystem::appendQuestionPaths( listQuestion, inoutListPath ); }
    };
} // namespace sw::editor
