// AreaGraphTest — 방 사각형 걷기(`AreaGraph::walk`): 방 안은 그대로 걷고, 지날 수 있는 이웃으로 넘어가며, 잠긴 연결과 벽에서는 방 안에 멈춘다(nogpu).
#include "pch.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/World/Land/AreaGraph.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"

SW_TEST_FILE_BEGIN( TestAreaGraph )

using namespace sw;

namespace
{
    constexpr const utf8* kAreaWalkXML = R"(<AreaGraph><Area id="hall" x="0" y="0" w="4" h="4"/><Area id="vault" x="4" y="0" w="4" h="4"/><Area id="yard" x="0" y="4" w="4" h="4"/>
  <Link from="hall" to="vault" type="vaultDoor" requires="vaultOpen"/><Link from="hall" to="yard" type="Passage"/></AreaGraph>)";
} // namespace

/** @brief [AreaGraphTest] 방 안의 걸음은 그대로 걷고, 열린 이웃의 사각형에 닿으면 그 방으로 넘어간다 */
SW_TEST_CASE( AreaGraphTest, WalkEntersAnOpenNeighbour )
{
    AreaGraph graph;
    test::TestRunner::declareTestFlags( { "vaultOpen" } );
    SW_REQUIRE_TRUE( graph.loadFromDetachedText( kAreaWalkXML, "AreaGraphTest" ) );
    const GameFlags flags;
    const AreaGraph::WalkResult inside = graph.walk( hashed_string( "hall" ), float2{ 1.0f, 1.0f }, float2{ 1.0f, 0.0f }, flags );
    SW_EXPECT_NEAR( 2.0f, inside._position._x, 0.001f );
    SW_EXPECT_NULL( inside._pEntered );
    const AreaGraph::WalkResult crossing = graph.walk( hashed_string( "hall" ), float2{ 1.0f, 3.5f }, float2{ 0.0f, 1.0f }, flags );
    SW_REQUIRE_NOT_NULL( crossing._pEntered );
    SW_EXPECT_TRUE( crossing._pEntered->_id == hashed_string( "yard" ) );
    SW_EXPECT_NEAR( 4.5f, crossing._position._y, 0.001f );
}

/** @brief [AreaGraphTest] 잠긴 연결은 막은 연결을 답하고 방 안에 멈추며, 깃발이 서면 지난다. 이웃이 없는 벽은 연결 없이 멈춘다 */
SW_TEST_CASE( AreaGraphTest, WalkStopsAtALockedLinkAndAtAWall )
{
    AreaGraph graph;
    test::TestRunner::declareTestFlags( { "vaultOpen" } );
    SW_REQUIRE_TRUE( graph.loadFromDetachedText( kAreaWalkXML, "AreaGraphTest" ) );
    GameFlags      flags;
    const AreaGraph::WalkResult locked = graph.walk( hashed_string( "hall" ), float2{ 3.5f, 1.0f }, float2{ 1.0f, 0.0f }, flags );
    SW_REQUIRE_NOT_NULL( locked._pBlocked );
    SW_EXPECT_TRUE( locked._pBlocked->_type == hashed_string( "vaultDoor" ) );
    SW_EXPECT_NULL( locked._pEntered );
    SW_EXPECT_TRUE( locked._position._x < 4.0f );
    flags.setFlag( sw::test::TestRunner::declareTestFlag( "vaultOpen" ) );
    const AreaGraph::WalkResult opened = graph.walk( hashed_string( "hall" ), float2{ 3.5f, 1.0f }, float2{ 1.0f, 0.0f }, flags );
    SW_EXPECT_NOT_NULL( opened._pEntered );
    const AreaGraph::WalkResult wall = graph.walk( hashed_string( "hall" ), float2{ 0.5f, 1.0f }, float2{ -1.0f, 0.0f }, flags );
    SW_EXPECT_NULL( wall._pBlocked );
    SW_EXPECT_NULL( wall._pEntered );
    SW_EXPECT_TRUE( wall._position._x > 0.0f );
}

