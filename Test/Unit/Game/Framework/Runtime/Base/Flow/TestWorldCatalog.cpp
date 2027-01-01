// WorldCatalogTest — 갈 수 있는 곳 목록(`*.worlds.xml`)의 읽기: 칸과 기본값, 글만 보고 막는 조합, 두 팩의 겹침, 형식 왕복, 씬을 읽어야 아는 조합(`WorldDef::validateScene`)(nogpu, 파일 없음).
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/String/StringBuilder.h"

#include "Framework/TestCaseRegistration.h"

#define SW_TEST_INTERNAL // 형식 왕복 도우미(`FormatRoundTripTestUtil`)가 엔진 서비스를 직접 쓴다
#include "Game/Framework/Runtime/Base/Flow/WorldCatalog.h"
#include "Game/Framework/Runtime/Base/Flow/WorldDef.h"

#include "Unit/Engine/Data/Serialization/FormatRoundTripTestUtil.h"
#include "Unit/Engine/World/Scene/SceneTestNode.h"

SW_TEST_FILE_BEGIN( TestWorldCatalog )

using namespace sw;

namespace
{
    struct WorldCatalogTestUtil
    {
        /** @brief 월드 줄 @p linesXML 을 목록 파일로 감싸 읽습니다. */
        static bool load( string_view linesXML, WorldCatalog& outCatalog )
        {
            StringBuilder<constant::buffer::kMax2048> text;
            text.append( "<Worlds>" ).append( linesXML ).append( "</Worlds>" );
            return outCatalog.loadFromDetachedText( text.toString(), "test.worlds.xml" );
        }

        static bool isAccepted( string_view linesXML )
        {
            WorldCatalog catalog;
            return load( linesXML, catalog );
        }

        /** @brief 씬 오브젝트 `Gate` 하나가 든 맵 씬입니다. */
        static SceneDocument makeMap()
        {
            SceneDocument document{};
            document._name   = "Mine";
            document._bValid = true;
            document._listGameObjectNode.push_back( test::SceneTestNode::make( 1, "Gate", "0,0,0" ) );
            return document;
        }

        static WorldDef makeWorld( SceneEntryMode entry )
        {
            WorldDef world;
            world._id    = hashed_string( "mine" );
            world._entry = entry;
            return world;
        }
    };
    using Util = WorldCatalogTestUtil;
} // namespace

/** @brief [WorldCatalogTest] 한 줄의 칸을 읽는다. 적지 않은 수명은 `Save` 다 — 적기를 잊었을 때 진행을 잃지 않는다 */
SW_TEST_CASE( WorldCatalogTest, ReadsWorlds )
{
    WorldCatalog catalog;
    SW_REQUIRE_TRUE( Util::load( R"(<World id="mine" map="testproject/mine.scene.xml" entry="SceneSwitch" lifetime="Run" sharing="Party" reset="GameDay" neighbors="town" fallback="gate" carryPlayer="false" disconnectedLinger="10">
        <Entrance name="gate" object="MineGate"/></World>
        <World id="town" map="testproject/town.scene.xml" entry="SceneSwitch"/>)",
                                 catalog ) );
    const WorldDef* const pMine = catalog.findWorld( hashed_string( "mine" ) );
    SW_REQUIRE_NOT_NULL( pMine );
    SW_EXPECT_TRUE( pMine->_lifetime == WorldLifetime::Run );
    SW_EXPECT_TRUE( pMine->_sharing == WorldSharing::Party );
    SW_EXPECT_TRUE( pMine->_reset == WorldReset::GameDay );
    SW_EXPECT_TRUE( pMine->_bCarryProgress );
    SW_EXPECT_FALSE( pMine->_bCarryPlayer );
    SW_EXPECT_TRUE( pMine->_disconnectedLinger == Duration::fromSeconds( 10.0 ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, pMine->_listNeighbor.size() );
    SW_EXPECT_TRUE( pMine->_listNeighbor[0].key() == hashed_string( "town" ) );
    const WorldEntranceDef* const pEntrance = pMine->findEntrance( hashed_string( "gate" ) );
    SW_REQUIRE_NOT_NULL( pEntrance );
    SW_EXPECT_TRUE( pMine->makeEntranceObjectName( *pEntrance ) == hashed_string( "MineGate" ) );
    SW_EXPECT_NULL( pMine->findEntrance( hashed_string( "roof" ) ) );

    const WorldDef* const pTown = catalog.findWorld( hashed_string( "town" ) );
    SW_REQUIRE_NOT_NULL( pTown );
    SW_EXPECT_TRUE( pTown->_lifetime == WorldLifetime::Save );
    SW_EXPECT_TRUE( pTown->shouldSaveState() );
    SW_EXPECT_TRUE( pTown->_reset == WorldReset::Never );
}

