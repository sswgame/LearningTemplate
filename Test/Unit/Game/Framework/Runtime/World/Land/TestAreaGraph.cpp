// AreaGraphTest — 방 사각형 걷기(`AreaGraph::walk`): 방 안은 그대로 걷고, 지날 수 있는 이웃으로 넘어가며, 잠긴 연결과 벽에서는 방 안에 멈춘다(nogpu).
#include "pch.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/World/Land/AreaGraph.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;

namespace
{
    constexpr const utf8* kAreaWalkXML = R"(<AreaGraph><Flags names="vaultOpen"/><Area id="hall" x="0" y="0" w="4" h="4"/><Area id="vault" x="4" y="0" w="4" h="4"/><Area id="yard" x="0" y="4" w="4" h="4"/>
  <Link from="hall" to="vault" kind="vaultDoor" requires="vaultOpen"/><Link from="hall" to="yard" kind="Passage"/></AreaGraph>)";
} // namespace

/** @brief [AreaGraphTest] 방 안의 걸음은 그대로 걷고, 열린 이웃의 사각형에 닿으면 그 방으로 넘어간다 */
SW_TEST_CASE( AreaGraphTest, WalkEntersAnOpenNeighbour )
{
    AreaGraph graph;
    SW_REQUIRE_TRUE( graph.loadFromDetachedText( kAreaWalkXML, "AreaGraphTest" ) );
    const GameFlags flags;
    const AreaWalk  inside = graph.walk( hashed_string( "hall" ), float2{ 1.0f, 1.0f }, float2{ 1.0f, 0.0f }, flags );
    SW_EXPECT_NEAR( 2.0f, inside._position._x, 0.001f );
    SW_EXPECT_NULL( inside._pEntered );
    const AreaWalk crossing = graph.walk( hashed_string( "hall" ), float2{ 1.0f, 3.5f }, float2{ 0.0f, 1.0f }, flags );
    SW_REQUIRE_NOT_NULL( crossing._pEntered );
    SW_EXPECT_TRUE( crossing._pEntered->_id == hashed_string( "yard" ) );
    SW_EXPECT_NEAR( 4.5f, crossing._position._y, 0.001f );
}

/** @brief [AreaGraphTest] 잠긴 연결은 막은 연결을 답하고 방 안에 멈추며, 깃발이 서면 지난다. 이웃이 없는 벽은 연결 없이 멈춘다 */
SW_TEST_CASE( AreaGraphTest, WalkStopsAtALockedLinkAndAtAWall )
{
    AreaGraph graph;
    SW_REQUIRE_TRUE( graph.loadFromDetachedText( kAreaWalkXML, "AreaGraphTest" ) );
    GameFlags      flags;
    const AreaWalk locked = graph.walk( hashed_string( "hall" ), float2{ 3.5f, 1.0f }, float2{ 1.0f, 0.0f }, flags );
    SW_REQUIRE_NOT_NULL( locked._pBlocked );
    SW_EXPECT_TRUE( locked._pBlocked->_kind == hashed_string( "vaultDoor" ) );
    SW_EXPECT_NULL( locked._pEntered );
    SW_EXPECT_TRUE( locked._position._x < 4.0f );
    flags.setFlag( hashed_string( "vaultOpen" ) );
    const AreaWalk opened = graph.walk( hashed_string( "hall" ), float2{ 3.5f, 1.0f }, float2{ 1.0f, 0.0f }, flags );
    SW_EXPECT_NOT_NULL( opened._pEntered );
    const AreaWalk wall = graph.walk( hashed_string( "hall" ), float2{ 0.5f, 1.0f }, float2{ -1.0f, 0.0f }, flags );
    SW_EXPECT_NULL( wall._pBlocked );
    SW_EXPECT_NULL( wall._pEntered );
    SW_EXPECT_TRUE( wall._position._x > 0.0f );
}

/** @brief [AreaGraphTest] 연결 조건의 플래그는 그냥 이름이든 `flag( … )` 호출이든 `<Flags>` 에 선언한 것만 읽는다. 선언하지 않은 이름(오타)은 잠긴 연결로 남지 않고 읽기 오류다 */
SW_TEST_CASE( AreaGraphTest, UndeclaredFlagNameFailsToLoad )
{
    SW_EXPECT_LOG( "AreaGraph.LinkConditionInvalid" );
    AreaGraph graph;
    SW_EXPECT_FALSE( graph.loadFromDetachedText( R"(<AreaGraph><Flags names="vaultOpen"/><Area id="hall" x="0" y="0" w="4" h="4"/><Area id="vault" x="4" y="0" w="4" h="4"/>
  <Link from="hall" to="vault" requires="vaultOpn"/></AreaGraph>)",
                                                 "AreaGraphTest" ) );
    AreaGraph undeclared;
    SW_EXPECT_FALSE( undeclared.loadFromDetachedText( R"(<AreaGraph><Area id="hall" x="0" y="0" w="4" h="4"/><Area id="vault" x="4" y="0" w="4" h="4"/>
  <Link from="hall" to="vault" requires="vaultOpen"/></AreaGraph>)",
                                                      "AreaGraphTest" ) );
    AreaGraph undeclaredCall;
    SW_EXPECT_FALSE( undeclaredCall.loadFromDetachedText( R"xml(<AreaGraph><Area id="hall" x="0" y="0" w="4" h="4"/><Area id="vault" x="4" y="0" w="4" h="4"/>
  <Link from="hall" to="vault" requires="flag(vaultOpen)"/></AreaGraph>)xml",
                                                          "AreaGraphTest" ) );

    AreaGraph explicitCall;
    SW_REQUIRE_TRUE( explicitCall.loadFromDetachedText( R"xml(<AreaGraph><Flags names="vaultOpen"/><Area id="hall" x="0" y="0" w="4" h="4"/><Area id="vault" x="4" y="0" w="4" h="4"/>
  <Link from="hall" to="vault" requires="flag(vaultOpen)"/></AreaGraph>)xml",
                                                        "AreaGraphTest" ) );
    GameFlags flags;
    SW_EXPECT_FALSE( explicitCall.canTraverse( hashed_string( "hall" ), hashed_string( "vault" ), flags ) );
    flags.setFlag( hashed_string( "vaultOpen" ) );
    SW_EXPECT_TRUE( explicitCall.canTraverse( hashed_string( "hall" ), hashed_string( "vault" ), flags ) );
}
