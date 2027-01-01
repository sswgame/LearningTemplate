#include "pch.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include "Core/Base/expected.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/SeaVoyage/SeaVoyageCatalog.h"
#include "Game/Framework/Kits/Genre/Action/SeaVoyage/SeaVoyageSimulation.h"
#include "Game/Framework/Kits/Genre/Action/SeaVoyage/SeaVoyageSnapshot.h"
#include "Game/Framework/Runtime/Base/Network/NetSelfPose.h"


SW_TEST_FILE_BEGIN( TestSeaVoyageCatalog )
using namespace sw;

namespace
{
    /** @struct SeaVoyageSimulationTestAccess @brief `SeaVoyageSimulation` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SeaVoyageSimulationTestAccess
    {
        static constexpr const utf8* kComputeHelm = "computeHelm";
        static constexpr const utf8* kAssignCrew = "assignCrew";

        static void         computeHelm( const SeaPose& self, const SeaPose& target, float32 range, float32& outRudder, float32& outThrottle ) { test::ReflectedMethod<void( const SeaPose&, const SeaPose&, float32, float32&, float32& )>::callStatic<SeaVoyageSimulation>( kComputeHelm, self, target, range, outRudder, outThrottle ); }
        static SeaCrewTasks assignCrew( const SeaShip& ship, int32 crew, bool bBoarding ) { return test::ReflectedMethod<SeaCrewTasks( const SeaShip&, int32, bool )>::callStatic<SeaVoyageSimulation>( kAssignCrew, ship, crew, bBoarding ); }
    };

    struct SeaVoyageCatalogTestInternal
    {
        static constexpr float32 kStep = 0.1f;

        static sw::hashed_string getCurrency() { return sw::hashed_string( "Doubloon" ); }

        static sw::SeaPose makePose( float32 x, float32 z )
        {
            sw::SeaPose pose;
            pose._position = sw::float2{ x, z };
            return pose;
        }

        static void run( sw::SeaVoyageSimulation& simulation, const sw::SeaVoyageCommand& orders, int32 stepCount )
        {
            for ( int32 step = 0; step < stepCount; ++step )
            {
                simulation.step( orders, kStep );
            }
        }

        /** @brief 적을 멀리 두고 낚싯줄을 던진 판으로 만듭니다. */
        static void castLine( sw::SeaVoyageSimulation& outSimulation, const sw::SeaShipDef& ship )
        {
            outSimulation.initialize( ship, ship, getCurrency(), {} );
            outSimulation.setPose( sw::SeaVoyageSimulation::kEnemyShip, makePose( 500.0f, 0.0f ) );
            sw::SeaVoyageCommand fish;
            fish._bFish = SW_TRUE;
            outSimulation.step( fish, kStep );
        }

        /** @brief 입질이 @p bBiting 이 될 때까지 돌린 걸음 수입니다. 0.1 초는 float 로 정확하지 않아 걸음 수를 상수로 적지 않고 셉니다. */
        static sw::optional<int32> runUntilBiting( sw::SeaVoyageSimulation& simulation, bool bBiting )
        {
            for ( int32 step = 1; step <= 100; ++step )
            {
                simulation.step( sw::SeaVoyageCommand{}, kStep );
                if ( simulation.isBiting() == bBiting )
                    return step;
            }
            return sw::nullopt;
        }
    };
} // namespace

/**
 * @brief [SeaVoyageCatalogTest] 배 · 지점을 읽어 키로 찾고, 겹친 id 가 있는 파일은 거절한다
 */
SW_TEST_CASE( SeaVoyageCatalogTest, ReadsShipsAndSitesAndRejectsDuplicates )
{
    sw::SeaVoyageCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<SeaVoyageCatalog currency="Doubloon"><Ship id="sloop" name="Sloop" cannonsPerSide="3"/><Site id="quay" name="Quay" x="5" z="9"/></SeaVoyageCatalog>)",
                                                   "SeaVoyageCatalogTest" ) );
    const sw::SeaShipDef* pShip = catalog.findShip( sw::hashed_string( "sloop" ) );
    SW_REQUIRE_TRUE( pShip != nullptr );
    SW_EXPECT_TRUE( pShip->_cannonsPerSide == 3 );
    SW_EXPECT_TRUE( catalog.getCurrency() == SeaVoyageCatalogTestInternal::getCurrency() );
    SW_REQUIRE_TRUE( catalog.getSites().size() == 1 );
    SW_EXPECT_TRUE( catalog.getSites()[0]._z == 9.0f );

    SW_EXPECT_LOG( "GameDataXML.DuplicateID" );
    sw::SeaVoyageCatalog duplicated;
    SW_EXPECT_FALSE( duplicated.loadFromDetachedText( R"(<SeaVoyageCatalog currency="Doubloon"><Ship id="a" name="A"/><Ship id="a" name="B"/></SeaVoyageCatalog>)", "SeaVoyageCatalogTest" ) );
}

/**
 * @brief [SeaVoyageCatalogTest] 선원이나 떠 있는 포탄이 상태 본문의 칸을 넘을 수 있는 배는 읽기에서 거절한다 — 복제가 잘라 보낼 것이 없다
 */
