#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/TransformHistory.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"

SW_TEST_FILE_BEGIN( TestTransformHistory )

using namespace sw;

constexpr float32 kTolerance = MathUtil::kLooseEpsilon;

SW_TEST_CASE( TransformHistoryTest, RewindsThePathAndSkipsStandingStill )
{
    const Duration   step = Duration::fromMilliseconds( 500 );
    TransformHistory history;
    history.record( float3{ 0.0f, 0.0f, 0.0f }, float3{}, step );
    history.record( float3{ 1.0f, 0.0f, 0.0f }, float3{}, step );
    history.record( float3{ 1.0f, 0.0f, 0.0f }, float3{}, Duration::fromSeconds( 3 ) ); // 멈춤은 담지 않는다
    history.record( float3{ 2.0f, 0.0f, 0.0f }, float3{}, step );
    SW_EXPECT_TRUE( history.getRecorded() == step * 3 );

    TransformHistory::Sample sample{};
    SW_EXPECT_TRUE( history.rewind( step, sample ) );
    SW_EXPECT_NEAR( 2.0f, sample._position._x, kTolerance );
    SW_EXPECT_TRUE( history.rewind( step * 2, sample ) );
    SW_EXPECT_NEAR( 0.0f, sample._position._x, kTolerance );
    SW_EXPECT_FALSE( history.rewind( step, sample ) );
}

SW_TEST_CASE( TransformHistoryTest, DropsOldSamplesBeyondCapacity )
{
    TransformHistory history;
    history.setCapacity( Duration::fromSeconds( 1 ) );
    for ( int32 index = 0; index < 8; ++index )
    {
        history.record( float3{ static_cast<float32>( index ), 0.0f, 0.0f }, float3{}, Duration::fromMilliseconds( 250 ) );
    }
    SW_EXPECT_TRUE( history.getRecorded() == Duration::fromSeconds( 1 ) );
    TransformHistory::Sample sample{};
    SW_EXPECT_TRUE( history.rewind( Duration::fromSeconds( 10 ), sample ) );
    SW_EXPECT_NEAR( 4.0f, sample._position._x, kTolerance );
}

SW_TEST_CASE( StasisChargeTest, AddsAndCapsKeepingDirection )
{
    StasisCharge charge;
    charge.add( float3{ 3.0f, 0.0f, 0.0f }, 10.0f );
    charge.add( float3{ 0.0f, 4.0f, 0.0f }, 10.0f );
    SW_EXPECT_NEAR( 5.0f, charge.getMagnitude(), kTolerance );
    charge.add( float3{ 30.0f, 40.0f, 0.0f }, 10.0f );
    SW_EXPECT_NEAR( 10.0f, charge.getMagnitude(), kTolerance );
    const float3 released = charge.take();
    SW_EXPECT_TRUE( released._x > 0.0f && released._y > released._x );
    SW_EXPECT_NEAR( 0.0f, charge.getMagnitude(), kTolerance );
}

SW_TEST_FILE_END()