/** @brief [WorldCatalogTest] 수명과 되돌리는 때가 떠 둘지 · 세이브에 실을지를 정한다 */
SW_TEST_CASE( WorldCatalogTest, LifetimeDecidesWhatIsKept )
{
    WorldDef world = Util::makeWorld( SceneEntryMode::SceneSwitch );
    for ( const WorldLifetime lifetime : { WorldLifetime::Save, WorldLifetime::Session, WorldLifetime::Run, WorldLifetime::Discard } )
    {
        world._lifetime = lifetime;
        world._reset    = WorldReset::Never;
        SW_EXPECT_EQUAL( lifetime != WorldLifetime::Discard, world.shouldKeepState() );
        SW_EXPECT_EQUAL( lifetime == WorldLifetime::Save || lifetime == WorldLifetime::Run, world.shouldSaveState() );
        world._reset = WorldReset::EveryEntry; // 다시 들어갈 때마다 처음이면 떠 둘 것이 없다
        SW_EXPECT_FALSE( world.shouldKeepState() );
    }
}

/** @brief [WorldCatalogTest] 하위 레벨의 입구는 하위 레벨 이름(`world:<id>`) 아래에 선다 — 같은 씬을 두 번 얹어도, 이름이 같은 미니게임이 있어도 갈린다 */
SW_TEST_CASE( WorldCatalogTest, SubLevelEntranceIsScopedByTheWorld )
{
    WorldEntranceDef entrance;
    entrance._object = hashed_string( "Gate" );
    SW_EXPECT_TRUE( Util::makeWorld( SceneEntryMode::SubLevel ).makeEntranceObjectName( entrance ) == hashed_string( "world:mine/Gate" ) );
    SW_EXPECT_TRUE( Util::makeWorld( SceneEntryMode::Streaming ).makeEntranceObjectName( entrance ) == hashed_string( "Gate" ) );
}

/** @brief [WorldCatalogTest] 데이터 레이어 이름은 `DataLayer` 만, 꼭 적는다 */
SW_TEST_CASE( WorldCatalogTest, LayerFieldBelongsToDataLayerEntry )
{
    SW_EXPECT_TRUE( Util::isAccepted( R"(<World id="night" map="testproject/town.scene.xml" entry="DataLayer" layer="Night"/>)" ) );
    SW_EXPECT_LOG( "WorldCatalog.LayerField" );
    SW_EXPECT_FALSE( Util::isAccepted( R"(<World id="night" map="testproject/town.scene.xml" entry="DataLayer"/>)" ) );
    SW_EXPECT_LOG( "WorldCatalog.LayerField" );
    SW_EXPECT_FALSE( Util::isAccepted( R"(<World id="night" map="testproject/town.scene.xml" entry="SceneSwitch" layer="Night"/>)" ) );
}

