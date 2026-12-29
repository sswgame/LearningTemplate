// RateAccumulator — 비율의 분수 몫을 다음 걸음으로 넘기는지, float32 로 셀 수 없는 합에서 멈추는지.
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/RateAccumulator.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestRateAccumulator )

using namespace sw;

/**
 * @brief [RateAccumulatorTest] 비율 누적기는 분수 몫을 다음 걸음으로 넘겨 긴 시간의 합이 비율 × 시간이 된다 — 하나씩 · 정수 부분 통째로
 */
SW_TEST_CASE( RateAccumulatorTest, CarriesTheFractionAcrossSteps )
{
    RateAccumulator arrival;
    int32           arrivalCount = 0;
    for ( int32 stepIndex = 0; stepIndex < 100; ++stepIndex )
    {
        arrival.add( 0.25f ); // 2 진수로 정확한 몫 — 합이 정확히 25
        while ( arrival.takeOne() )
        {
            ++arrivalCount;
        }
    }
    SW_EXPECT_EQUAL( 25, arrivalCount );
    SW_EXPECT_TRUE( 0.0f <= arrival.getFraction() && arrival.getFraction() < 1.0f );

    RateAccumulator cost;
    int32           costTotal = 0;
    for ( int32 stepIndex = 0; stepIndex < 60; ++stepIndex )
    {
        cost.add( 2.5f / 60.0f * 7.0f ); // 초당 2.5 를 7 초짜리 걸음 60 번
        costTotal += cost.takeWhole();
    }
    SW_EXPECT_TRUE( MathUtil::abs( costTotal - 17 ) <= 1 );
    cost.reset();
    SW_EXPECT_NEAR( 0.0f, cost.getFraction(), 1.0e-6f );
}

/** @brief [RateAccumulatorTest] 자식 역할: 비율 누적기에 2^24 를 넘게 쌓는다. 멈춰야 한다(넘긴 뒤에는 `takeOne` 이 1 을 빼도 값이 그대로라 고리가 끝나지 않는다). */
SW_TEST_CHILD_ROLE( RateAccumulatorTest, PastLimitChild )
{
    RateAccumulator accumulator;
    accumulator.add( RateAccumulator::kMaxFraction );
    accumulator.add( 2.0f );
    SW_EXPECT_TRUE( false ); // 여기까지 오면 멈추지 않은 것이다
}

/** @brief [RateAccumulatorTest] 비율 누적기가 2^24 를 넘는 합을 받으면 까닭을 남기고 프로세스를 멈춘다(0 이 아닌 종료 코드) */
SW_TEST_CASE( RateAccumulatorTest, PastLimitStopsTheProcess, ._pTags = "slow", ._timeout = Duration::fromSeconds( 180 ) )
{
    const test::ChildRunResult child = test::ChildRunResult::runChildRole( "RateAccumulatorTest.PastLimitChild", {}, Duration::fromSeconds( 120 ) );
    SW_EXPECT_TRUE_MSG( child._exitCode.has_value() && *child._exitCode != 0, child.getOutputTail() );
    SW_EXPECT_TRUE_MSG( StringUtil::contains( child._output, "RateAccumulator: add went past 2^24" ), child.getOutputTail() );
}

/**
 * @brief [RateAccumulatorTest] 비율 누적기는 상한(2^24)까지 받고 정수 부분을 0 쪽으로 잘라 뺀다 - 상한 안에서는 1 을 빼면 값이 줄어 하나씩 빼기가 끝난다
 * @details 상한을 넘는 `add` 는 멈춘다(위 자식 역할 테스트). 여기서는 상한 바로 아래 · 위 끝 · 음수가 정의된 결과를 내는지 본다.
 */
SW_TEST_CASE( RateAccumulatorTest, StaysWithinTheExactFloatRange )
{
    RateAccumulator atLimit;
    atLimit.add( RateAccumulator::kMaxFraction );
    SW_EXPECT_EQUAL( 16777216, atLimit.takeWhole() );
    SW_EXPECT_EQUAL( 0.0f, atLimit.getFraction() );

    RateAccumulator large;
    large.add( 1000000.75f ); // 2 진수로 정확하다
    SW_EXPECT_TRUE( large.takeOne() );
    SW_EXPECT_EQUAL( 999999.75f, large.getFraction() ); // 상한 안에서는 1 을 빼면 값이 바뀐다
    SW_EXPECT_EQUAL( 999999, large.takeWhole() );
    SW_EXPECT_EQUAL( 0.75f, large.getFraction() );

    RateAccumulator negative;
    negative.add( -2.5f );
    SW_EXPECT_EQUAL( -2, negative.takeWhole() ); // 0 쪽으로 자른다
    SW_EXPECT_EQUAL( -0.5f, negative.getFraction() );
}

SW_TEST_FILE_END()
