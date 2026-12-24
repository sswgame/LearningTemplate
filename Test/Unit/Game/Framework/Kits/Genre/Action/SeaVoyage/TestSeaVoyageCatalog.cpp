#include "pch.h"

#include "Framework/TestCaseRegistration.h"

#include "Game/Framework/Kits/Genre/Action/SeaVoyage/SeaVoyageCatalog.h"
#include "Game/Framework/Kits/Genre/Action/SeaVoyage/SeaVoyageSim.h"

SW_TEST_FILE_BEGIN( TestSeaVoyageCatalog )

namespace
{
    struct SeaVoyageTestInternal
    {
        static constexpr sw::float32 kStep = 0.1f;

        static sw::SeaPose makePose( sw::float32 x, sw::float32 z )
        {
            sw::SeaPose pose;
            pose._position = sw::float2{ x, z };
            return pose;
        }

        static void run( sw::SeaVoyageSim& sim, const sw::SeaOrders& orders, sw::int32 stepCount )
        {
            for ( sw::int32 step = 0; step < stepCount; ++step )
            {
                sim.step( orders, kStep );
            }
        }
    };
} // namespace

/**
 * @brief [SeaVoyageCatalogTest] 배 · 지점을 읽어 키로 찾고, 겹친 id 가 있는 파일은 거절한다
 */
SW_TEST_CASE( SeaVoyageCatalogTest, ReadsShipsAndSitesAndRejectsDuplicates )
{
    sw::SeaVoyageCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<SeaVoyageCatalog><Ship id="sloop" name="Sloop" cannonsPerSide="3"/><Site id="quay" name="Quay" x="5" z="9"/></SeaVoyageCatalog>)",
                                                   "SeaVoyageCatalogTest" ) );
    const sw::SeaShipDef* pShip = catalog.findShip( sw::hashed_string( "sloop" ) );
    SW_REQUIRE_TRUE( pShip != nullptr );
    SW_EXPECT_TRUE( pShip->_cannonsPerSide == 3 );
    SW_REQUIRE_TRUE( catalog.getSites().size() == 1 );
    SW_EXPECT_TRUE( catalog.getSites()[0]._z == 9.0f );

    SW_EXPECT_LOG( "GameDataXML.DuplicateID" );
    sw::SeaVoyageCatalog duplicated;
    SW_EXPECT_FALSE( duplicated.loadFromDetachedText( R"(<SeaVoyageCatalog><Ship id="a" name="A"/><Ship id="a" name="B"/></SeaVoyageCatalog>)", "SeaVoyageCatalogTest" ) );
}

/**
 * @brief [SeaVoyageSimTest] 현측이 겨눠야 포가 나가고, 맞은 칸이 새어 침수가 쌓이며 선원은 구멍부터 막는다
 */
SW_TEST_CASE( SeaVoyageSimTest, BroadsideBreachesAndCrewRepairs )
{
    sw::SeaShipDef ship;
    sw::SeaShipDef target  = ship;
    target._repairRate     = 0.0f;
    target._bailRate       = 0.0f;
    target._cannonsPerSide = 0;
    sw::SeaVoyageSim sim;
    sim.initialize( ship, target, {} );
    sw::SeaOrders fire;
    fire._bFire = SW_TRUE;

    sim.setPose( sw::SeaVoyageSim::kEnemyShip, SeaVoyageTestInternal::makePose( 0.0f, 20.0f ) ); // 정면은 현측이 아니다
    SeaVoyageTestInternal::run( sim, fire, 20 );
    SW_EXPECT_TRUE( sim.getHitCount() == 0 );

    sim.setPose( sw::SeaVoyageSim::kEnemyShip, SeaVoyageTestInternal::makePose( 20.0f, 0.0f ) );
    SeaVoyageTestInternal::run( sim, fire, 30 );
    const sw::SeaShip& enemy = sim.getShip( sw::SeaVoyageSim::kEnemyShip );
    SW_EXPECT_TRUE( sim.getHitCount() > 0 );
    SW_EXPECT_TRUE( enemy.computeHull() < 1.0f );
    SW_EXPECT_TRUE( enemy.computeFlood() > 0.0f );

    const sw::SeaCrewTasks tasks = sw::SeaVoyageSim::assignCrew( enemy, 4, false );
    SW_EXPECT_TRUE( tasks._repair > 0 );
    SW_EXPECT_TRUE( tasks._repair + tasks._bail + tasks._gun == 4 );
    SW_EXPECT_TRUE( sw::SeaVoyageSim::assignCrew( enemy, 4, true )._fight == 4 );
}

