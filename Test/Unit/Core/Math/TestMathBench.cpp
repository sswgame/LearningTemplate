/**
 * @file TestMathBench.cpp
 * @brief `MathUtil` 의 float32 삼각함수(줄 밖 결정적 구현)와 libm(`std::sin` 등)의 처리량을 나란히 잽니다. 값을 로그(`MathBenchTest.*`)로 남긴다.
 * @details 재는 법: 검사를 끈 Release(`Ninja-Release-NoChecks`)에서 `App --test --test-run-disabled --test-filter=MathBenchTest.*` 5 번, 줄마다 중앙값.
 *          입력 배열 1M 개를 한 번씩 지나고 값은 부름 1000 번의 ns 다. 결과 합(`checksum`)을 함께 찍어 최적화가 루프를 지우지 못하게 한다.
 *          결정적 판이 렌더 · 애니메이션에 쓰기에 느린지 가르는 숫자다(느리면 커널을 고치거나 렌더 쪽 판을 따로 둘 근거가 된다).
 */
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Time/MonotonicClock.h"

#include "Framework/TestCaseRegistration.h"

#include <cmath>

namespace sw
{
    namespace
    {
        struct MathBenchInternal
        {
            static constexpr uint32  kInputCount = 1000000;
            static constexpr float32 kAngleRange = 20.0f; ///< 각도 입력은 [-10, 10) 라디안이다(사분면 축약을 여러 번 지난다)

            /** @brief 걸린 시간 @p elapsedNanos 를 부름 1000 번의 ns 로 바꿉니다. */
            static int64 toNanosPer1000( int64 elapsedNanos ) { return elapsedNanos * 1000 / static_cast<int64>( kInputCount ); }

            /** @brief [0, 1) 의 고르게 퍼진 입력 1M 개입니다. 황금비 수열이라 같은 값이 겹치지 않고 실행마다 같다. */
            static vector<float32> makeUnitInputs()
            {
                vector<float32> listInput;
                listInput.reserve( kInputCount );
                float64 value = 0.0;
                for ( uint32 index = 0; index < kInputCount; ++index )
                {
                    value += 0.6180339887498949;
                    value -= std::floor( value );
                    listInput.push_back( static_cast<float32>( value ) );
                }
                return listInput;
            }

            /** @brief @p function 을 입력마다 한 번씩 불러 걸린 ns 를 돌려주고 결과 합을 @p inoutChecksum 에 더합니다. */
            template <typename TFunction>
            static int64 measure( const vector<float32>& listInput, TFunction function, float64& inoutChecksum )
            {
                float64         sum = 0.0;
                const Stopwatch watch;
                for ( const float32 input : listInput )
                {
                    sum += static_cast<float64>( function( input ) );
                }
                const int64 elapsed = watch.getElapsed().toNanoseconds();
                inoutChecksum += sum;
                return elapsed;
            }
        };
    } // namespace
} // namespace sw

using namespace sw;

/**
 * @brief [MathBenchTest] sin · cos · tan 의 libm 판과 `MathUtil` 판 처리량입니다(입력 1M 개, [-10, 10) 라디안).
 */
SW_TEST_CASE( MathBenchTest, SinCosTanThroughput, ._tags = "bench", ._disabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = MathBenchInternal;
    vector<float32> listInput = Internal::makeUnitInputs();
    for ( float32& input : listInput )
    {
        input = ( input - 0.5f ) * Internal::kAngleRange;
    }

    float64     standardChecksum = 0.0;
    float64     mathChecksum = 0.0;
    const int64 standardSin      = Internal::measure( listInput, []( float32 x ) { return std::sin( x ); }, standardChecksum );
    const int64 mathSin      = Internal::measure( listInput, []( float32 x ) { return MathUtil::sin( x ); }, mathChecksum );
    const int64 standardCos      = Internal::measure( listInput, []( float32 x ) { return std::cos( x ); }, standardChecksum );
    const int64 mathCos      = Internal::measure( listInput, []( float32 x ) { return MathUtil::cos( x ); }, mathChecksum );
    const int64 standardTan      = Internal::measure( listInput, []( float32 x ) { return std::tan( x ); }, standardChecksum );
    const int64 mathTan      = Internal::measure( listInput, []( float32 x ) { return MathUtil::tan( x ); }, mathChecksum );
    SW_LOG_INFO_ID( "MathBenchTest.SinCosTanThroughput", "libm / MathUtil ns per 1000: sin %# / %# · cos %# / %# · tan %# / %# (checksum %# / %#)",
                    Internal::toNanosPer1000( standardSin ), Internal::toNanosPer1000( mathSin ), Internal::toNanosPer1000( standardCos ), Internal::toNanosPer1000( mathCos ),
                    Internal::toNanosPer1000( standardTan ), Internal::toNanosPer1000( mathTan ), standardChecksum, mathChecksum );
    SW_EXPECT_TRUE( MathUtil::isFinite( mathChecksum ) );
}

/**
 * @brief [MathBenchTest] asin · acos · atan2 의 libm 판과 `MathUtil` 판 처리량입니다(asin · acos 는 [-1, 1), atan2 는 단위원 위의 점).
 */
SW_TEST_CASE( MathBenchTest, InverseTrigThroughput, ._tags = "bench", ._disabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = MathBenchInternal;
    vector<float32> listInput = Internal::makeUnitInputs();
    for ( float32& input : listInput )
    {
        input = input * 2.0f - 1.0f;
    }

    float64     standardChecksum = 0.0;
    float64     mathChecksum = 0.0;
    const int64 standardAsin     = Internal::measure( listInput, []( float32 x ) { return std::asin( x ); }, standardChecksum );
    const int64 mathAsin     = Internal::measure( listInput, []( float32 x ) { return MathUtil::asin( x ); }, mathChecksum );
    const int64 standardAcos     = Internal::measure( listInput, []( float32 x ) { return std::acos( x ); }, standardChecksum );
    const int64 mathAcos     = Internal::measure( listInput, []( float32 x ) { return MathUtil::acos( x ); }, mathChecksum );
    // atan2 의 두 인자는 입력 t 하나로 만든다(y = t, x = 1 - 2|t|). 네 사분면을 모두 지난다.
    const int64 standardAtan2 = Internal::measure( listInput, []( float32 x ) { return std::atan2( x, 1.0f - 2.0f * std::fabs( x ) ); }, standardChecksum );
    const int64 mathAtan2 = Internal::measure( listInput, []( float32 x ) { return MathUtil::atan2( x, 1.0f - 2.0f * std::fabs( x ) ); }, mathChecksum );
    SW_LOG_INFO_ID( "MathBenchTest.InverseTrigThroughput", "libm / MathUtil ns per 1000: asin %# / %# · acos %# / %# · atan2 %# / %# (checksum %# / %#)",
                    Internal::toNanosPer1000( standardAsin ), Internal::toNanosPer1000( mathAsin ), Internal::toNanosPer1000( standardAcos ), Internal::toNanosPer1000( mathAcos ),
                    Internal::toNanosPer1000( standardAtan2 ), Internal::toNanosPer1000( mathAtan2 ), standardChecksum, mathChecksum );
    SW_EXPECT_TRUE( MathUtil::isFinite( mathChecksum ) );
}