SW_TEST_CASE( SeaVoyageCatalogTest, RejectsShipsThatDoNotFitTheSnapshot )
{
    SW_EXPECT_LOG( "SeaVoyage.TooMuchCrew" );
    sw::SeaVoyageCatalog crowded;
    SW_EXPECT_FALSE( crowded.loadFromDetachedText( R"(<SeaVoyageCatalog currency="Doubloon"><Ship id="ark" name="Ark" crewCount="60"/><Upgrade id="hands" name="Hands" crew="5"/></SeaVoyageCatalog>)",
                                                   "SeaVoyageCatalogTest" ) );

    SW_EXPECT_LOG( "SeaVoyage.TooManyBalls" );
    sw::SeaVoyageCatalog broadside;
    SW_EXPECT_FALSE( broadside.loadFromDetachedText( R"(<SeaVoyageCatalog currency="Doubloon"><Ship id="fort" name="Fort" cannonsPerSide="17"/></SeaVoyageCatalog>)", "SeaVoyageCatalogTest" ) );
    sw::SeaVoyageCatalog fitting;
    SW_EXPECT_TRUE( fitting.loadFromDetachedText( R"(<SeaVoyageCatalog currency="Doubloon"><Ship id="frigate" name="Frigate" cannonsPerSide="16" crewCount="64"/></SeaVoyageCatalog>)", "SeaVoyageCatalogTest" ) );
}

/**
 * @brief [SeaVoyageSimulationTest] 현측이 겨눠야 포가 나가고, 맞은 칸이 새어 침수가 쌓이며 선원은 구멍부터 막는다
 */
SW_TEST_CASE( SeaVoyageSimulationTest, BroadsideBreachesAndCrewRepairs )
{
    sw::SeaShipDef ship;
    sw::SeaShipDef target  = ship;
    target._repairRate     = 0.0f;
    target._bailRate       = 0.0f;
    target._cannonsPerSide = 0;
    sw::SeaVoyageSimulation simulation;
    simulation.initialize( ship, target, SeaVoyageCatalogTestInternal::getCurrency(), {} );
    sw::SeaVoyageCommand fire;
    fire._bFire = SW_TRUE;

    simulation.setPose( sw::SeaVoyageSimulation::kEnemyShip, SeaVoyageCatalogTestInternal::makePose( 0.0f, 20.0f ) ); // 정면은 현측이 아니다
    SeaVoyageCatalogTestInternal::run( simulation, fire, 20 );
    SW_EXPECT_TRUE( simulation.getHitCount() == 0 );

    simulation.setPose( sw::SeaVoyageSimulation::kEnemyShip, SeaVoyageCatalogTestInternal::makePose( 20.0f, 0.0f ) );
    SeaVoyageCatalogTestInternal::run( simulation, fire, 30 );
    const sw::SeaShip& enemy = simulation.getShip( sw::SeaVoyageSimulation::kEnemyShip );
    SW_EXPECT_TRUE( simulation.getHitCount() > 0 );
    SW_EXPECT_TRUE( enemy.computeHull() < 1.0f );
    SW_EXPECT_TRUE( enemy.computeFlood() > 0.0f );

    const sw::SeaCrewTasks tasks = SeaVoyageSimulationTestAccess::assignCrew( enemy, 4, false );
    SW_EXPECT_TRUE( tasks._repair > 0 );
    SW_EXPECT_TRUE( tasks._repair + tasks._bail + tasks._gun == 4 );
    SW_EXPECT_TRUE( SeaVoyageSimulationTestAccess::assignCrew( enemy, 4, true )._fight == 4 );
}

/**
 * @brief [SeaVoyageSimulationTest] 가까이 붙으면 갑판 좌표에서 싸워 적선을 빼앗는다. 배가 돌아도 갑판 자리는 같다
 */
SW_TEST_CASE( SeaVoyageSimulationTest, BoardingFightsInDeckSpace )
{
    sw::SeaShipDef ship;
    ship._crewCount     = 6;
    sw::SeaShipDef weak = ship;
    weak._crewCount     = 1;
    weak._crewHealth    = 10.0f;
    sw::SeaVoyageSimulation simulation;
    simulation.initialize( ship, weak, SeaVoyageCatalogTestInternal::getCurrency(), {} );
    simulation.setPose( sw::SeaVoyageSimulation::kEnemyShip, SeaVoyageCatalogTestInternal::makePose( 4.0f, 0.0f ) );
    sw::SeaVoyageCommand attack;
    attack._bAttack = SW_TRUE;
    SeaVoyageCatalogTestInternal::run( simulation, attack, 80 );
    SW_EXPECT_TRUE( simulation.isCaptured() );
    SW_EXPECT_FALSE( simulation.isBoarding() );

    sw::SeaPose turned;
    turned._position      = sw::float2{ 10.0f, 0.0f };
    turned._forward       = sw::float2{ 1.0f, 0.0f };
    const sw::float2 deck = sw::SeaVoyageSimulation::toDeck( turned, sw::float2{ 12.0f, -1.0f } );
    SW_EXPECT_TRUE( deck._x == 1.0f && deck._y == 2.0f );
}

/**
 * @brief [SeaVoyageSimulationTest] 닻을 내려야 잠수가 되고, 난파선 바닥에 닿으면 보물을 얻는다
 */
