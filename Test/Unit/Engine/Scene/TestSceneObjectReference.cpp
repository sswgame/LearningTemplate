/**
 * @file TestSceneObjectReference.cpp
 * @brief 씬 파일을 넘는 오브젝트 참조가 씬 파일을 옮긴 뒤에도 이어지는지 봅니다(nogpu).
 */
#include "pch.h"

#include "Engine/Content/AssetIndex.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneObjectReference.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;

/** @brief [SceneObjectReferenceTest] 씬을 옮겨도 앞서 만든 참조 · 저장한 글이 같은 오브젝트를 찾는다 — 경로로 견주면 옮긴 씬의 참조가 모두 끊긴다 */
SW_TEST_CASE( SceneObjectReferenceTest, SurvivesMovingTheScene )
{
    const AssetGUID         sceneGUID = AssetGUID::create();
    const string            oldPath   = "game/test/maps/old.scene.xml";
    const string            newPath   = "game/test/maps/sub/new.scene.xml";
    vector<AssetIndexLayer> listLayer;
    listLayer.push_back( AssetIndexLayer{ "test", { AssetIndexEntry{ sceneGUID, oldPath } } } );
    AssetIndex previous = AssetIndex::install( std::move( *AssetIndex::merge( listLayer ) ) );

    Scene scene( "Moved" );
    scene.setSourcePath( oldPath );
    const uint64         objectID = scene.getObjectManager()->createGameObject( hashed_string( "Target" ) )->getObjectID();
    SceneObjectReference reference;
    SW_EXPECT_TRUE( SceneObjectReference::makeReference( scene, objectID, reference ) );
    const string savedText = reference._targetScene.toText();
    SW_EXPECT_EQUAL( AssetIndex::makeReferenceText( sceneGUID ), savedText );

    SW_EXPECT_TRUE( AssetIndex::move( oldPath, newPath ) );
    scene.setSourcePath( newPath );
    uint64 resolvedID = 0;
    SW_EXPECT_TRUE( SceneObjectReference::resolveInScene( scene, reference, resolvedID ) == SceneObjectResolveResult::Resolved );
    SW_EXPECT_EQUAL( objectID, resolvedID );
    SceneObjectReference loaded;
    SW_EXPECT_TRUE( loaded._targetScene.assign( savedText ) );
    loaded._fileID = reference._fileID;
    SW_EXPECT_TRUE( SceneObjectReference::resolveInScene( scene, loaded, resolvedID ) == SceneObjectResolveResult::Resolved );

    // 옛 자리에 새로 생긴 씬은 다른 씬이다.
    Scene replacement( "Replacement" );
    replacement.setSourcePath( oldPath );
    SW_EXPECT_TRUE( SceneObjectReference::resolveInScene( replacement, reference, resolvedID ) == SceneObjectResolveResult::SceneNotLoaded );
    (void)AssetIndex::install( std::move( previous ) );
}

/** @brief [SceneObjectReferenceTest] 오브젝트 없이 들린 씬 오브젝트(내려간 셀 · 꺼진 레이어)는 `ObjectNotLoaded`, 씬이 모르는 파일 id 는 `ObjectMissing` 이다 — 정상 상태를 데이터 결함으로 보이지 않는다 */
SW_TEST_CASE( SceneObjectReferenceTest, HeldObjectIsNotLoadedNotMissing )
{
    const AssetGUID         sceneGUID = AssetGUID::create();
    const string            path      = "game/test/maps/held.scene.xml";
    vector<AssetIndexLayer> listLayer;
    listLayer.push_back( AssetIndexLayer{ "test", { AssetIndexEntry{ sceneGUID, path } } } );
    AssetIndex previous = AssetIndex::install( std::move( *AssetIndex::merge( listLayer ) ) );

    Scene scene( "Held" );
    scene.setSourcePath( path );
    vector<SceneDocument::SceneObjectNode> listHeld( 1 );
    listHeld[0]._fileID = 50;
    listHeld[0]._name   = "Unloaded";
    scene.recordHeldFileIDs( listHeld );

    SceneObjectReference held;
    SW_REQUIRE_TRUE( held._targetScene.assign( path ) );
    held._fileID = 50;
    SceneObjectReference unknown = held;
    unknown._fileID              = 7;
    uint64 resolvedID            = 0;
    SW_EXPECT_TRUE( SceneObjectReference::resolveInScene( scene, held, resolvedID ) == SceneObjectResolveResult::ObjectNotLoaded );
    SW_EXPECT_TRUE( SceneObjectReference::resolveInScene( scene, unknown, resolvedID ) == SceneObjectResolveResult::ObjectMissing );

    // 셀이 다시 올라 그 파일 id 에 오브젝트가 서면 찾는다.
    const uint64 objectID = scene.getObjectManager()->createGameObject( hashed_string( "Unloaded" ) )->getObjectID();
    SW_REQUIRE_TRUE( scene.assignFileID( objectID, 50 ) );
    SW_EXPECT_TRUE( SceneObjectReference::resolveInScene( scene, held, resolvedID ) == SceneObjectResolveResult::Resolved );
    SW_EXPECT_EQUAL( objectID, resolvedID );
    (void)AssetIndex::install( std::move( previous ) );
}