/** @brief [WorldCatalogTest] 얹을 자리는 `SubLevel` 만 적는다 */
SW_TEST_CASE( WorldCatalogTest, PlacementBelongsToSubLevelEntry )
{
    SW_EXPECT_TRUE( Util::isAccepted( R"(<World id="shop" map="testproject/shop.scene.xml" entry="SubLevel" position="10, 0, 0"/>)" ) );
    SW_EXPECT_LOG( "WorldCatalog.PlacementField" );
    SW_EXPECT_FALSE( Util::isAccepted( R"(<World id="shop" map="testproject/shop.scene.xml" entry="SceneSwitch" position="10, 0, 0"/>)" ) );
}

/** @brief [WorldCatalogTest] 데이터 레이어의 상태는 바탕 씬이 들므로 따로 적은 수명 · 되돌리는 때를 받지 않는다 */
SW_TEST_CASE( WorldCatalogTest, DataLayerHasNoLifetimeOfItsOwn )
{
    for ( const string_view field : { R"(lifetime="Session")", R"(reset="GameDay")" } )
    {
        SW_EXPECT_LOG( "WorldCatalog.LayerLifetime" );
        const string line = StringBuilder<constant::buffer::kMax256>{}.appendFormat( R"(<World id="night" map="testproject/town.scene.xml" entry="DataLayer" layer="Night" %#/>)", field ).toString();
        SW_EXPECT_FALSE( Util::isAccepted( line ) );
    }
}

/**
 * @brief [WorldCatalogTest] 제 시계를 가진 월드(`carryProgress="false"`)는 날짜로 되돌리지 않는다
 * @details 결함: 떠난 날은 안의 시계로 적고 돌아올 때는 바깥 시계로 견줘, 하루가 지나지 않아도 처음으로 돌아가거나 며칠이 지나도 그대로였다.
 */
SW_TEST_CASE( WorldCatalogTest, DayResetNeedsTheSharedClock )
{
    SW_EXPECT_TRUE( Util::isAccepted( R"(<World id="mine" map="testproject/mine.scene.xml" entry="SceneSwitch" reset="GameDay" carryPlayer="false"/>)" ) );
    SW_EXPECT_TRUE( Util::isAccepted( R"(<World id="mine" map="testproject/mine.scene.xml" entry="SceneSwitch" reset="EveryEntry" carryProgress="false"/>)" ) );
    SW_EXPECT_LOG( "WorldCatalog.ResetClock" );
    SW_EXPECT_FALSE( Util::isAccepted( R"(<World id="mine" map="testproject/mine.scene.xml" entry="SceneSwitch" reset="GameDay" carryProgress="false"/>)" ) );
}

/** @brief [WorldCatalogTest] 데려가기 칸은 씬을 바꾸는 월드만 적는다 — 하위 레벨은 플레이어가 선 씬에 얹혀 적어도 듣지 않는다 */
SW_TEST_CASE( WorldCatalogTest, CarryBelongsToEntriesThatOpenAScene )
{
    for ( const string_view field : { R"(carryProgress="false")", R"(carryPlayer="false")" } )
    {
        const auto makeLine = [field]( string_view entry )
        { return StringBuilder<constant::buffer::kMax256>{}.appendFormat( R"(<World id="shop" map="testproject/shop.scene.xml" %# %#/>)", entry, field ).toString(); };
        SW_EXPECT_TRUE( Util::isAccepted( makeLine( R"(entry="SceneSwitch")" ) ) );
        SW_EXPECT_TRUE( Util::isAccepted( makeLine( R"(entry="DataLayer" layer="Night")" ) ) );
        SW_EXPECT_LOG( "WorldCatalog.CarryField" );
        SW_EXPECT_FALSE( Util::isAccepted( makeLine( R"(entry="SubLevel")" ) ) );
    }
}

