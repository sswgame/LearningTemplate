// SeaCrewRosterTest — 항해의 호스트가 원격 선원 여럿의 축을 하나로 고르고, 선원마다 어디까지 치렀는지 돌려주는 규칙(nogpu).
#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/SeaVoyage/SeaCrewRoster.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestSeaCrewRoster )

using namespace sw;

namespace
{
    constexpr int32 kFirst  = 3; ///< 먼저 온 선원. 번호의 크기는 차례와 무관하다
    constexpr int32 kSecond = 1;

    SeaCrewInput makeInput( float32 walkX, float32 helmX, uint32 tick )
    {
        SeaCrewInput input;
        input._walkX = walkX;
        input._helmX = helmX;
        input._tick  = tick;
        return input;
    }
} // namespace

/** @brief [SeaCrewRosterTest] 축마다 잡은 선원 가운데 먼저 온 사람의 것을 쓰고, 그 사람이 축을 놓으면 다음 사람의 것이 이어진다 */
SW_TEST_CASE( SeaCrewRosterTest, FirstHolderOfAnAxisWins )
{
    SeaCrewRoster roster;
    SW_EXPECT_EQUAL( 0.0f, roster.computeWalk()._x );
    SW_EXPECT_EQUAL( 0.0f, roster.computeHelm()._x );
    roster.receiveInput( kFirst, makeInput( 1.0f, 0.0f, 10 ) );
    roster.receiveInput( kSecond, makeInput( -1.0f, -1.0f, 20 ) );
    SW_EXPECT_NEAR( 1.0f, roster.computeWalk()._x, 1.0e-4f );
    SW_EXPECT_NEAR( -1.0f, roster.computeHelm()._x, 1.0e-4f ); // 조타는 둘째만 잡았다
    roster.receiveInput( kFirst, makeInput( 0.0f, 0.0f, 11 ) );
    SW_EXPECT_NEAR( -1.0f, roster.computeWalk()._x, 1.0e-4f );
}

/** @brief [SeaCrewRosterTest] 떠난 선원의 축만 놓인다 — 남은 선원의 걷기 · 조타와 확인 틱은 그대로다 */
SW_TEST_CASE( SeaCrewRosterTest, LeavingReleasesOnlyItsOwnAxes )
{
    SeaCrewRoster roster;
    roster.receiveInput( kFirst, makeInput( 1.0f, 1.0f, 10 ) );
    roster.receiveInput( kSecond, makeInput( -1.0f, 0.0f, 20 ) );
    roster.release( kFirst );
    SW_EXPECT_NEAR( -1.0f, roster.computeWalk()._x, 1.0e-4f );
    SW_EXPECT_EQUAL( 0.0f, roster.computeHelm()._x );
    SW_EXPECT_EQUAL( 0u, roster.computeInputAck( kFirst ) );
    SW_EXPECT_EQUAL( 20u, roster.computeInputAck( kSecond ) );
    roster.release( 7 ); // 조작을 보낸 적 없는 연결
    SW_EXPECT_NEAR( -1.0f, roster.computeWalk()._x, 1.0e-4f );
}

/** @brief [SeaCrewRosterTest] 확인 틱은 선원마다 마지막 조작의 틱에 그 뒤 흐른 틱을 더한 것이다. 조작을 보낸 적 없으면 0 이다 */
SW_TEST_CASE( SeaCrewRosterTest, AckFollowsEachCrewsOwnInput )
{
    SeaCrewRoster roster;
    roster.receiveInput( kFirst, makeInput( 0.0f, 0.0f, 10 ) );
    roster.advance( GameSeconds{ NetClock::kTickStep * 4.0f } );
    roster.receiveInput( kSecond, makeInput( 0.0f, 0.0f, 100 ) );
    roster.advance( GameSeconds{ NetClock::kTickStep * 2.0f } );
    SW_EXPECT_EQUAL( 16u, roster.computeInputAck( kFirst ) );
    SW_EXPECT_EQUAL( 102u, roster.computeInputAck( kSecond ) );
    SW_EXPECT_EQUAL( 0u, roster.computeInputAck( 7 ) );
}

/** @brief [SeaCrewRosterTest] 플레이어를 움직이는 선원만 남이 걷지 않는다 — 함께 걷기를 잡았어도 밀린 선원과 구경하는 연결에는 남이 걷는 것이다 */
SW_TEST_CASE( SeaCrewRosterTest, OnlyTheWalkingCrewPredicts )
{
    SeaCrewRoster roster;
    SW_EXPECT_FALSE( roster.isOtherWalking( kFirst ) );
    roster.receiveInput( kFirst, makeInput( 1.0f, 0.0f, 10 ) );
    roster.receiveInput( kSecond, makeInput( -1.0f, 0.0f, 20 ) );
    SW_EXPECT_FALSE( roster.isOtherWalking( kFirst ) );
    SW_EXPECT_TRUE( roster.isOtherWalking( kSecond ) );
    SW_EXPECT_TRUE( roster.isOtherWalking( 7 ) );
    roster.clear();
    SW_EXPECT_FALSE( roster.isOtherWalking( kSecond ) );
}

SW_TEST_FILE_END()