/** @brief [AreaGraphTest] 한 번 만든 길 묶음은 모든 방의 걸음 수와 다음 방을 `tryGetPath` 와 같게 답하고, 잠긴 방 · 일방통행 반대쪽 · 모르는 방은 닿지 않는다 */
SW_TEST_CASE( AreaGraphTest, RoutesAnswerEveryAreaFromOneSearch )
{
    AreaGraph graph;
    test::TestRunner::declareTestFlags( { "vaultOpen" } );
    SW_REQUIRE_TRUE( graph.loadFromDetachedText( R"(<AreaGraph><Area id="hall"/><Area id="yard"/><Area id="shed"/><Area id="vault"/><Area id="cliff"/>
  <Link from="hall" to="yard"/><Link from="yard" to="shed"/><Link from="shed" to="vault" requires="vaultOpen"/><Link from="cliff" to="hall" oneWay="true"/></AreaGraph>)",
                                                 "AreaGraphTest" ) );
    GameFlags        flags;
    const AreaRoutes locked = graph.computeRoutes( hashed_string( "hall" ), flags );
    SW_EXPECT_EQUAL( 0, locked.findStepCount( hashed_string( "hall" ) ).value_or( -1 ) );
    SW_EXPECT_EQUAL( 2, locked.findStepCount( hashed_string( "shed" ) ).value_or( -1 ) );
    SW_EXPECT_TRUE( locked.findNextArea( hashed_string( "shed" ) ) == hashed_string( "yard" ) );
    SW_EXPECT_TRUE( locked.findNextArea( hashed_string( "hall" ) ).empty() );
    SW_EXPECT_FALSE( locked.findStepCount( hashed_string( "vault" ) ).has_value() );
    SW_EXPECT_FALSE( locked.findStepCount( hashed_string( "cliff" ) ).has_value() );
    SW_EXPECT_FALSE( locked.findStepCount( hashed_string( "attic" ) ).has_value() );
    SW_EXPECT_FALSE( graph.computeRoutes( hashed_string( "attic" ), flags ).findStepCount( hashed_string( "hall" ) ).has_value() );

    flags.setFlag( sw::test::TestRunner::declareTestFlag( "vaultOpen" ) );
    const AreaRoutes opened = graph.computeRoutes( hashed_string( "hall" ), flags );
    for ( const AreaDef& area : graph.getAreas() )
    {
        vector<hashed_string> listArea;
        const bool            bPath = graph.tryGetPath( hashed_string( "hall" ), area._id, flags, listArea );
        SW_EXPECT_EQUAL( bPath, opened.findStepCount( area._id ).has_value() );
        SW_EXPECT_EQUAL( static_cast<int32>( listArea.size() ) - 1, opened.findStepCount( area._id ).value_or( -1 ) );
        SW_EXPECT_TRUE( opened.findNextArea( area._id ) == ( listArea.size() > 1 ? listArea[1] : hashed_string{} ) );
    }
}

/** @brief [AreaGraphTest] 연결 조건의 플래그는 그냥 이름이든 `flag( … )` 호출이든 팩의 플래그 표에 선언한 것만 읽는다. 선언하지 않은 이름(오타)은 잠긴 연결로 남지 않고 읽기 오류다 */
SW_TEST_CASE( AreaGraphTest, UndeclaredFlagNameFailsToLoad )
{
    test::TestRunner::declareTestFlags( { "vaultOpen" } );
    SW_EXPECT_LOG( "AreaGraph.LinkConditionInvalid" );
    SW_EXPECT_LOG( "DeclaredNameRegistry.Undeclared" ); // `flag(vaultOpn)` 의 인자는 칸 형식(`FlagName`)이 거절한다
    AreaGraph graph;
    SW_EXPECT_FALSE( graph.loadFromDetachedText( R"(<AreaGraph><Area id="hall" x="0" y="0" w="4" h="4"/><Area id="vault" x="4" y="0" w="4" h="4"/>
  <Link from="hall" to="vault" requires="vaultOpn"/></AreaGraph>)",
                                                 "AreaGraphTest" ) );
    AreaGraph undeclaredCall;
    SW_EXPECT_FALSE( undeclaredCall.loadFromDetachedText( R"xml(<AreaGraph><Area id="hall" x="0" y="0" w="4" h="4"/><Area id="vault" x="4" y="0" w="4" h="4"/>
  <Link from="hall" to="vault" requires="flag(vaultOpn)"/></AreaGraph>)xml",
                                                          "AreaGraphTest" ) );

    AreaGraph explicitCall;
    SW_REQUIRE_TRUE( explicitCall.loadFromDetachedText( R"xml(<AreaGraph><Area id="hall" x="0" y="0" w="4" h="4"/><Area id="vault" x="4" y="0" w="4" h="4"/>
  <Link from="hall" to="vault" requires="flag(vaultOpen)"/></AreaGraph>)xml",
                                                        "AreaGraphTest" ) );
    GameFlags flags;
    SW_EXPECT_FALSE( explicitCall.canTraverse( hashed_string( "hall" ), hashed_string( "vault" ), flags ) );
    flags.setFlag( sw::test::TestRunner::declareTestFlag( "vaultOpen" ) );
    SW_EXPECT_TRUE( explicitCall.canTraverse( hashed_string( "hall" ), hashed_string( "vault" ), flags ) );
}

/** @brief [AreaGraphTest] 결함: 플레이어 플래그를 적은 연결은 지역 그래프가 누구의 몫인지 몰라 늘 잠겨 있었다. 읽기 오류다 */
SW_TEST_CASE( AreaGraphTest, LinkOnAPlayerFlagFailsToLoad )
{
    (void)test::TestRunner::declareTestFlag( "areaGraphTest.seen", FlagLifetime::Permanent, FlagScope::Player );
    SW_EXPECT_LOG( "AreaGraph.LinkConditionInvalid" );
    AreaGraph graph;
    SW_EXPECT_FALSE( graph.loadFromDetachedText( R"(<AreaGraph><Area id="hall" x="0" y="0" w="4" h="4"/><Area id="vault" x="4" y="0" w="4" h="4"/>
  <Link from="hall" to="vault" requires="areaGraphTest.seen"/></AreaGraph>)",
                                                 "AreaGraphTest" ) );
}

SW_TEST_FILE_END()