SW_TEST_CASE( SeaVoyageSimulationTest, AnchorAllowsDiveForTreasure )
{
    sw::SeaShipDef ship;
    sw::SeaSiteDef wreck;
    wreck._treasure = 40;
    sw::SeaIslandDef island; // 물가가 난파선 옆이라 바닥이 3 m 다
    island._x      = -16.0f;
    island._radius = 10.0f;
    sw::SeaVoyageSimulation simulation;
    simulation.initialize( ship, ship, SeaVoyageCatalogTestInternal::getCurrency(), { wreck }, { island } );
    simulation.setPose( sw::SeaVoyageSimulation::kEnemyShip, SeaVoyageCatalogTestInternal::makePose( 500.0f, 0.0f ) );
    sw::SeaVoyageCommand dive;
    dive._bDive = SW_TRUE;
    simulation.step( dive, SeaVoyageCatalogTestInternal::kStep );
    SW_EXPECT_FALSE( simulation.isDiving() ); // 닻 없이는 내려가지 않는다
    SW_EXPECT_TRUE( simulation.getChartedCount() == 1 );

    simulation.setAnchorDown( true );
    simulation.step( dive, SeaVoyageCatalogTestInternal::kStep );
    SW_REQUIRE_TRUE( simulation.isDiving() );
    SeaVoyageCatalogTestInternal::run( simulation, sw::SeaVoyageCommand{}, 40 );
    SW_EXPECT_TRUE( simulation.getGold() == 40 );
    SW_EXPECT_TRUE( simulation.getBreath() < 1.0f );
    simulation.step( dive, SeaVoyageCatalogTestInternal::kStep );
    SW_EXPECT_FALSE( simulation.isDiving() );
}

/**
 * @brief [SeaVoyageSimulationTest] 숨이 다하면 다치고 갑판으로 떠오르며, 판은 이어진다
 */
SW_TEST_CASE( SeaVoyageSimulationTest, OutOfBreathHurtsAndSurfaces )
{
    sw::SeaShipDef ship;
    sw::SeaSiteDef wreck;
    wreck._treasure = 40;
    sw::SeaIslandDef island; // 물가가 난파선 옆이라 닻이 닿는다
    island._x      = -16.0f;
    island._radius = 10.0f;
    sw::SeaVoyageSimulation simulation;
    simulation.initialize( ship, ship, SeaVoyageCatalogTestInternal::getCurrency(), { wreck }, { island } );
    simulation.setPose( sw::SeaVoyageSimulation::kEnemyShip, SeaVoyageCatalogTestInternal::makePose( 500.0f, 0.0f ) );
    simulation.setAnchorDown( true );
    sw::SeaVoyageCommand dive;
    dive._bDive = SW_TRUE;
    simulation.step( dive, SeaVoyageCatalogTestInternal::kStep );
    SW_REQUIRE_TRUE( simulation.isDiving() );
    const float32 healthBefore = simulation.getPlayer()._health;
    const int32   breathSteps  = static_cast<int32>( sw::SeaVoyageSimulation::kBreathTime.toSecondsFloat32() / SeaVoyageCatalogTestInternal::kStep );
    SeaVoyageCatalogTestInternal::run( simulation, sw::SeaVoyageCommand{}, breathSteps - 10 );
    SW_EXPECT_TRUE( simulation.isDiving() );
    SeaVoyageCatalogTestInternal::run( simulation, sw::SeaVoyageCommand{}, 20 );
    SW_EXPECT_FALSE( simulation.isDiving() );
    SW_EXPECT_NEAR( healthBefore - 25.0f, simulation.getPlayer()._health, 0.01f );
    SW_EXPECT_FALSE( simulation.isCaptured() );
    SW_EXPECT_FALSE( simulation.getShip( sw::SeaVoyageSimulation::kPlayerShip ).isSunk() );
}

/**
 * @brief [SeaVoyageSimulationTest] 깊은 바다에서는 닻이 닿지 않고, 흘수보다 얕은 곳에서 밀면 선수가 긁힌다
 */
SW_TEST_CASE( SeaVoyageSimulationTest, SeabedDecidesAnchorAndGrounding )
{
    sw::SeaShipDef   ship;
    sw::SeaIslandDef island;
    island._radius = 10.0f;
    sw::SeaVoyageSimulation simulation;
    simulation.initialize( ship, ship, SeaVoyageCatalogTestInternal::getCurrency(), {}, { island } );
    simulation.setAnchorDown( true );
    simulation.setPose( sw::SeaVoyageSimulation::kPlayerShip, SeaVoyageCatalogTestInternal::makePose( 100.0f, 0.0f ) );
    SW_EXPECT_FALSE( simulation.doesAnchorHold() );
    SW_EXPECT_FALSE( simulation.isAground( sw::SeaVoyageSimulation::kPlayerShip ) );

    sw::SeaPose shoal = SeaVoyageCatalogTestInternal::makePose( 11.0f, 0.0f ); // 물가에서 1 m — 수심 0.5 m
    shoal._speed      = 2.0f;
    simulation.setPose( sw::SeaVoyageSimulation::kPlayerShip, shoal );
    simulation.step( sw::SeaVoyageCommand{}, SeaVoyageCatalogTestInternal::kStep );
    SW_EXPECT_TRUE( simulation.doesAnchorHold() );
    SW_EXPECT_TRUE( simulation.isAground( sw::SeaVoyageSimulation::kPlayerShip ) );
    SW_EXPECT_TRUE( simulation.getShip( sw::SeaVoyageSimulation::kPlayerShip ).computeHull() < 1.0f );
}

/**
 * @brief [SeaVoyageSimulationTest] 붙으러 온 적은 내 갑판으로 건너오고, 막아 내면 이긴다
 */
