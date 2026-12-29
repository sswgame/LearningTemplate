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
        static void storePendingPaths( IModuleStateTable& store, const vector<string>& paths ) { AssetHotReloadSubsystem::storePendingPaths( store, paths ); }
        static void takePendingPaths( IModuleStateTable& store, vector<string>& outPaths ) { AssetHotReloadSubsystem::takePendingPaths( store, outPaths ); }
        static void requestSourceImport( AssetHotReloadSubsystem& self, string_view relativePath, AssetSourceBatchImporterFunction pfnImport ) { self.requestSourceImport( relativePath, pfnImport ); }
        static void appendQuestionPaths( const vector<AssetHotReloadSubsystem::OverwriteQuestion>& questions, vector<string>& inoutPaths ) { AssetHotReloadSubsystem::appendQuestionPaths( questions, inoutPaths ); }
    };
} // namespace sw::editor
