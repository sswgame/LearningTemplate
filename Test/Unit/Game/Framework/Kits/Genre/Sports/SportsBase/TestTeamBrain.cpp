// 팀의 할 일 나누기와 선수의 몸 — 공은 한 명만 쫓고, 대형과 마크는 겹치지 않으며, 몸은 경계와 서로를 지나지 않는다
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Container/array.h"

#include "Game/Framework/Kits/Genre/Sports/SportsBase/FieldPlayer.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/TeamBrain.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestTeamBrain )

using namespace sw;

namespace
{
    constexpr int32 kTeamSize = 3;

    /** @brief 세 명씩인 두 팀입니다. 골은 +Z 쪽에 있다. */
    struct TeamBrainTest
    {
        array<float3, kTeamSize> _arrTeammate{ float3{ -4.0f, 0.0f, 0.0f }, float3{}, float3{ 4.0f, 0.0f, 0.0f } };
        array<float3, kTeamSize> _arrOpponent{ float3{ 5.0f, 0.0f, 1.0f }, float3{ -5.0f, 0.0f, 1.0f }, float3{ 0.0f, 0.0f, 1.0f } };
        array<float3, kTeamSize> _arrSpot{ float3{ 4.0f, 0.0f, 2.0f }, float3{ 0.0f, 0.0f, 2.0f }, float3{ -4.0f, 0.0f, 2.0f } };
        TeamBrain                _brain{};
        vector<FieldOrder>       _listOrder{};

        TeamBrainTest()
        {
            _brain._listTeammate = vector_reference<const float3>( _arrTeammate.data(), _arrTeammate.size() );
            _brain._listOpponent = vector_reference<const float3>( _arrOpponent.data(), _arrOpponent.size() );
            _brain._listSpot     = vector_reference<const float3>( _arrSpot.data(), _arrSpot.size() );
            _brain._goal         = float3::UnitZ * 10.0f;
            _brain._markDistance = 1.0f;
        }

        int32 countOrder( FieldOrderType type ) const
        {
            int32 count = 0;
            for ( const FieldOrder& order : _listOrder )
            {
                count += order._type == type ? 1 : 0;
            }
            return count;
        }
    };
} // namespace

/** @brief [TeamBrainTest] 공격이면 공을 든 선수를 뺀 나머지가 가장 가까운 자리를 하나씩 맡는다 */
SW_TEST_CASE_F( TeamBrainTest, AttackersTakeOneSpotEach )
{
    _brain._carrier    = 1;
    _brain._bAttacking = SW_TRUE;
    _brain.assignOrders( _listOrder );
    SW_REQUIRE_EQUAL( static_cast<size_t>( kTeamSize ), _listOrder.size() );
    SW_EXPECT_TRUE( _listOrder[1]._type == FieldOrderType::Carry );
    SW_EXPECT_EQUAL( 2, countOrder( FieldOrderType::Support ) );
    SW_EXPECT_TRUE( _listOrder[2]._target == _arrSpot[0] );
    SW_EXPECT_FALSE( _listOrder[0]._target == _listOrder[2]._target );
}

/** @brief [TeamBrainTest] 수비면 상대마다 한 명씩 붙고, 상대와 골 사이에 선다 */
SW_TEST_CASE_F( TeamBrainTest, DefendersMarkBetweenTheOpponentAndTheGoal )
{
    _brain.assignOrders( _listOrder );
    SW_EXPECT_EQUAL( kTeamSize, countOrder( FieldOrderType::Mark ) );
    SW_EXPECT_EQUAL( 1, _listOrder[0]._opponent );
    SW_EXPECT_EQUAL( 2, _listOrder[1]._opponent );
    SW_EXPECT_EQUAL( 0, _listOrder[2]._opponent );
    for ( const FieldOrder& order : _listOrder )
    {
        const float3& opponent = _arrOpponent[order._opponent];
        SW_EXPECT_NEAR( _brain._markDistance, float3::getHorizontalDistance( order._target, opponent ), 1.0e-3f );
        SW_EXPECT_TRUE( float3::getHorizontalDistance( order._target, _brain._goal ) < float3::getHorizontalDistance( opponent, _brain._goal ) );
    }
}

/** @brief [TeamBrainTest] 임자 없는 공은 가장 가까운 한 명만 쫓는다 */
SW_TEST_CASE_F( TeamBrainTest, OnlyTheNearestPlayerChasesALooseBall )
{
    _brain._ball       = float3{ 3.0f, 0.0f, -1.0f };
    _brain._bBallLoose = SW_TRUE;
    _brain.assignOrders( _listOrder );
    SW_EXPECT_EQUAL( 1, countOrder( FieldOrderType::Chase ) );
    SW_EXPECT_TRUE( _listOrder[2]._type == FieldOrderType::Chase );
    SW_EXPECT_TRUE( _listOrder[2]._target == _brain._ball );
}

/** @brief [TeamBrainTest] 선수는 경계 안에서 멈추고 벽을 따라 미끄러지며, 겹친 두 몸은 서로 떨어진다 */
SW_TEST_CASE( FieldPlayerTest, StaysInsideTheBoundsAndApart )
{
    FieldPlayerRules rules;
    rules._acceleration = 18.0f;
    rules._bodyRadius   = 0.35f;
    FieldBounds bounds;
    bounds._min = float2{ -5.0f, -5.0f };
    bounds._max = float2{ 5.0f, 5.0f };

    FieldPlayer runner;
    for ( int32 step = 0; step < 180; ++step )
    {
        runner.step( float3{ 1.0f, 0.0f, 0.2f }, 5.0f, rules, bounds, StepSeconds{ constant::time::kDefaultFixedStepSeconds } );
    }
    SW_EXPECT_NEAR( bounds._max._x - rules._bodyRadius, runner._position._x, 1.0e-3f );
    SW_EXPECT_NEAR( 0.0f, runner._velocity._x, 0.31f ); // 벽으로 미는 한 걸음의 가속까지다
    SW_EXPECT_TRUE( runner._position._z > 0.5f );

    FieldPlayer blocker;
    blocker._position = runner._position - float3::UnitZ * 0.1f;
    FieldPlayer::resolveOverlap( runner, blocker, rules );
    SW_EXPECT_NEAR( rules._bodyRadius * 2.0f, float3::getHorizontalDistance( runner._position, blocker._position ), 1.0e-3f );
}

SW_TEST_FILE_END()