SW_TEST_CASE( SeaVoyageSimulationTest, LargerCrewRaidsPlayerDeck )
{
    sw::SeaShipDef ship;
    ship._crewCount        = 2;
    ship._crewDamage       = 30.0f;
    sw::SeaShipDef raider  = ship;
    raider._crewHealth     = 5.0f;
    raider._closeInDelay   = sw::Duration::fromMilliseconds( 50 );
    raider._crewDamage     = 1.0f;
    raider._cannonsPerSide = 0;
    sw::SeaVoyageSimulation simulation;
    simulation.initialize( ship, raider, SeaVoyageCatalogTestInternal::getCurrency(), {} );
    // 멀리 둔 채 교전 시간을 보낸 뒤 붙인다 — 붙으러 오기 전에 갈고리 거리 안이면 내가 건너간다
    simulation.setPose( sw::SeaVoyageSimulation::kEnemyShip, SeaVoyageCatalogTestInternal::makePose( 500.0f, 0.0f ) );
    simulation.step( sw::SeaVoyageCommand{}, SeaVoyageCatalogTestInternal::kStep );
    simulation.setPose( sw::SeaVoyageSimulation::kEnemyShip, SeaVoyageCatalogTestInternal::makePose( 4.0f, 0.0f ) );
    simulation.step( sw::SeaVoyageCommand{}, SeaVoyageCatalogTestInternal::kStep );
    SW_REQUIRE_TRUE( simulation.isRaided() );
    SW_EXPECT_TRUE( simulation.getPlayerDeck() == sw::SeaVoyageSimulation::kPlayerShip );
    SW_EXPECT_TRUE( simulation.getBoarders().size() == 2 );
    SeaVoyageCatalogTestInternal::run( simulation, sw::SeaVoyageCommand{}, 80 );
    SW_EXPECT_TRUE( simulation.isCaptured() );
    SW_EXPECT_FALSE( simulation.isBoarding() );
}

/**
 * @brief [SeaVoyageSimulationTest] 입질 때 챈 것만 잡히고, 항구에 닻을 내리고 정박하면 수리한다
 */
SW_TEST_CASE( SeaVoyageSimulationTest, FishesOnBiteAndDocksAtAnchor )
{
    sw::SeaShipDef   ship;
    sw::SeaSiteDef   port;
    sw::SeaIslandDef island;
    island._x      = 20.0f;
    island._radius = 10.0f;
    sw::SeaVoyageSimulation simulation;
    simulation.initialize( ship, ship, SeaVoyageCatalogTestInternal::getCurrency(), { port }, { island } );
    simulation.setPose( sw::SeaVoyageSimulation::kEnemyShip, SeaVoyageCatalogTestInternal::makePose( 500.0f, 0.0f ) );

    sw::SeaVoyageCommand fish;
    fish._bFish = SW_TRUE;
    simulation.step( fish, SeaVoyageCatalogTestInternal::kStep );
    simulation.step( fish, SeaVoyageCatalogTestInternal::kStep ); // 입질 전에 채면 놓친다
    SW_EXPECT_TRUE( simulation.getFishCount() == 0 );
    simulation.step( fish, SeaVoyageCatalogTestInternal::kStep );
    SeaVoyageCatalogTestInternal::run( simulation, sw::SeaVoyageCommand{}, 35 );
    SW_REQUIRE_TRUE( simulation.isBiting() );
    sw::SeaVoyageSnapshot snapshot;
    simulation.makeSnapshot( snapshot );
    sw::SeaVoyageSimulation client; // 규칙을 돌리지 않는 쪽도 입질을 본다
    client.initialize( ship, ship, SeaVoyageCatalogTestInternal::getCurrency(), { port }, { island } );
    SW_REQUIRE_TRUE( client.applySnapshot( snapshot ) );
    SW_EXPECT_TRUE( client.isBiting() );
    simulation.step( fish, SeaVoyageCatalogTestInternal::kStep );
    SW_EXPECT_TRUE( simulation.getFishCount() == 1 );
    simulation.makeSnapshot( snapshot );
    SW_REQUIRE_TRUE( client.applySnapshot( snapshot ) );
    SW_EXPECT_FALSE( client.isBiting() );

    sw::SeaVoyageCommand dock;
    dock._bDock = SW_TRUE;
    simulation.step( dock, SeaVoyageCatalogTestInternal::kStep );
    SW_EXPECT_TRUE( simulation.getDockCount() == 0 ); // 닻 없이는 정박하지 않는다
    simulation.setAnchorDown( true );
    simulation.step( dock, SeaVoyageCatalogTestInternal::kStep );
    SW_EXPECT_TRUE( simulation.getDockCount() == 1 );
}

/**
 * @brief [SeaVoyageSimulationTest] 입질이 막 시작하는 걸음에 채면 잡힌다
 */
SW_TEST_CASE( SeaVoyageSimulationTest, PullOnTheStepTheBiteStartsCatches )
{
    sw::SeaShipDef          ship;
    sw::SeaVoyageSimulation probe;
    SeaVoyageCatalogTestInternal::castLine( probe, ship );
    const sw::optional<int32> openStep = SeaVoyageCatalogTestInternal::runUntilBiting( probe, true );
    SW_REQUIRE_TRUE( openStep.has_value() );

    sw::SeaVoyageSimulation simulation;
    SeaVoyageCatalogTestInternal::castLine( simulation, ship );
    SeaVoyageCatalogTestInternal::run( simulation, sw::SeaVoyageCommand{}, *openStep - 1 );
    SW_REQUIRE_FALSE( simulation.isBiting() );
    sw::SeaVoyageCommand fish;
    fish._bFish = SW_TRUE;
    simulation.step( fish, SeaVoyageCatalogTestInternal::kStep );
    SW_EXPECT_EQUAL( simulation.getFishCount(), 1 );
}

/**
 * @brief [SeaVoyageSimulationTest] 입질이 끝나는 걸음에 채면 놓친다
 */
