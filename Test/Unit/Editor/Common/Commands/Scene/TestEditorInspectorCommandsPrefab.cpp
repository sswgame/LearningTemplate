// EditorInspectorCommandsPrefabTest — "Apply to prefab" 이 이미 있는 프리팹 파일을 읽지 못하면 없는 파일로 보지 않고 멈춘다(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Editor/Common/Commands/Scene/EditorInspectorCommands.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"

#include "Unit/Editor/Common/Asset/EditorScratchDomain.h"

SW_TEST_FILE_BEGIN( TestEditorInspectorCommandsPrefab )

/**
 * @brief [EditorInspectorCommandsPrefabTest] 프리팹 자리에 읽을 수 없는 항목(같은 이름의 폴더)이 있으면 적용은 false 이고 그 자리를 덮지 않는다
 */
SW_TEST_CASE( EditorInspectorCommandsPrefabTest, UnreadablePrefabIsNotOverwritten )
{
    const sw::test::EditorScratchDomain domain;
    const sw::AbsolutePath              blocked = domain.makeDiskPath( "blocked.prefab.xml" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( blocked ).has_value() ); // 있는데 열 수 없다 — 읽기 결과는 Invalid 다

    sw::GameObjectManager manager;
    sw::GameObject*       pObject = manager.createGameObject( sw::hashed_string( "Crate" ) );
    SW_REQUIRE_NOT_NULL( pObject );

    SW_EXPECT_LOG( "File.NotFound" );
    SW_EXPECT_LOG( "EditorInspectorCommands.ApplyPrefabUnreadable" );
    SW_EXPECT_FALSE( sw::editor::EditorInspectorCommands::applyToPrefab( pObject, sw::AssetID{ sw::test::EditorScratchDomain::makeID( "blocked.prefab.xml" ) } ) );
    SW_EXPECT_TRUE( sw::FileUtil::isFolder( blocked ) );
}

SW_TEST_FILE_END()
