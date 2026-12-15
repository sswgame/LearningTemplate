#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/PredictedPawnReplicator.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestPredictedPawnReplicator )

using namespace sw;

namespace
{
    /** @brief 한 축으로만 움직이는 시험 상태입니다. 입력은 그 틱에 옮길 거리다. */
    struct LineState
    {
        float3 _position{ 0.0f, 0.0f, 0.0f };
    };

    LineState stepLine( const LineState& state, const float32& move )
    {
        LineState next = state;
        next._position._x += move;
        return next;
    }

    bool isSameLine( const LineState& left, const LineState& right )
    {
        return MathUtil::abs( left._position._x - right._position._x ) < 0.001f;
    }

    float3 getLinePosition( const LineState& state )
    {
        return state._position;
    }
} // namespace

/**
 * @brief [PredictedPawnReplicatorTest] 고정 틱은 한 프레임에 넷까지만 돌고 더 밀린 시간은 버린다. 쓸 수 없는 간격은 거절한다
 * @details 음성 대조: 상한을 두지 않으면 첫 기대가 10 틱으로 지고, 밀린 시간을 남기면 다음 프레임이 0 이 아니다.
 */
SW_TEST_CASE( PredictedPawnReplicatorTest, FixedTicksCapPerFrame )
{
    PredictedPawnReplicator<LineState, float32> replicator;
    SW_EXPECT_EQUAL( 0, replicator.consumeTicks( 1.0f ) ); // 간격을 받기 전에는 틱이 없다(0 간격으로 나누지 않는다)
    SW_EXPECT_FALSE( replicator.initialize( Duration::zero(), PredictionSmootherDesc{} ) );
    SW_EXPECT_EQUAL( 0, replicator.consumeTicks( 1.0f ) ); // 거절한 간격도 쓰지 않는다
    SW_REQUIRE_TRUE( replicator.initialize( Duration::fromSeconds( 0.1f ), PredictionSmootherDesc{} ) );
    SW_EXPECT_EQUAL( 4, replicator.consumeTicks( 1.0f ) );
    SW_EXPECT_EQUAL( 0, replicator.consumeTicks( 0.05f ) );
    SW_EXPECT_NEAR( 0.5f, replicator.computeTickAlpha(), 0.001f );
    SW_EXPECT_EQUAL( 1, replicator.consumeTicks( 0.06f ) );
}

/**
 * @brief [PredictedPawnReplicatorTest] 30 Hz 틱에 60 Hz 프레임을 주면 두 프레임마다 꼭 한 틱이다 — 정수 누적이라 float 경계에서 틱이 밀리거나 남은 시간이 음수가 되지 않는다
 */
SW_TEST_CASE( PredictedPawnReplicatorTest, FixedTicksFollowFramesExactly )
{
    PredictedPawnReplicator<LineState, float32> replicator;
    SW_REQUIRE_TRUE( replicator.initialize( Duration::fromSeconds( 1.0f / 30.0f ), PredictionSmootherDesc{} ) );
    int32 tickCount = 0;
    for ( int32 frame = 0; frame < 600; ++frame )
    {
        const int32 ticks = replicator.consumeTicks( 1.0f / 60.0f );
        SW_EXPECT_EQUAL( frame % 2 == 1 ? 1 : 0, ticks );
        tickCount += ticks;
    }
    SW_EXPECT_EQUAL( 300, tickCount );
}

/**
 * @brief [PredictedPawnReplicatorTest] 입력 틱마다 발동은 선의 상한만큼만 실리고 나머지는 다음 입력 틱으로 넘어간다
 */
SW_TEST_CASE( PredictedPawnReplicatorTest, TriggersCarryOverTheWireLimit )
{
    PredictedPawnReplicator<LineState, float32> replicator;
    SW_REQUIRE_TRUE( replicator.initialize( Duration::fromSeconds( 0.1f ), PredictionSmootherDesc{} ) );
    vector<ControlTrigger> listTrigger;
    for ( int32 index = 0; index < ControlIntent::kMaxTriggers + 2; ++index )
    {
        listTrigger.emplace_back( 0, 0.0f, 0.0f, ControlViewTick::makePresent() );
    }
    replicator.collectTriggers( listTrigger );
    ControlIntent first;
    replicator.takeTriggers( first );
    SW_EXPECT_EQUAL( static_cast<size_t>( ControlIntent::kMaxTriggers ), first._listTrigger.size() );
    ControlIntent second;
    replicator.takeTriggers( second );
    SW_EXPECT_EQUAL( size_t( 2 ), second._listTrigger.size() );
}

/**
 * @brief [PredictedPawnReplicatorTest] 틀린 예측은 서버 상태에서 남은 입력을 다시 돌려 맞추고, 그 차이를 화면 오프셋으로 녹인다. 맞춘 틱의 소유자 상태는 다시 받지 않는다
 */
SW_TEST_CASE( PredictedPawnReplicatorTest, ReconcileReplaysAndSmooths )
{
    PredictedPawnReplicator<LineState, float32> replicator;
    SW_REQUIRE_TRUE( replicator.initialize( Duration::fromSeconds( 0.1f ), PredictionSmootherDesc{ Duration::fromSeconds( 0.1 ), 10.0f } ) );
    LineState current;
    for ( uint32 tick = 1; tick <= 3; ++tick )
    {
        current = stepLine( current, 1.0f );
        SW_REQUIRE_TRUE( replicator.record( tick, 1.0f, current ) );
    }
    // 서버는 틱 1 에서 0.5 만 갔다 — 틱 2 · 3 의 입력을 다시 돌려 2.5 가 된다.
    NetOwnerState owner;
    owner._bPresent  = SW_TRUE;
    owner._inputTick = 1;
    SW_REQUIRE_TRUE( replicator.isNewOwnerState( &owner ) );
    LineState server;
    server._position._x                    = 0.5f;
    const PredictionReconcileResult result = replicator.reconcile( 1, server, current, &getLinePosition, &stepLine, &isSameLine );
    SW_EXPECT_TRUE( result == PredictionReconcileResult::Corrected );
    SW_EXPECT_NEAR( 2.5f, current._position._x, 0.001f );
    SW_EXPECT_NEAR( 0.5f, replicator.getDisplayOffset()._x, 0.001f ); // 3 에 그리던 것을 2.5 로 옮겼다
    SW_EXPECT_FALSE( replicator.isNewOwnerState( &owner ) );
    SW_EXPECT_EQUAL( 1u, replicator.getCorrectionCount() );
}

SW_TEST_FILE_END()