SW_TEST_CASE( SeaVoyageSimulationTest, PullOnTheStepTheBiteEndsMisses )
{
    sw::SeaShipDef          ship;
    sw::SeaVoyageSimulation probe;
    SeaVoyageCatalogTestInternal::castLine( probe, ship );
    const sw::optional<int32> openStep = SeaVoyageCatalogTestInternal::runUntilBiting( probe, true );
    SW_REQUIRE_TRUE( openStep.has_value() );
    const sw::optional<int32> openLength = SeaVoyageCatalogTestInternal::runUntilBiting( probe, false );
    SW_REQUIRE_TRUE( openLength.has_value() );

    sw::SeaVoyageSimulation simulation;
    SeaVoyageCatalogTestInternal::castLine( simulation, ship );
    SeaVoyageCatalogTestInternal::run( simulation, sw::SeaVoyageCommand{}, *openStep + *openLength - 1 );
    SW_REQUIRE_TRUE( simulation.isBiting() ); // 아직 열린 마지막 화면이다
    sw::SeaVoyageCommand fish;
    fish._bFish = SW_TRUE;
    simulation.step( fish, SeaVoyageCatalogTestInternal::kStep );
    SW_EXPECT_EQUAL( simulation.getFishCount(), 0 );
    SW_EXPECT_FALSE( simulation.isBiting() );
}

/**
 * @brief [SeaVoyageSimulationTest] 적 조타는 멀면 뱃머리를 돌려 다가가고, 가까우면 현측을 돌린다
 */
SW_TEST_CASE( SeaVoyageSimulationTest, HelmApproachesThenTurnsBroadside )
{
    const sw::SeaPose self = SeaVoyageCatalogTestInternal::makePose( 0.0f, 0.0f );
    float32           rudder{};
    float32           throttle{};
    SeaVoyageSimulationTestAccess::computeHelm( self, SeaVoyageCatalogTestInternal::makePose( 30.0f, 30.0f ), 40.0f, rudder, throttle );
    SW_EXPECT_TRUE( rudder > 0.0f );
    SW_EXPECT_TRUE( throttle == 1.0f );
    SeaVoyageSimulationTestAccess::computeHelm( self, SeaVoyageCatalogTestInternal::makePose( 1.0f, 10.0f ), 40.0f, rudder, throttle );
    SW_EXPECT_TRUE( rudder < 0.0f );
    SW_EXPECT_TRUE( throttle < 1.0f );
    // 뒤에 있는 표적에는 가까운 쪽으로 돈다 — 왼쪽 뒤면 왼쪽, 오른쪽 뒤면 오른쪽이다.
    SeaVoyageSimulationTestAccess::computeHelm( self, SeaVoyageCatalogTestInternal::makePose( -24.0f, -8.0f ), 40.0f, rudder, throttle );
    SW_EXPECT_TRUE( rudder == -1.0f );
    SeaVoyageSimulationTestAccess::computeHelm( self, SeaVoyageCatalogTestInternal::makePose( 24.0f, -8.0f ), 40.0f, rudder, throttle );
    SW_EXPECT_TRUE( rudder == 1.0f );
}

/**
 * @brief [SeaVoyageSimulationTest] 얹힌 적은 흘수를 막 넘은 자리에서 멈추지 않고 여유 수심까지 후진한 뒤 다시 다가온다. 뱃머리가 깊은 쪽이면 전진해 나온다
 */
SW_TEST_CASE( SeaVoyageSimulationTest, GroundedHelmBacksOffWithMargin )
{
    sw::SeaShipDef   ship; // 흘수 1.2 m
    sw::SeaIslandDef island;
    island._radius = 10.0f; // 물가에서 1 m 나갈 때마다 0.5 m 깊어진다
    sw::SeaVoyageSimulation simulation;
    simulation.initialize( ship, ship, SeaVoyageCatalogTestInternal::getCurrency(), {}, { island } );
    simulation.setPose( sw::SeaVoyageSimulation::kPlayerShip, SeaVoyageCatalogTestInternal::makePose( -60.0f, 0.0f ) );
    const sw::SeaShip& enemy  = simulation.getShip( sw::SeaVoyageSimulation::kEnemyShip );
    sw::SeaPose        toward = SeaVoyageCatalogTestInternal::makePose( 13.0f, 0.0f ); // 수심 1.5 m, 섬 너머 플레이어를 본다
    toward._forward           = sw::float2{ -1.0f, 0.0f };
    simulation.setPose( sw::SeaVoyageSimulation::kEnemyShip, toward );
    simulation.step( sw::SeaVoyageCommand{}, SeaVoyageCatalogTestInternal::kStep );
    SW_EXPECT_TRUE( enemy._throttle > 0.0f ); // 얹히기 전에는 다가간다

    toward._position._x = 11.0f; // 수심 0.5 m
    simulation.setPose( sw::SeaVoyageSimulation::kEnemyShip, toward );
    simulation.step( sw::SeaVoyageCommand{}, SeaVoyageCatalogTestInternal::kStep );
    SW_EXPECT_TRUE( enemy._throttle < 0.0f );
    toward._position._x = 13.0f; // 흘수는 넘었지만 여유가 없다
    simulation.setPose( sw::SeaVoyageSimulation::kEnemyShip, toward );
    simulation.step( sw::SeaVoyageCommand{}, SeaVoyageCatalogTestInternal::kStep );
    SW_EXPECT_TRUE( enemy._throttle < 0.0f );
    toward._position._x = 16.0f; // 수심 3 m
    simulation.setPose( sw::SeaVoyageSimulation::kEnemyShip, toward );
    simulation.step( sw::SeaVoyageCommand{}, SeaVoyageCatalogTestInternal::kStep );
    SW_EXPECT_TRUE( enemy._throttle > 0.0f );

    sw::SeaPose away = SeaVoyageCatalogTestInternal::makePose( 11.0f, 0.0f );
    away._forward    = sw::float2{ 1.0f, 0.0f };
    simulation.setPose( sw::SeaVoyageSimulation::kEnemyShip, away );
    simulation.step( sw::SeaVoyageCommand{}, SeaVoyageCatalogTestInternal::kStep );
    SW_EXPECT_TRUE( enemy._throttle > 0.0f );
}