/** @brief [WorldCatalogTest] 한 월드의 입구 이름이 겹치거나, 한 씬을 두 월드가 바꿔 열거나, id 가 겹치면 읽기 오류다. 하위 레벨 · 데이터 레이어는 씬을 나눈다 */
SW_TEST_CASE( WorldCatalogTest, RepeatedEntranceSceneAndIDAreReadErrors )
{
    SW_EXPECT_LOG( "WorldCatalog.RepeatedEntrance" );
    SW_EXPECT_FALSE( Util::isAccepted( R"(<World id="mine" map="testproject/mine.scene.xml" entry="SceneSwitch"><Entrance name="gate" object="A"/><Entrance name="gate" object="B"/></World>)" ) );
    SW_EXPECT_LOG( "WorldCatalog.SceneTaken" );
    SW_EXPECT_FALSE( Util::isAccepted( R"(<World id="east" map="testproject/town.scene.xml" entry="SceneSwitch"/><World id="west" map="testproject/town.scene.xml" entry="Streaming"/>)" ) );
    SW_EXPECT_TRUE( Util::isAccepted( R"(<World id="town" map="testproject/town.scene.xml" entry="SceneSwitch"/><World id="night" map="testproject/town.scene.xml" entry="DataLayer" layer="Night"/>)" ) );
    SW_EXPECT_LOG( "GameDataXML.DuplicateID" );
    SW_EXPECT_FALSE( Util::isAccepted( R"(<World id="town" map="testproject/a.scene.xml" entry="SceneSwitch"/><World id="town" map="testproject/b.scene.xml" entry="SceneSwitch"/>)" ) );
}

/** @brief [WorldCatalogTest] 대체 입구(`fallback`)는 같은 월드의 입구여야 한다(`data_catalog_references.xml` 의 Worlds 줄) */
SW_TEST_CASE( WorldCatalogTest, FallbackNamesAnEntranceOfTheSameWorld )
{
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    SW_EXPECT_FALSE( Util::isAccepted( R"(<World id="town" map="testproject/town.scene.xml" entry="SceneSwitch" fallback="gate"/><World id="mine" map="testproject/mine.scene.xml" entry="SceneSwitch"><Entrance name="gate" object="Gate"/></World>)" ) );
}

/** @brief [WorldCatalogTest] 맵이나 여는 방식을 빠뜨리면 읽기 오류다(기본값으로 열지 않는다) */
SW_TEST_CASE( WorldCatalogTest, MissingMapOrEntryIsReadError )
{
    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" );
    SW_EXPECT_FALSE( Util::isAccepted( R"(<World id="mine" entry="SceneSwitch"/>)" ) );
    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" );
    SW_EXPECT_FALSE( Util::isAccepted( R"(<World id="mine" map="testproject/mine.scene.xml"/>)" ) );
}

/** @brief [WorldCatalogTest] 게임이 함께 싣는 두 팩은 월드 id 와 바꿔 여는 씬을 나누지 못한다 */
SW_TEST_CASE( WorldCatalogTest, TwoPacksMayNotShareAWorldOrAScene )
{
    WorldCatalog base;
    WorldCatalog sameID;
    WorldCatalog sameScene;
    WorldCatalog other;
    SW_REQUIRE_TRUE( Util::load( R"(<World id="town" map="testproject/town.scene.xml" entry="SceneSwitch"/>)", base ) );
    SW_REQUIRE_TRUE( Util::load( R"(<World id="town" map="testproject/other.scene.xml" entry="SceneSwitch"/>)", sameID ) );
    SW_REQUIRE_TRUE( Util::load( R"(<World id="city" map="testproject/town.scene.xml" entry="SceneSwitch"/>)", sameScene ) );
    SW_REQUIRE_TRUE( Util::load( R"(<World id="mine" map="testproject/mine.scene.xml" entry="SceneSwitch"/>)", other ) );
    SW_EXPECT_FALSE( sameID.validateDistinctFrom( base ).has_value() );
    SW_EXPECT_FALSE( sameScene.validateDistinctFrom( base ).has_value() );
    SW_EXPECT_TRUE( other.validateDistinctFrom( base ).has_value() );
}

