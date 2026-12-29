/**
 * @file TestEditorAssetCreate.cpp
 * @brief 새 에셋을 만드는 입구(복제 · 가져오기)가 쓰기나 정체성 주기에 지면 잡은 자리를 지우는지 봅니다(nogpu).
 */
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Editor/Base/Commands/Asset/EditorAssetCommands.h"
#include "Editor/Base/Commands/Asset/EditorAssetFileCommands.h"
#include "Editor/Base/Workspace/Asset/EditorPlacementPose.h"

#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorAssetCreate )

using namespace sw;
using namespace sw::editor;

/** @brief [EditorAssetCreateTest] 복사가 진 가져오기는 잡은 이름(빈 파일)을 남기지 않는다 — 남으면 0 바이트 에셋이 다음 로드에서 오류를 낸다 */
SW_TEST_CASE( EditorAssetCreateTest, FailedImportLeavesNoReservedFile )
{
    SW_EXPECT_LOG( "FileUtil.CopyFileFailed" );
    SW_EXPECT_LOG( "EditorAssetFileCommands.NewAssetDiscarded" );
    SW_EXPECT_LOG( "EditorAssetFileCommands.FailedImport" );
    const AbsolutePath source      = test::TestRunner::makeScratchPath( "outside/pack.png" ); // 폴더라 복사가 진다
    const AbsolutePath destination = test::TestRunner::makeScratchPath( "content" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( source ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( destination ).has_value() );

    SW_EXPECT_EQUAL( 0u, EditorAssetFileCommands::importFiles( destination, { source } ) );
    SW_EXPECT_FALSE( FileUtil::exists( destination.join( "pack.png" ) ) );
}

/** @brief [EditorAssetCreateTest] 없는 원본의 복제는 거절한다 — 이름 잡기가 원본 이름 자리를 빈 파일로 잡는다 */
SW_TEST_CASE( EditorAssetCreateTest, DuplicateOfMissingSourceCreatesNothing )
{
    SW_EXPECT_LOG( "EditorAssetFileCommands.DuplicateSourceMissing" );
    const AbsolutePath source = test::TestRunner::makeScratchPath( "ghost.prefab.xml" );
    AbsolutePath       created;
    SW_EXPECT_FALSE( EditorAssetFileCommands::duplicateAsset( source, created ) );
    SW_EXPECT_FALSE( FileUtil::exists( source ) );
}

/** @brief [EditorAssetCreateTest] 콘텐츠 트리 밖 텍스처를 놓으면 스프라이트를 만들지 않는다 — 메시와 같이 멈추고, 텍스처 없는 스프라이트를 남기지 않는다 */
SW_TEST_CASE( EditorAssetCreateTest, SpriteOutsideContentIsNotPlaced )
{
    SW_EXPECT_LOG( "EditorAssetCommands.DropNotInside" );
    GameObjectManager manager;
    SW_EXPECT_NULL( EditorAssetCommands::spawnSprite( &manager, "../outside.png", EditorPlacementPose{} ) );
    SW_EXPECT_NULL( manager.findGameObjectByName( hashed_string( "outside" ) ) );
}

SW_TEST_FILE_END()