/**
 * @brief [SeaVoyageSimulationTest] 강화는 정박한 항구에서 골드가 될 때만 목록 순서대로 사고, 골드가 빠지고 효과가 붙는다
 */
SW_TEST_CASE( SeaVoyageSimulationTest, UpgradeNeedsPortAndGold )
{
    sw::SeaShipDef    ship;
    sw::SeaSiteDef    port;
    sw::SeaIslandDef  island; // 닻이 닿는 얕은 바다
    sw::SeaUpgradeDef guns;
    island._x          = 20.0f;
    island._radius     = 10.0f;
    guns._cost         = 80;
    guns._cannonDamage = 0.1f;
    sw::SeaVoyageSimulation simulation;
    simulation.initialize( ship, ship, SeaVoyageCatalogTestInternal::getCurrency(), { port }, { island }, { guns } );
    simulation.setPose( sw::SeaVoyageSimulation::kEnemyShip, SeaVoyageCatalogTestInternal::makePose( 500.0f, 0.0f ) );
    sw::SeaVoyageSnapshot snapshot;
    simulation.makeSnapshot( snapshot );
    snapshot._gold = 100;
    SW_REQUIRE_TRUE( simulation.applySnapshot( snapshot ) );

    sw::SeaVoyageCommand upgrade;
    upgrade._bUpgrade = SW_TRUE;
    simulation.step( upgrade, SeaVoyageCatalogTestInternal::kStep ); // 닻을 내리지 않았다
    SW_EXPECT_TRUE( simulation.getUpgradeCount() == 0 );

    simulation.setAnchorDown( true );
    simulation.step( upgrade, SeaVoyageCatalogTestInternal::kStep );
    SW_EXPECT_TRUE( simulation.getUpgradeCount() == 1 );
    SW_EXPECT_TRUE( simulation.getGold() == 20 );
    SW_EXPECT_TRUE( simulation.findNextUpgrade() == nullptr );

    simulation.step( upgrade, SeaVoyageCatalogTestInternal::kStep ); // 더 살 것이 없다
    SW_EXPECT_TRUE( simulation.getGold() == 20 );

    // 호스트가 산 강화의 값은 클라이언트 배에도 붙는다. 같은 상태를 다시 덮어도 쌓이지 않는다.
    simulation.makeSnapshot( snapshot );
    sw::SeaVoyageSimulation client;
    client.initialize( ship, ship, SeaVoyageCatalogTestInternal::getCurrency(), { port }, { island }, { guns } );
    SW_REQUIRE_TRUE( client.applySnapshot( snapshot ) );
    SW_REQUIRE_TRUE( client.applySnapshot( snapshot ) );
    SW_EXPECT_TRUE( client.getShip( sw::SeaVoyageSimulation::kPlayerShip )._damageBonus == simulation.getShip( sw::SeaVoyageSimulation::kPlayerShip )._damageBonus );
    SW_EXPECT_TRUE( client.getShip( sw::SeaVoyageSimulation::kPlayerShip )._damageBonus == guns._cannonDamage );
}

/**
 * @brief [SeaVoyageSimulationTest] 선원 조작의 축은 길이 1 로 잘리고, 호스트가 잡지 않은 축만 선원 것을 쓴다
 */
SW_TEST_CASE( SeaVoyageSimulationTest, CrewInputClampsAndMerges )
{
    const sw::float2 clamped = sw::SeaCrewInput::clampStick( sw::float2{ 3.0f, 4.0f } );
    SW_EXPECT_TRUE( clamped.getLength() < 1.001f && clamped.getLength() > 0.999f );
    const sw::float2 local{ 0.5f, 0.0f };
    const sw::float2 crew{ 0.0f, 1.0f };
    SW_EXPECT_TRUE( sw::SeaCrewInput::mergeStick( local, crew )._x == 0.5f );
    SW_EXPECT_TRUE( sw::SeaCrewInput::mergeStick( sw::float2{}, crew )._y == 1.0f );

    sw::SeaCrewInput idle;
    sw::SeaCrewInput moving = idle;
    moving._walkX           = 1.0f;
    SW_EXPECT_FALSE( idle.hasCommand() );
    SW_EXPECT_TRUE( moving.hasDifferentStick( idle ) );
    idle._bFire = SW_TRUE;
    SW_EXPECT_TRUE( idle.hasCommand() );
}

/**
 * @brief [SeaVoyageSimulationTest] 클라이언트의 예측은 호스트의 갑판 걷기와 같은 자리를 낸다 — 갑판 끝에서 함께 멈추고, 호스트의 자리가 다르면 그 자리로 맞춰진다
 */