/** @brief [WorldCatalogTest] 견본을 읽어 다시 쓴 줄은 견본과 꼴이 같다 — 읽는 칸을 쓰기가 잃지 않는다 */
SW_TEST_CASE( WorldCatalogTest, WorldSurvivesRewrite )
{
    FormatRoundTripTestUtil::expectXMLSurvivesRewrite( "sw::WorldDef",
                                                       R"(<World map="testproject/mine.scene.xml" entry="SubLevel" id="mine" lifetime="Run" sharing="Party" reset="GameDay" fallback="gate" carryProgress="false" carryPlayer="false" neighbors="town" layer="Night" position="1, 2, 3" rotation="0, 0.5, 0" disconnectedLinger="10" when="open"><Entrance name="gate" object="MineGate"/></World>)" );
}

/** @brief [WorldCatalogTest] 데이터 레이어를 쓰는 씬은 하위 레벨로, 셀을 나눈 씬은 회전한 하위 레벨로, 스트리밍하지 않는 씬은 `Streaming` 으로 열 수 없다 */
SW_TEST_CASE( WorldCatalogTest, SceneMustSuitTheEntryMode )
{
    const SceneDocument plain   = Util::makeMap();
    SceneDocument       layered = Util::makeMap();
    SceneDataLayerDef   night;
    night._name = "Night";
    layered._sceneSettings._listDataLayer.push_back( night );
    SceneDocument streaming              = Util::makeMap();
    streaming._sceneSettings._bStreaming = true;
    WorldDef       subLevel              = Util::makeWorld( SceneEntryMode::SubLevel );
    WorldDef       dataLayer             = Util::makeWorld( SceneEntryMode::DataLayer );
    const WorldDef streamingWorld        = Util::makeWorld( SceneEntryMode::Streaming );
    dataLayer._layer                     = "Night";
    SW_EXPECT_TRUE( subLevel.validateScene( plain ) );
    SW_EXPECT_TRUE( subLevel.validateScene( streaming ) );
    SW_EXPECT_TRUE( dataLayer.validateScene( layered ) );
    SW_EXPECT_TRUE( streamingWorld.validateScene( streaming ) );

    SW_EXPECT_LOG( "WorldDef.SubLevelWithLayers" );
    SW_EXPECT_FALSE( subLevel.validateScene( layered ) );
    SW_EXPECT_LOG( "WorldDef.LayerMissing" );
    SW_EXPECT_FALSE( dataLayer.validateScene( plain ) );
    SW_EXPECT_LOG( "WorldDef.SceneNotStreaming" );
    SW_EXPECT_FALSE( streamingWorld.validateScene( plain ) );
    subLevel._rotation = float3{ 0.0f, 0.5f, 0.0f };
    SW_EXPECT_TRUE( subLevel.validateScene( plain ) );
    SW_EXPECT_LOG( "WorldDef.RotatedCells" );
    SW_EXPECT_FALSE( subLevel.validateScene( streaming ) );
}

/** @brief [WorldCatalogTest] 입구가 가리키는 오브젝트는 맵 씬에 있고, 스트리밍 셀에 들지 않아야 한다 */
SW_TEST_CASE( WorldCatalogTest, EntranceObjectMustExist )
{
    WorldDef         world = Util::makeWorld( SceneEntryMode::SceneSwitch );
    WorldEntranceDef entrance;
    entrance._id     = hashed_string( "gate" );
    entrance._object = hashed_string( "Gate" );
    world._listEntrance.push_back( entrance );
    SW_EXPECT_TRUE( world.validateScene( Util::makeMap() ) );
    world._listEntrance[0]._object = hashed_string( "Roof" );
    SW_EXPECT_LOG( "WorldDef.EntranceObjectMissing" );
    SW_EXPECT_FALSE( world.validateScene( Util::makeMap() ) );

    SceneDocument split = Util::makeMap();
    split._listStreamingCell.emplace_back()._listGameObjectNode.push_back( test::SceneTestNode::make( 2, "Roof", "50,0,0" ) );
    SW_EXPECT_LOG( "WorldDef.EntranceInStreamingCell" );
    SW_EXPECT_FALSE( world.validateScene( split ) );
}

SW_TEST_FILE_END()
