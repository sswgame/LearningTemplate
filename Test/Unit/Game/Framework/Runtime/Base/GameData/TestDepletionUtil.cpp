#include "pch.h"

#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"

#include "Framework/TestCaseRegistration.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestDepletionUtil )

using namespace sw;

/** @brief [DepletionUtil] 값보다 적게 깎으면 그 양만 줄고 소진이 아니다. */
SW_TEST_CASE( DepletionUtil, TakesLessThanValue )
{
    int32      hp     = 10;
    const DepletionResult<int32> result = DepletionUtil::take( hp, 3 );
    SW_EXPECT_EQUAL( 7, hp );
    SW_EXPECT_EQUAL( 3, result._taken );
    SW_EXPECT_TRUE( result._bDepleted == SW_FALSE );
}

/** @brief [DepletionUtil] 넘치면 남은 만큼만 깎고 0 에서 멈춘다 — 실제 깎은 양을 돌려준다. */
SW_TEST_CASE( DepletionUtil, OverkillStopsAtZero )
{
    float32    health = 2.5f;
    const DepletionResult<float32> result = DepletionUtil::take( health, 10.0f );
    SW_EXPECT_NEAR( 0.0f, health, 1.0e-6f );
    SW_EXPECT_NEAR( 2.5f, result._taken, 1.0e-6f );
    SW_EXPECT_TRUE( result._bDepleted == SW_TRUE );
}

/** @brief [DepletionUtil] 음수 양은 회복이 아니다. */
SW_TEST_CASE( DepletionUtil, NegativeAmountTakesNothing )
{
    int32      hp     = 5;
    const DepletionResult<int32> result = DepletionUtil::take( hp, -4 );
    SW_EXPECT_EQUAL( 5, hp );
    SW_EXPECT_EQUAL( 0, result._taken );
    SW_EXPECT_TRUE( result._bDepleted == SW_FALSE );
}

/** @brief [DepletionUtil] NaN 양(0 으로 나눈 피해 식)은 깎지 않는다 — 값을 통째로 깎아 한 번에 죽이지 않는다. */
SW_TEST_CASE( DepletionUtil, NaNAmountTakesNothing )
{
    float32    health = 8.0f;
    const DepletionResult<float32> result = DepletionUtil::take( health, std::numeric_limits<float32>::quiet_NaN() );
    SW_EXPECT_NEAR( 8.0f, health, 1.0e-6f );
    SW_EXPECT_NEAR( 0.0f, result._taken, 1.0e-6f );
    SW_EXPECT_TRUE( result._bDepleted == SW_FALSE );
}

/** @brief [DepletionUtil] 비율은 0..1 로 자르고, 최대가 0 이면 나누지 않고 0 이다. */
SW_TEST_CASE( DepletionUtil, RatioClampsAndGuardsZeroMax )
{
    SW_EXPECT_NEAR( 0.25f, DepletionUtil::ratio( 25, 100 ), 1.0e-6f );
    SW_EXPECT_NEAR( 1.0f, DepletionUtil::ratio( 12.0f, 10.0f ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.0f, DepletionUtil::ratio( 5.0f, 0.0f ), 1.0e-6f );
}

SW_TEST_FILE_END()