SW_TEST_CASE( SeaVoyageSimulationTest, SelfPredictionWalksLikeTheHost )
{
    constexpr float32       kTick = sw::NetClock::kTickStep;
    sw::SeaShipDef          ship;
    sw::SeaVoyageSimulation host;
    host.initialize( ship, ship, SeaVoyageCatalogTestInternal::getCurrency(), {} );
    host.setPose( sw::SeaVoyageSimulation::kEnemyShip, SeaVoyageCatalogTestInternal::makePose( 500.0f, 0.0f ) );
    sw::SeaVoyageSimulation client; // 규칙을 돌리지 않는다
    client.initialize( ship, ship, SeaVoyageCatalogTestInternal::getCurrency(), {} );
    const auto walk = [&client]( const sw::float2& position, const sw::float2& move, float32 seconds )
    {
        sw::SeaFighter fighter;
        fighter._deck = position;
        client.walk( fighter, move, seconds );
        return fighter._deck;
    };

    sw::SeaCrewInput input;
    input._walkX = 0.63f; // 호스트는 양자화한 값으로 걷는다
    input._walkY = -0.2f;
    sw::SeaVoyageCommand orders;
    orders._move = input.computeWalk();
    SW_EXPECT_NEAR( 0.65f, orders._move._x, 1.0e-4f );

    const sw::float2 start = host.getPlayer()._deck;
    sw::NetSelfPose  self;
    SW_REQUIRE_TRUE( client.canWalk() );
    self.update( sw::GameSeconds{ kTick }, true, start, start, input.computeWalk(), walk );
    host.step( orders, kTick );
    SW_EXPECT_TRUE( self.computeShown( start )._x > start._x ); // 호스트의 답이 오기 전이다
    for ( int32 step = 0; step < 300; ++step )
    {
        self.update( sw::GameSeconds{ kTick }, true, start, start, input.computeWalk(), walk );
        host.step( orders, kTick );
    }
    SW_EXPECT_NEAR( ship._deckHalfWidth, host.getPlayer()._deck._x, 1.0e-3f );
    SW_EXPECT_NEAR( 0.0f, sw::float2::getDistance( host.getPlayer()._deck, self.computeShown( start ) ), 0.05f );

    // 호스트가 다른 자리를 보냈다
    const sw::float2 pushed{ 0.0f, 1.0f };
    SW_EXPECT_TRUE( self.reconcile( self.getTick(), pushed, walk ) == sw::PredictionReconcileResult::Corrected );
    for ( int32 step = 0; step < 120; ++step )
    {
        self.update( sw::GameSeconds{ kTick }, true, pushed, pushed, sw::float2{}, walk );
    }
    SW_EXPECT_NEAR( 0.0f, sw::float2::getDistance( pushed, self.computeShown( pushed ) ), 1.0e-2f );
}

/**
 * @brief [SeaVoyageSimulationTest] 호스트 상태는 다른 판에 그대로 옮겨 가고, 규칙에 맞지 않는 스냅숏은 거절한다
 */
SW_TEST_CASE( SeaVoyageSimulationTest, SnapshotRoundTripsAndRejectsBadShape )
{
    sw::SeaShipDef ship;
    ship._crewCount = 3;
    sw::SeaVoyageSimulation host;
    host.initialize( ship, ship, SeaVoyageCatalogTestInternal::getCurrency(), {} );
    host.setPose( sw::SeaVoyageSimulation::kEnemyShip, SeaVoyageCatalogTestInternal::makePose( 20.0f, 0.0f ) );
    sw::SeaVoyageCommand fire;
    fire._bFire = SW_TRUE;
    SeaVoyageCatalogTestInternal::run( host, fire, 30 );
    sw::SeaVoyageSnapshot snapshot;
    host.makeSnapshot( snapshot );

    sw::SeaVoyageSimulation client;
    client.initialize( ship, ship, SeaVoyageCatalogTestInternal::getCurrency(), {} );
    SW_REQUIRE_TRUE( client.applySnapshot( snapshot ) );
    SW_EXPECT_TRUE( client.getShip( sw::SeaVoyageSimulation::kEnemyShip ).computeHull() == host.getShip( sw::SeaVoyageSimulation::kEnemyShip ).computeHull() );
    SW_EXPECT_TRUE( client.getShip( sw::SeaVoyageSimulation::kPlayerShip )._listCrew.size() == host.getShip( sw::SeaVoyageSimulation::kPlayerShip )._listCrew.size() );

    sw::SeaVoyageSnapshot unknownUpgrade = snapshot;
    unknownUpgrade._upgradeCount         = 1; // 카탈로그에 없는 강화
    SW_EXPECT_FALSE( client.applySnapshot( unknownUpgrade ) );
    sw::SeaVoyageSnapshot shortHull = snapshot;
    shortHull._enemy._listSection.clear();
    SW_EXPECT_FALSE( client.applySnapshot( shortHull ) );
}

/**
 * @brief [SeaVoyageSimulationTest] 판 상태를 쓰고 같은 카탈로그로 연 판에 읽으면 날던 포탄 · 침수 · 해도 · 금화 · 산 강화가 이어져 원본과 같이 굴러간다.
 *        결함: 디렉터가 상태 머리만 써 저장 · 리플레이 뒤 새 판이 됐다. 카탈로그와 맞지 않는 상태는 거절한다
 */
