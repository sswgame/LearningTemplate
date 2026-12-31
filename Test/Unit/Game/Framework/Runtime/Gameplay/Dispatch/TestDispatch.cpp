#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Dispatch/DispatchCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Dispatch/DispatchComponent.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;

SW_TEST_FILE_BEGIN( TestDispatch )

struct DispatchTestUtil
{
    static bool load( DispatchCatalog& outCatalog )
    {
        return outCatalog.loadFromDetachedText( R"(<DispatchCatalog lawService="Police">
            <Service id="Police" callDelay="2" stay="5" arriveDistance="4"/>
            <Unit service="Police" prefab="engine/prefabs/car.prefab.xml" count="2" minSeverity="2" block="true"/>
            <Unit service="Police" prefab="engine/prefabs/heavy.prefab.xml" minSeverity="2"/>
            <Unit service="Police" prefab="engine/prefabs/officer.prefab.xml" count="2"/>
            <Line event="Police.arrived" speaker="Radio" lineID="on_scene"/>
        </DispatchCatalog>)",
                                                "dispatch" );
    }
};

/** @brief [DispatchTest] 심각할수록 더 보내고 먼저 보낸 차례는 그대로이며, 봉쇄 차는 따로 센다. 사람 수를 받으면 그 수에 맞춘다 */
SW_TEST_CASE( DispatchTest, SeverityAddsUnitsWithoutReordering )
{
    DispatchCatalog catalog;
    SW_REQUIRE_TRUE( DispatchTestUtil::load( catalog ) );
    const hashed_string                  service( "Police" );
    const vector<const DispatchUnitDef*> listLow  = catalog.collectUnits( service, 1, 0, false );
    const vector<const DispatchUnitDef*> listHigh = catalog.collectUnits( service, 2, 0, false );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listLow.size() );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listHigh.size() );
    SW_EXPECT_TRUE( listHigh[0] == listLow[0] && listHigh[1] == listLow[1] );
    SW_EXPECT_EQUAL( 2, listHigh[2]->_minSeverity );

    SW_EXPECT_TRUE( catalog.collectUnits( service, 1, 0, true ).empty() );
    SW_EXPECT_EQUAL( size_t{ 2 }, catalog.collectUnits( service, 2, 9, true ).size() ); // 사람 수는 봉쇄 차에 쓰지 않는다
    SW_EXPECT_EQUAL( size_t{ 5 }, catalog.collectUnits( service, 1, 5, false ).size() );
    SW_EXPECT_EQUAL( size_t{ 1 }, catalog.collectUnits( service, 2, 1, false ).size() );
    SW_EXPECT_TRUE( catalog.collectUnits( hashed_string( "Medic" ), 2, 3, false ).empty() );
}

/** @brief [DispatchTest] 보낼 사람이 없는 서비스, 모르는 법 서비스, 아무도 내지 않는 사건의 대사는 읽기 오류다 */
SW_TEST_CASE( DispatchTest, BrokenTablesAreRefused )
{
    SW_EXPECT_LOG( "DispatchCatalog.UnitMissing" );
    DispatchCatalog noUnit;
    SW_EXPECT_FALSE( noUnit.loadFromDetachedText( R"(<DispatchCatalog><Service id="Medic"/></DispatchCatalog>)", "dispatch" ) );

    SW_EXPECT_LOG( "DispatchCatalog.UnknownLawService" );
    DispatchCatalog noLaw;
    SW_EXPECT_FALSE( noLaw.loadFromDetachedText( R"(<DispatchCatalog lawService="Police"><Service id="Medic"/><Unit service="Medic" prefab="engine/prefabs/medic.prefab.xml"/></DispatchCatalog>)", "dispatch" ) );

    SW_EXPECT_LOG( "DispatchCatalog.UnknownRadioEvent" );
    DispatchCatalog noEvent;
    SW_EXPECT_FALSE( noEvent.loadFromDetachedText(
        R"(<DispatchCatalog><Service id="Medic"/><Unit service="Medic" prefab="engine/prefabs/medic.prefab.xml"/><Line event="Medic.lost" speaker="Radio" lineID="lost"/></DispatchCatalog>)", "dispatch" ) );
}