/**
 * @brief [SeaVoyageSimTest] 가까이 붙으면 갑판 좌표에서 싸워 적선을 빼앗는다. 배가 돌아도 갑판 자리는 같다
 */
SW_TEST_CASE( SeaVoyageSimTest, BoardingFightsInDeckSpace )
{
    sw::SeaShipDef ship;
    ship._crewCount     = 6;
    sw::SeaShipDef weak = ship;
    weak._crewCount     = 1;
    weak._crewHealth    = 10.0f;
    sw::SeaVoyageSim sim;
    sim.initialize( ship, weak, {} );
    sim.setPose( sw::SeaVoyageSim::kEnemyShip, SeaVoyageTestInternal::makePose( 4.0f, 0.0f ) );
    sw::SeaOrders attack;
    attack._bAttack = SW_TRUE;
    SeaVoyageTestInternal::run( sim, attack, 80 );
    SW_EXPECT_TRUE( sim.isCaptured() );
    SW_EXPECT_FALSE( sim.isBoarding() );

    sw::SeaPose turned;
    turned._position       = sw::float2{ 10.0f, 0.0f };
    turned._forward        = sw::float2{ 1.0f, 0.0f };
    const sw::float2 world = sw::SeaVoyageSim::toWorld( turned, sw::float2{ 1.0f, 2.0f } );
    const sw::float2 deck  = sw::SeaVoyageSim::toDeck( turned, world );
    SW_EXPECT_TRUE( world._x == 12.0f && world._y == -1.0f );
    SW_EXPECT_TRUE( deck._x == 1.0f && deck._y == 2.0f );
}

/**
 * @brief [SeaVoyageSimTest] 닻을 내려야 잠수가 되고, 난파선 바닥에 닿으면 보물을 얻는다
 */
SW_TEST_CASE( SeaVoyageSimTest, AnchorAllowsDiveForTreasure )
{
    sw::SeaShipDef ship;
    sw::SeaSiteDef wreck;
    wreck._depth    = 3.0f;
    wreck._treasure = 40;
    sw::SeaVoyageSim sim;
    sim.initialize( ship, ship, { wreck } );
    sim.setPose( sw::SeaVoyageSim::kEnemyShip, SeaVoyageTestInternal::makePose( 500.0f, 0.0f ) );
    sw::SeaOrders dive;
    dive._bDive = SW_TRUE;
    sim.step( dive, SeaVoyageTestInternal::kStep );
    SW_EXPECT_FALSE( sim.isDiving() ); // 닻 없이는 내려가지 않는다
    SW_EXPECT_TRUE( sim.getChartedCount() == 1 );

    sim.setAnchorDown( true );
    sim.step( dive, SeaVoyageTestInternal::kStep );
    SW_REQUIRE_TRUE( sim.isDiving() );
    SeaVoyageTestInternal::run( sim, sw::SeaOrders{}, 40 );
    SW_EXPECT_TRUE( sim.getGold() == 40 );
    SW_EXPECT_TRUE( sim.getBreath() < 1.0f );
    sim.step( dive, SeaVoyageTestInternal::kStep );
    SW_EXPECT_FALSE( sim.isDiving() );
}

SW_TEST_FILE_END()
