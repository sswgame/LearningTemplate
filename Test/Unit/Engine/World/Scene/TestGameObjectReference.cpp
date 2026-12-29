/**
 * @file TestGameObjectReference.cpp
 * @brief 씬 파일을 넘는 오브젝트 참조가 씬 파일을 옮긴 뒤에도 이어지는지 봅니다(nogpu).
 */
#include "pch.h"

#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/GameObjectReference.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedAssetIndex.h"

SW_TEST_FILE_BEGIN( TestGameObjectReference )

using namespace sw;

/** @brief [GameObjectReferenceTest] 씬을 옮겨도 앞서 만든 참조 · 저장한 글이 같은 오브젝트를 찾는다 — 경로로 견주면 옮긴 씬의 참조가 모두 끊긴다 */
SW_TEST_CASE( GameObjectReferenceTest, SurvivesMovingTheScene )
{
    const AssetGUID         sceneGUID = AssetGUID::create();
    const string            oldPath   = "game/maps/test/old.scene.xml";
    const string            newPath   = "game/maps/test/sub/new.scene.xml";
    vector<AssetIndexLayer> listLayer;
    listLayer.push_back( AssetIndexLayer{ "test", { AssetIndexEntry{ sceneGUID, oldPath } } } );
    const test::ScopedAssetIndex scope{ std::move( *AssetIndex::merge( listLayer ) ) };

    Scene scene( "Moved" );
    scene.setSourcePath( oldPath );
    const uint64         objectID = scene.getObjectManager()->createGameObject( hashed_string( "Target" ) )->getObjectID();
    GameObjectReference reference;
    SW_EXPECT_TRUE( GameObjectReference::tryMakeReference( scene, objectID, reference ) );
    const string savedText = reference._targetScene.toText();
    SW_EXPECT_EQUAL( AssetIndex::makeReferenceText( sceneGUID ), savedText );

    SW_EXPECT_TRUE( AssetIndex::move( oldPath, newPath ) );
    scene.setSourcePath( newPath );
    uint64 resolvedID = 0;
    SW_EXPECT_TRUE( GameObjectReference::resolveInScene( scene, reference, resolvedID ) == GameObjectResolveResult::Resolved );
    SW_EXPECT_EQUAL( objectID, resolvedID );
    GameObjectReference loaded;
    SW_EXPECT_TRUE( loaded._targetScene.assign( savedText ) );
    loaded._fileID = reference._fileID;
    SW_EXPECT_TRUE( GameObjectReference::resolveInScene( scene, loaded, resolvedID ) == GameObjectResolveResult::Resolved );

    // 옛 자리에 새로 생긴 씬은 다른 씬이다.
    Scene replacement( "Replacement" );
    replacement.setSourcePath( oldPath );
    SW_EXPECT_TRUE( GameObjectReference::resolveInScene( replacement, reference, resolvedID ) == GameObjectResolveResult::SceneNotLoaded );
}

/** @brief [GameObjectReferenceTest] 오브젝트 없이 들린 씬 오브젝트(내려간 셀 · 꺼진 레이어)는 `ObjectNotLoaded`, 씬이 모르는 파일 id 는 `ObjectMissing` 이다 — 정상 상태를 데이터 결함으로 보이지 않는다 */
SW_TEST_CASE( GameObjectReferenceTest, HeldObjectIsNotLoadedNotMissing )
{
    const AssetGUID         sceneGUID = AssetGUID::create();
    const string            path      = "game/maps/test/held.scene.xml";
    vector<AssetIndexLayer> listLayer;
    listLayer.push_back( AssetIndexLayer{ "test", { AssetIndexEntry{ sceneGUID, path } } } );
    const test::ScopedAssetIndex scope{ std::move( *AssetIndex::merge( listLayer ) ) };

    Scene scene( "Held" );
    scene.setSourcePath( path );
    vector<SceneDocument::GameObjectNode> listHeld( 1 );
    listHeld[0]._fileID = 50;
    listHeld[0]._name   = "Unloaded";
    scene.recordHeldFileIDs( listHeld );

    GameObjectReference held;
    SW_REQUIRE_TRUE( held._targetScene.assign( path ) );
    held._fileID = 50;
    GameObjectReference unknown = held;
    unknown._fileID              = 7;
    uint64 resolvedID            = 0;
    SW_EXPECT_TRUE( GameObjectReference::resolveInScene( scene, held, resolvedID ) == GameObjectResolveResult::ObjectNotLoaded );
    SW_EXPECT_TRUE( GameObjectReference::resolveInScene( scene, unknown, resolvedID ) == GameObjectResolveResult::ObjectMissing );

    // 셀이 다시 올라 그 파일 id 에 오브젝트가 서면 찾는다.
    const uint64 objectID = scene.getObjectManager()->createGameObject( hashed_string( "Unloaded" ) )->getObjectID();
    SW_REQUIRE_TRUE( scene.assignFileID( objectID, 50 ) );
    SW_EXPECT_TRUE( GameObjectReference::resolveInScene( scene, held, resolvedID ) == GameObjectResolveResult::Resolved );
    SW_EXPECT_EQUAL( objectID, resolvedID );
}

/**
 * @brief [GameObjectReferenceTest] 색인에 없는 씬을 경로로 가리킨 참조는 에셋 id 규칙(대소문자 무시)으로 씬을 찾는다
 * @details 변이: `isTargetScene` 을 디스크 규칙(`isSameDiskPath`)으로 되돌리면 Linux 에서 대소문자만 다른 씬 경로를 다른 씬으로 봐 `SceneNotLoaded` 가 된다.
 */
SW_TEST_CASE( GameObjectReferenceTest, PathTargetMatchesSceneIgnoringCase )
{
    vector<AssetIndexLayer> listLayer;
    listLayer.push_back( AssetIndexLayer{ "test", {} } );
    const test::ScopedAssetIndex scope{ std::move( *AssetIndex::merge( listLayer ) ) };

    Scene scene( "Unindexed" );
    scene.setSourcePath( "game/maps/test/Unindexed.scene.xml" ); // 씬이 든 글은 받은 그대로다(정규화하지 않는다)
    const uint64 objectID = scene.getObjectManager()->createGameObject( hashed_string( "Target" ) )->getObjectID();
    SW_REQUIRE_TRUE( scene.assignFileID( objectID, 9 ) );

    GameObjectReference reference;
    SW_REQUIRE_TRUE( reference._targetScene.assign( "game/maps/test/unindexed.scene.xml" ) );
    SW_REQUIRE_TRUE( reference._targetScene.getGUID().has_value() == false ); // 경로 비교 갈래를 탄다
    reference._fileID = 9;
    uint64 resolvedID = 0;
    SW_EXPECT_TRUE( GameObjectReference::resolveInScene( scene, reference, resolvedID ) == GameObjectResolveResult::Resolved );
    SW_EXPECT_EQUAL( objectID, resolvedID );
}

SW_TEST_FILE_END()