/** @brief [DispatchTest] 신고는 기다렸다 떠나고, 닿으면 머물다 돌아온다 */
SW_TEST_CASE( DispatchTest, IncidentRunsFromCallToReturn )
{
    DispatchCatalog catalog;
    SW_REQUIRE_TRUE( DispatchTestUtil::load( catalog ) );
    const DispatchServiceDef* pService = catalog.find( hashed_string( "Police" ) );
    SW_REQUIRE_NOT_NULL( pService );

    DispatchIncident incident;
    SW_EXPECT_FALSE( incident.advance( *pService, 1.0f, 0, 0 ) );
    SW_EXPECT_FALSE( incident.isDispatched() );
    SW_EXPECT_TRUE( incident.advance( *pService, 1.5f, 0, 0 ) );
    SW_EXPECT_TRUE( incident._phase == DispatchPhase::EnRoute );
    SW_EXPECT_FALSE( incident.advance( *pService, 60.0f, 2, 0 ) ); // 걷는 동안은 얼마든지 기다린다
    SW_EXPECT_TRUE( incident.advance( *pService, 0.1f, 2, 1 ) );
    SW_EXPECT_TRUE( incident._phase == DispatchPhase::OnScene );
    SW_EXPECT_FALSE( incident.advance( *pService, 4.0f, 2, 2 ) );
    SW_EXPECT_TRUE( incident.advance( *pService, 1.5f, 2, 2 ) );
    SW_EXPECT_TRUE( incident._phase == DispatchPhase::Returning );
    SW_EXPECT_FALSE( incident.advance( *pService, 60.0f, 2, 0 ) );
    SW_EXPECT_FALSE( incident.withdraw() );
}

/** @brief [DispatchTest] 모두 잃은 사건은 거두지만, 붙든 사건(수배)은 부른 쪽이 풀 때까지 머문다 */
SW_TEST_CASE( DispatchTest, HeldIncidentStaysUntilReleased )
{
    DispatchCatalog catalog;
    SW_REQUIRE_TRUE( DispatchTestUtil::load( catalog ) );
    const DispatchServiceDef* pService = catalog.find( hashed_string( "Police" ) );
    SW_REQUIRE_NOT_NULL( pService );

    DispatchIncident lost;
    lost._phase = DispatchPhase::EnRoute;
    SW_EXPECT_TRUE( lost.advance( *pService, 0.1f, 0, 0 ) );
    SW_EXPECT_TRUE( lost._phase == DispatchPhase::Returning );

    DispatchIncident held;
    held._phase = DispatchPhase::OnScene;
    held._bHeld = true;
    SW_EXPECT_FALSE( held.advance( *pService, 60.0f, 0, 0 ) );
    SW_EXPECT_TRUE( held.withdraw() );
    SW_EXPECT_TRUE( held._phase == DispatchPhase::Returning );
    SW_EXPECT_FALSE( held._bHeld );
}

/** @brief [DispatchTest] 명단은 규모가 바뀌거나 잃은 자리를 채울 때만 다시 모으고, 잃은 자리는 기다렸다 채운다. 기다리는 동안 또 잃어도 늦춰지지 않는다 */
SW_TEST_CASE( DispatchTest, RosterIsReadOnlyWhenItChanges )
{
    DispatchServiceDef service;
    service._refillDelay = Duration::fromSeconds( 4 );
    DispatchIncident incident;
    incident._phase = DispatchPhase::OnScene;
    incident._bHeld = true;
    SW_EXPECT_TRUE( incident.takeRosterChange() ); // 처음 내보낸다
    SW_EXPECT_FALSE( incident.takeRosterChange() );

    incident.setDemand( 2, 3 );
    SW_EXPECT_TRUE( incident.takeRosterChange() );
    incident.setDemand( 2, 3 );
    SW_EXPECT_FALSE( incident.takeRosterChange() );

    incident.reportLoss( service );
    SW_EXPECT_FALSE( incident.takeRosterChange() );
    (void)incident.advance( service, 3.0f, 2, 2 );
    incident.reportLoss( service );
    (void)incident.advance( service, 1.5f, 1, 1 );
    SW_EXPECT_TRUE( incident.takeRosterChange() );

    // 단계가 오르면 잃은 것이 앞이든 뒤든 증원은 바로 나간다
    incident.reportLoss( service );
    incident.setDemand( 3, 4 );
    SW_EXPECT_TRUE( incident.takeRosterChange() );
    incident.setDemand( 4, 5 );
    incident.reportLoss( service );
    SW_EXPECT_TRUE( incident.takeRosterChange() );

    DispatchIncident once; // 붙들지 않은 신고는 잃은 사람을 채우지 않는다
    SW_EXPECT_TRUE( once.takeRosterChange() );
    once.reportLoss( service );
    SW_EXPECT_FALSE( once.takeRosterChange() );
}

SW_TEST_FILE_END()
