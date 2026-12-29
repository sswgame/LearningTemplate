// EditorAssetDeleteTest — 에셋 삭제도 저장과 같은 읽기 전용 확인을 지난다(감사 E-11, nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Editor/Base/Commands/Asset/EditorAssetFileCommands.h"
#include "Editor/Base/Workspace/HotReload/AssetHotReloadSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Base/Workspace/HotReload/AssetHotReloadSubsystemTestAccess.h"
#include "Unit/Editor/Base/Workspace/ScopedEditorScope.h"

SW_TEST_FILE_BEGIN( TestEditorAssetDelete )

using namespace sw;
using namespace sw::editor;

/** @brief [EditorAssetDeleteTest] 삭제도 같은 확인을 지난다 — 읽기 전용 파일은 지우지 않고 false, 파일이 남는다(POSIX 는 폴더 권한만으로 지울 수 있어 잠금이 뚫렸다) */
SW_TEST_CASE( EditorAssetDeleteTest, DeleteRefusesAReadOnlyFile )
{
    SW_EXPECT_LOG( "AssetWriter.ReadOnly" );
    const AbsolutePath path = test::TestRunner::makeScratchPath( "locked.scene.xml" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, "<Scene/>" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::setWritable( path, false ).has_value() );

    SW_EXPECT_FALSE( EditorAssetFileCommands::deleteAsset( path, AssetDeleteMode::Permanent ) );
    SW_EXPECT_TRUE( FileUtil::exists( path ) );

    SW_REQUIRE_TRUE( FileUtil::setWritable( path, true ).has_value() );
    SW_EXPECT_TRUE( EditorAssetFileCommands::deleteAsset( path, AssetDeleteMode::Permanent ) );
    SW_EXPECT_FALSE( FileUtil::exists( path ) );
}

/** @brief [EditorAssetDeleteTest] 원본 임포트가 기다리거나 도는 동안은 지우지 않는다 — 워커가 지운 원본의 산출물을 옛 자리에 다시 쓴다(옮기기도 같은 확인을 지난다) */
SW_TEST_CASE( EditorAssetDeleteTest, DeleteWaitsForTheRunningImport )
{
    SW_EXPECT_LOG( "EditorAssetFileCommands.DeleteRefusedImportBusy" );
    SubsystemCollection     scope;
    AssetHotReloadSubsystem hotReload;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &hotReload ) );
    const ScopedEditorScope scopedEditor( scope );
    const AbsolutePath      path = test::TestRunner::makeScratchPath( "crate.fbx" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, "model" ).has_value() );
    AssetHotReloadSubsystemTestAccess::requestSourceImport( hotReload, "game/models/test/raw/crate.fbx", nullptr ); // 기다리는 원본 하나 — 잡은 `update` 가 시작한다
    SW_REQUIRE_TRUE( hotReload.isImportBusy() );

    SW_EXPECT_FALSE( EditorAssetFileCommands::deleteAsset( path, AssetDeleteMode::Permanent ) );
    SW_EXPECT_TRUE( FileUtil::exists( path ) );
    AssetHotReloadSubsystemTestAccess::shutdown( hotReload ); // 기다리던 원본을 비운다
    SW_EXPECT_FALSE( hotReload.isImportBusy() );
}

SW_TEST_FILE_END()