SW_TEST_CASE( SeaVoyageSimulationTest, StateRoundTripResumesTheVoyage )
{
    sw::SeaShipDef    ship;
    sw::SeaSiteDef    port;
    sw::SeaIslandDef  island; // 닻이 닿는 얕은 바다
    sw::SeaUpgradeDef guns;
    island._x          = 20.0f;
    island._radius     = 10.0f;
    guns._cost         = 80;
    guns._cannonDamage = 0.1f;
    sw::SeaVoyageSimulation original;
    original.initialize( ship, ship, SeaVoyageCatalogTestInternal::getCurrency(), { port }, { island }, { guns } );
    original.setPose( sw::SeaVoyageSimulation::kEnemyShip, SeaVoyageCatalogTestInternal::makePose( 500.0f, 0.0f ) );
    sw::SeaVoyageSnapshot snapshot;
    original.makeSnapshot( snapshot );
    snapshot._gold = 100;
    SW_REQUIRE_TRUE( original.applySnapshot( snapshot ) );
    original.setAnchorDown( true );
    sw::SeaVoyageCommand upgrade;
    upgrade._bUpgrade = SW_TRUE;
    original.step( upgrade, SeaVoyageCatalogTestInternal::kStep );
    SW_REQUIRE_TRUE( original.getUpgradeCount() == 1 );
    // 현측에 적을 두고 포를 쏜 직후 — 포탄이 날고 있다.
    original.setPose( sw::SeaVoyageSimulation::kEnemyShip, SeaVoyageCatalogTestInternal::makePose( -20.0f, 0.0f ) );
    sw::SeaVoyageCommand fire;
    fire._bFire = SW_TRUE;
    original.step( fire, SeaVoyageCatalogTestInternal::kStep );
    SW_REQUIRE_TRUE( original.getBalls().empty() == false );

    sw::Archive written;
    {
        sw::StateIO io( written );
        io.reflected( original );
        SW_REQUIRE_TRUE( io.isOk() );
    }
    const auto readInto = [&written]( sw::SeaVoyageSimulation& inoutSimulation )
    {
        sw::Archive reading( written.getData(), written.getSize() );
        sw::StateIO io( reading );
        io.reflected( inoutSimulation );
        return io.isOk() && inoutSimulation.acceptReadState();
    };

    sw::SeaVoyageSimulation restored;
    restored.initialize( ship, ship, SeaVoyageCatalogTestInternal::getCurrency(), { port }, { island }, { guns } );
    SW_REQUIRE_TRUE( readInto( restored ) );
    SW_EXPECT_TRUE( restored.getGold() == 20 );
    SW_EXPECT_EQUAL( int64( 20 ), sw::test::ReflectedFieldRead::readReference<sw::Wallet>( restored, "_wallet" ).getBalance( SeaVoyageCatalogTestInternal::getCurrency() ) );
    SW_EXPECT_TRUE( restored.getUpgradeCount() == 1 );
    SW_EXPECT_TRUE( restored.getChartedCount() == original.getChartedCount() );
    SW_EXPECT_TRUE( restored.getBalls().size() == original.getBalls().size() );
    SW_EXPECT_TRUE( restored.getShip( sw::SeaVoyageSimulation::kPlayerShip )._damageBonus == guns._cannonDamage ); // 싣지 않고 산 수에서 다시 세운다

    SeaVoyageCatalogTestInternal::run( original, fire, 30 );
    SeaVoyageCatalogTestInternal::run( restored, fire, 30 );
    SW_EXPECT_TRUE( original.getHitCount() > 0 );
    SW_EXPECT_TRUE( restored.getHitCount() == original.getHitCount() );
    SW_EXPECT_TRUE( restored.getShip( sw::SeaVoyageSimulation::kEnemyShip ).computeHull() == original.getShip( sw::SeaVoyageSimulation::kEnemyShip ).computeHull() );
    SW_EXPECT_TRUE( restored.getShip( sw::SeaVoyageSimulation::kEnemyShip ).computeFlood() == original.getShip( sw::SeaVoyageSimulation::kEnemyShip ).computeFlood() );

    // 지점 · 강화가 없는 판에는 이 상태가 맞지 않는다(해도 칸 수 · 산 강화 수).
    sw::SeaVoyageSimulation other;
    other.initialize( ship, ship, SeaVoyageCatalogTestInternal::getCurrency(), {} );
    SW_EXPECT_FALSE( readInto( other ) );
}

/**
 * @brief [SeaVoyageSimulationTest] 갑판에서 걷는 속도는 배의 속력과 섞이지 않는다(캐릭터 애니메이션이 읽는 값)
 */
SW_TEST_CASE( SeaVoyageSimulationTest, DeckVelocityIgnoresShipSpeed )
{
    sw::SeaShipDef   ship;
    sw::SeaVoyageSimulation still;
    sw::SeaVoyageSimulation moving;
    still.initialize( ship, ship, SeaVoyageCatalogTestInternal::getCurrency(), {} );
    moving.initialize( ship, ship, SeaVoyageCatalogTestInternal::getCurrency(), {} );
    // 처음 두 배는 같은 자리라 적선을 멀리 둔다(붙어 있으면 승선한다)
    still.setPose( sw::SeaVoyageSimulation::kEnemyShip, SeaVoyageCatalogTestInternal::makePose( 500.0f, 0.0f ) );
    moving.setPose( sw::SeaVoyageSimulation::kEnemyShip, SeaVoyageCatalogTestInternal::makePose( 500.0f, 0.0f ) );
    sw::SeaPose fast = SeaVoyageCatalogTestInternal::makePose( 0.0f, 0.0f );
    fast._speed      = 5.0f;
    moving.setPose( sw::SeaVoyageSimulation::kPlayerShip, fast );
    sw::SeaVoyageCommand walk;
    walk._move = sw::float2{ 1.0f, 0.0f };
    still.step( walk, SeaVoyageCatalogTestInternal::kStep );
    moving.step( walk, SeaVoyageCatalogTestInternal::kStep );
    SW_EXPECT_TRUE( still.getPlayer()._velocity._x > 0.0f );
    SW_EXPECT_TRUE( still.getPlayer()._velocity._x == moving.getPlayer()._velocity._x );
}

SW_TEST_FILE_END()
