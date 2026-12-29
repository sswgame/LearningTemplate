/**
 * @file TestGameObjectReferencePicker.cpp
 * @brief 씬 오브젝트 참조 선택기의 줄 모으기(`GameObjectReferencePickerState::collectSceneChoices`)가 씬을 바꾸지 않는지 봅니다(nogpu).
 */
#include "pch.h"

#include "Editor/Shell/Widget/PropertyGrid/Model/GameObjectReferencePickerState.h"

#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/GameObjectReference.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedAssetIndex.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestGameObjectReferencePicker )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct GameObjectReferencePickerStateTestAccess @brief `GameObjectReferencePickerState` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GameObjectReferencePickerStateTestAccess
    {
        static constexpr const utf8* kCollectSceneChoices = "collectSceneChoices";

        static void collectSceneChoices( const Scene& scene, const GameObjectReference& current, GameObjectReferencePickerState::GameObjectReferenceScene& outRow ) { test::ReflectedMethod<void( const Scene&, const GameObjectReference&, GameObjectReferencePickerState::GameObjectReferenceScene& )>::callStatic<GameObjectReferencePickerState>( kCollectSceneChoices, scene, current, outRow ); }
    };
} // namespace

/**
 * @brief [GameObjectReferencePickerTest] 콤보 줄을 모아도 오브젝트에 파일 id 가 생기지 않고, 지금 값이 가리키는 줄만 고른 줄이다.
 *        결함이면 콤보를 연 프레임에 씬의 모든 오브젝트에 파일 id 를 주어(되돌리기 · 미저장 없이) 씬을 바꿨다
 */
SW_TEST_CASE( GameObjectReferencePickerTest, CollectingChoicesAssignsNoFileID )
{
    const AssetGUID         sceneGUID = AssetGUID::create();
    const string            path      = "game/maps/test/picker.scene.xml";
    vector<AssetIndexLayer> listLayer;
    listLayer.push_back( AssetIndexLayer{ "test", { AssetIndexEntry{ sceneGUID, path } } } );
    const test::ScopedAssetIndex scope{ std::move( *AssetIndex::merge( listLayer ) ) };

    Scene scene( "Picker" );
    scene.setSourcePath( path );
    const uint64         pickedID = scene.getObjectManager()->createGameObject( hashed_string( "Beta" ) )->getObjectID();
    const uint64         otherID  = scene.getObjectManager()->createGameObject( hashed_string( "Alpha" ) )->getObjectID();
    GameObjectReference current;
    SW_REQUIRE_TRUE( GameObjectReference::tryMakeReference( scene, pickedID, current ) ); // 앞서 고른 값

    editor::GameObjectReferencePickerState::GameObjectReferenceScene row;
    GameObjectReferencePickerStateTestAccess::collectSceneChoices( scene, current, row );
    SW_EXPECT_FALSE( row._title.empty() );
    SW_REQUIRE_EQUAL( size_t{ 2 }, row._listChoice.size() );
    SW_EXPECT_TRUE( row._listChoice[0]._label == "Alpha" );
    SW_EXPECT_EQUAL( pickedID, row._currentObjectID );
    SW_EXPECT_EQUAL( uint64{ 0 }, scene.findFileID( otherID ) ); // 고르지 않은 오브젝트에는 파일 id 가 없다
}

SW_TEST_FILE_END()
