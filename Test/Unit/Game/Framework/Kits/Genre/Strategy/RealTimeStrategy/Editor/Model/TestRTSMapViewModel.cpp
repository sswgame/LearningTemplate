#include "pch.h"

#include "Core/Container/map.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Editor/Base/Workspace/Undo/CommandStack.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"
#include "Engine/World/TileMap/TileMapData.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/Component/SkirmishGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/Editor/Model/RTSMapViewModel.h"
#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSCatalog.h"
#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/SkirmishMatch.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Base/Workspace/ScopedEditorScope.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSTestWorld.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestRTSMapViewModel )
using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct RTSMapViewModelTestAccess @brief `RTSMapViewModel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RTSMapViewModelTestAccess
    {
        static constexpr const utf8* kApply = "apply";

        static RTSMapEditResult apply( const RTSMapViewModel& self, SkirmishMap& map, const RTSCatalog& catalog, const TileMapData& tileMap, const int2& cell ) { return test::ReflectedMethod<RTSMapEditResult( SkirmishMap&, const RTSCatalog&, const TileMapData&, const int2& )>::call( self, kApply, map, catalog, tileMap, cell ); }
    };
} // namespace

/** @brief [RTSMapViewModelTest] 놓기 · 지우기 · 시작 지점 옮기기는 지도를 고치고, 겹침 · 절벽 · 물 · 없는 플레이어는 거절한다. */
SW_TEST_CASE( RTSMapViewModelTest, PlacesErasesAndMovesStarts )
{
    constexpr const utf8* kXML = R"(
  <Unit id="hall" name="hall" type="Building" hp="1000" footprint="2" producedBy="worker"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="worker" name="worker" hp="40" speed="3" producedBy="hall"><Cost resource="Minerals" amount="50"/></Unit>)";
    sw::RTSCatalog        catalog;
    SW_REQUIRE_TRUE( sw::test::RTSTestWorld::loadUnits( catalog, kXML, "Minerals" ) );
    sw::TileMapData tileMap;
    SW_REQUIRE_TRUE( tileMap.resetTiles( 8, 8 ) );
    SW_REQUIRE_TRUE( tileMap.addDataLayer( sw::SkirmishMap::kCliffLayer, 0 ) );
    SW_REQUIRE_TRUE( tileMap.setCellData( 0, 5, 5, 1 ) );
    sw::SkirmishMap map;
    map._listPlayerStart.resize( 2 );

    sw::editor::RTSMapViewModel model;
    model.setUnitID( sw::hashed_string( "hall" ) );
    SW_EXPECT_TRUE( RTSMapViewModelTestAccess::apply( model, map, catalog, tileMap, sw::int2{ 1, 1 } ) == sw::editor::RTSMapEditResult::Ok );
    SW_EXPECT_TRUE( RTSMapViewModelTestAccess::apply( model, map, catalog, tileMap, sw::int2{ 2, 2 } ) == sw::editor::RTSMapEditResult::Occupied );
    SW_EXPECT_TRUE( RTSMapViewModelTestAccess::apply( model, map, catalog, tileMap, sw::int2{ 4, 4 } ) == sw::editor::RTSMapEditResult::Terrain );
    SW_EXPECT_TRUE( RTSMapViewModelTestAccess::apply( model, map, catalog, tileMap, sw::int2{ 7, 7 } ) == sw::editor::RTSMapEditResult::Outside );
    model.setOwner( 2 );
    SW_EXPECT_TRUE( RTSMapViewModelTestAccess::apply( model, map, catalog, tileMap, sw::int2{ 6, 1 } ) == sw::editor::RTSMapEditResult::UnknownOwner );
    SW_EXPECT_EQUAL( static_cast<int32>( map._listPlacement.size() ), 1 );

    model.setTool( sw::editor::RTSMapTool::Remove );
    SW_EXPECT_TRUE( RTSMapViewModelTestAccess::apply( model, map, catalog, tileMap, sw::int2{ 2, 2 } ) == sw::editor::RTSMapEditResult::Ok ); // 건물의 어느 칸이든 지운다
    SW_EXPECT_TRUE( map._listPlacement.empty() );

    model.setTool( sw::editor::RTSMapTool::Start );
    model.setOwner( 1 );
    SW_EXPECT_TRUE( RTSMapViewModelTestAccess::apply( model, map, catalog, tileMap, sw::int2{ 3, 4 } ) == sw::editor::RTSMapEditResult::Ok );
    SW_EXPECT_TRUE( map._listPlayerStart[1]._position._x == 3.5f && map._listPlayerStart[1]._position._y == 4.5f );
}

/** @brief [RTSMapViewModelTest] 추출기는 간헐천 위에만, 해상 유닛을 뽑는 건물은 물가에만 놓는다. */
SW_TEST_CASE( RTSMapViewModelTest, FollowsMatchPlacementRules )
{
    constexpr const utf8* kXML = R"(
  <Unit id="geyser" name="geyser" type="Resource" resource="Gas" amount="100" footprint="2" needsExtractor="true"/>
  <Unit id="refinery" name="refinery" type="Building" hp="100" footprint="2" producedBy="worker" extractor="true"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="worker" name="worker" hp="40" speed="3" producedBy="dock"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="dock" name="dock" type="Building" hp="100" footprint="2" producedBy="worker"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="boat" name="boat" hp="40" speed="3" producedBy="dock" naval="true"><Cost resource="Minerals" amount="50"/></Unit>
  <Unit id="armor" name="armor" type="Research" producedBy="dock" buildTime="60" armorBonus="1" affects="boat"><Cost resource="Minerals" amount="100"/></Unit>)";
    sw::RTSCatalog        catalog;
    SW_REQUIRE_TRUE( sw::test::RTSTestWorld::loadUnits( catalog, kXML ) );
    sw::TileMapData tileMap;
    SW_REQUIRE_TRUE( tileMap.resetTiles( 8, 8 ) );
    SW_REQUIRE_TRUE( tileMap.addDataLayer( sw::SkirmishMap::kWaterLayer, 0 ) );
    SW_REQUIRE_TRUE( tileMap.setCellData( 0, 7, 0, 1 ) );
    sw::SkirmishMap map;
    map._listPlayerStart.resize( 1 );

    sw::editor::RTSMapViewModel model;
    model.setUnitID( sw::hashed_string( "refinery" ) );
    SW_EXPECT_TRUE( RTSMapViewModelTestAccess::apply( model, map, catalog, tileMap, sw::int2{ 1, 1 } ) == sw::editor::RTSMapEditResult::NoResource );
    model.setUnitID( sw::hashed_string( "geyser" ) );
    SW_EXPECT_TRUE( RTSMapViewModelTestAccess::apply( model, map, catalog, tileMap, sw::int2{ 1, 1 } ) == sw::editor::RTSMapEditResult::Ok );
    model.setUnitID( sw::hashed_string( "refinery" ) );
    SW_EXPECT_TRUE( RTSMapViewModelTestAccess::apply( model, map, catalog, tileMap, sw::int2{ 1, 1 } ) == sw::editor::RTSMapEditResult::Ok );
    SW_EXPECT_TRUE( RTSMapViewModelTestAccess::apply( model, map, catalog, tileMap, sw::int2{ 1, 1 } ) == sw::editor::RTSMapEditResult::Occupied );
    model.setUnitID( sw::hashed_string( "armor" ) );
    SW_EXPECT_TRUE( RTSMapViewModelTestAccess::apply( model, map, catalog, tileMap, sw::int2{ 3, 3 } ) == sw::editor::RTSMapEditResult::UnknownUnit );
    model.setUnitID( sw::hashed_string( "dock" ) );
    SW_EXPECT_TRUE( RTSMapViewModelTestAccess::apply( model, map, catalog, tileMap, sw::int2{ 4, 4 } ) == sw::editor::RTSMapEditResult::NoCoast );
    SW_EXPECT_TRUE( RTSMapViewModelTestAccess::apply( model, map, catalog, tileMap, sw::int2{ 5, 1 } ) == sw::editor::RTSMapEditResult::Ok );
}

/** @brief [RTSMapViewModelTest] 열린 씬의 지도를 누르면 되돌리기 한 단계가 남고, 되돌리기 · 다시 하기가 배치를 되돌린다. */
SW_TEST_CASE( RTSMapViewModelTest, PaintCellIsOneUndoStep )
{
    sw::CommandStack stack{
        sw::UndoBufferLimit{ 16u, 1ull << 20 }
    };
    sw::SubsystemCollection scope;
    sw::SceneSubsystem      sceneManager;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &stack ) );
    SW_REQUIRE_TRUE( scope.registerBorrowed( &sceneManager ) );
    const sw::editor::ScopedEditorScope scopedEditor( scope );
    sw::GameObjectManager* const        pObjects = sw::Scene::findObjectManager( sceneManager.createEmptyActiveScene( "Edit" ) );
    SW_REQUIRE_NOT_NULL( pObjects );
    sw::GameObject* const pObject = pObjects->createGameObject( sw::hashed_string( "Director" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    sw::SkirmishGameModeComponent* const pDirector = pObject->addComponent<sw::SkirmishGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pDirector );
    SW_REQUIRE_TRUE( sw::test::ReflectedFieldRead::edit<sw::AssetRef<sw::RTSCatalog>>( *pDirector, "_unitDataPath" ).assign( "game/definitions/star_skirmish/star_skirmish.rtsunits.xml" ) );
    SW_REQUIRE_TRUE( pDirector->getMutableMap()._tileMapPath.assign( "game/maps/star_skirmish/skirmish.tilemap.xml" ) );
    pDirector->getMutableMap()._listPlayerStart.resize( 2 );

    const auto countPlacements = [pObjects]()
    { return sw::SkirmishGameModeComponent::findInScene( *pObjects )->getMutableMap()._listPlacement.size(); };
    sw::editor::RTSMapViewModel model;
    sw::editor::RTSMapViewModel::State state;
    model.gather( state );
    SW_REQUIRE_TRUE( state._width > 0 );
    model.paintCell( sw::int2{ 32, 32 } );
    SW_EXPECT_EQUAL( countPlacements(), size_t{ 1 } );
    SW_EXPECT_EQUAL( stack.getCommandCount(), size_t{ 1 } );
    stack.undo();
    SW_EXPECT_EQUAL( countPlacements(), size_t{ 0 } );
    stack.redo();
    SW_EXPECT_EQUAL( countPlacements(), size_t{ 1 } );

    // 고른 유닛이 카탈로그에 없으면(다른 씬 · 빠진 유닛) 콤보가 보이는 첫 유닛을 놓고, 적은 지도의 플레이어 번호는 끝으로 맞춘다
    stack.undo();
    model.setUnitID( sw::hashed_string( "no_such_unit" ) );
    model.setOwner( 5 );
    model.gather( state );
    SW_EXPECT_EQUAL( state._owner, 1 );
    model.paintCell( sw::int2{ 32, 32 } );
    SW_EXPECT_EQUAL( countPlacements(), size_t{ 1 } );
}

SW_TEST_FILE_END()
