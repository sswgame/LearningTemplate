#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"

#include "Game/Framework/Runtime/World/Encounter/StepEncounterCounter.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestStepEncounter )

// StepEncounterTest — 걸음 조우 한 벌(`StepEncounterCounter`): 주기 방식의 판정(0 이하 끔 · 1 이상 매 걸음 · 1/rate 내림의 배수), 조우 뒤 유예(난수를 쓰지 않음),
// 확률 방식의 결정성(같은 시드 · 걸음이면 같은 걸음), 세이브 값 되돌리기의 범위 검사. 오버월드와 클래식 JRPG 가 이 셈을 함께 쓴다. nogpu.

using namespace sw;

namespace
{
    /** @struct StepEncounterCounterTestAccess @brief `StepEncounterCounter` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct StepEncounterCounterTestAccess
    {
        static constexpr const utf8* kIsPeriodicEncounter = "isPeriodicEncounter";

        static bool isPeriodicEncounter( float32 rate, uint32 stepCount ) { return test::ReflectedMethod<bool( float32, uint32 )>::callStatic<StepEncounterCounter>( kIsPeriodicEncounter, rate, stepCount ); }
    };
} // namespace

/** @brief [StepEncounterTest] 주기 판정: 0 이하는 끄고, 1 이상은 매 걸음이며, 그 사이는 1/rate(내림) 걸음마다다 */
SW_TEST_CASE( StepEncounterTest, PeriodicRuleFollowsRate )
{
    SW_EXPECT_FALSE( StepEncounterCounterTestAccess::isPeriodicEncounter( 0.0f, 4u ) );
    SW_EXPECT_FALSE( StepEncounterCounterTestAccess::isPeriodicEncounter( -1.0f, 4u ) );
    SW_EXPECT_TRUE( StepEncounterCounterTestAccess::isPeriodicEncounter( 1.0f, 3u ) );
    SW_EXPECT_TRUE( StepEncounterCounterTestAccess::isPeriodicEncounter( 2.0f, 7u ) );
    // 0.3 이면 1/0.3 = 3.33 → 3 걸음마다
    SW_EXPECT_FALSE( StepEncounterCounterTestAccess::isPeriodicEncounter( 0.3f, 1u ) );
    SW_EXPECT_FALSE( StepEncounterCounterTestAccess::isPeriodicEncounter( 0.3f, 2u ) );
    SW_EXPECT_TRUE( StepEncounterCounterTestAccess::isPeriodicEncounter( 0.3f, 3u ) );
    SW_EXPECT_TRUE( StepEncounterCounterTestAccess::isPeriodicEncounter( 0.3f, 6u ) );
    // 0.6 이면 1/0.6 = 1.67 → 주기 1(매 걸음) — 높은 확률이 낮은 빈도가 되지 않는다
    SW_EXPECT_TRUE( StepEncounterCounterTestAccess::isPeriodicEncounter( 0.6f, 5u ) );
    SW_EXPECT_TRUE( StepEncounterCounterTestAccess::isPeriodicEncounter( 0.1f, 10u ) ); // float 나누기라 주기 10
    // NaN 은 끄고, 1/rate 가 uint32 밖인 아주 작은 rate 는 주기를 uint32 최댓값으로 묶는다(결함: 정수 변환이 정의되지 않은 동작이었다)
    SW_EXPECT_FALSE( StepEncounterCounterTestAccess::isPeriodicEncounter( std::numeric_limits<float32>::quiet_NaN(), 4u ) );
    SW_EXPECT_FALSE( StepEncounterCounterTestAccess::isPeriodicEncounter( 1.0e-20f, 7u ) );
}

/** @brief [StepEncounterTest] 주기 방식의 셈: 걸음을 세어 주기 걸음에서 나고, 조우 뒤 유예 걸음 동안은 나지 않는다 */
SW_TEST_CASE( StepEncounterTest, PeriodWithGraceAfterEncounter )
{
    StepEncounterCounter::Rule rule;
    rule._mode       = StepEncounterMode::Period;
    rule._rate       = 0.5f; // 2 걸음마다
    rule._graceSteps = 2;

    StepEncounterCounter counter;
    SW_EXPECT_EQUAL( StepEncounterCounter::kNoEncounterYet, counter.getStepsSinceEncounter() ); // 처음은 유예가 없다
    counter.advance();
    SW_EXPECT_FALSE( counter.roll( rule, nullptr ) ); // 1 걸음
    counter.advance();
    SW_REQUIRE_TRUE( counter.roll( rule, nullptr ) ); // 2 걸음
    counter.markEncounter();
    SW_EXPECT_EQUAL( 0, counter.getStepsSinceEncounter() );

    counter.advance(); // 3 걸음 — 주기 아님
    SW_EXPECT_FALSE( counter.roll( rule, nullptr ) );
    counter.advance(); // 4 걸음 — 주기이지만 조우 뒤 2 걸음이라 유예다
    SW_EXPECT_FALSE( counter.roll( rule, nullptr ) );
    counter.advance(); // 5 걸음
    counter.advance(); // 6 걸음 — 유예가 끝났다
    SW_EXPECT_TRUE( counter.roll( rule, nullptr ) );
    SW_EXPECT_EQUAL( 6, counter.getTotalSteps() );

    counter.reset();
    SW_EXPECT_EQUAL( 0, counter.getTotalSteps() );
    SW_EXPECT_EQUAL( StepEncounterCounter::kNoEncounterYet, counter.getStepsSinceEncounter() );
}

/** @brief [StepEncounterTest] 확률 방식: 같은 시드와 걸음이면 같은 걸음에서 나고, 유예 중에는 난수를 쓰지 않는다(뒤 수열이 밀리지 않는다) */
SW_TEST_CASE( StepEncounterTest, ChanceIsDeterministicAndGraceSpendsNoRandom )
{
    StepEncounterCounter::Rule rule;
    rule._mode       = StepEncounterMode::Chance;
    rule._rate       = 0.25f;
    rule._graceSteps = 3;

    const auto runSteps = []( const StepEncounterCounter::Rule& stepRule, uint32 seed, vector<int32>& outListEncounterStep )
    {
        DeterministicRandom32 random( seed );
        StepEncounterCounter  counter;
        for ( int32 step = 1; step <= 200; ++step )
        {
            counter.advance();
            if ( counter.roll( stepRule, &random ) )
            {
                counter.markEncounter();
                outListEncounterStep.push_back( step );
            }
        }
    };
    vector<int32> listFirst;
    vector<int32> listSecond;
    runSteps( rule, 7u, listFirst );
    runSteps( rule, 7u, listSecond );
    SW_REQUIRE_TRUE( listFirst.empty() == false );
    SW_EXPECT_TRUE( listFirst == listSecond );
    for ( size_t index = 1; index < listFirst.size(); ++index )
    {
        SW_EXPECT_TRUE( listFirst[index] - listFirst[index - 1] > rule._graceSteps ); // 유예 걸음에는 나지 않는다
    }

    // 유예 중에는 난수를 쓰지 않는다: 유예 걸음만 굴린 뒤 다음 난수가 손대지 않은 수열의 첫 값과 같다.
    DeterministicRandom32 random( 11u );
    DeterministicRandom32 untouched( 11u );
    StepEncounterCounter  counter;
    counter.markEncounter();
    for ( int32 step = 0; step < rule._graceSteps; ++step )
    {
        counter.advance();
        SW_EXPECT_FALSE( counter.roll( rule, &random ) );
    }
    SW_EXPECT_EQUAL( untouched.nextUint(), random.nextUint() );
}

/** @brief [StepEncounterTest] 범위 방식: 조우 사이 걸음 수가 늘 [하한, 상한] 안이고, 같은 씨앗이면 같은 걸음에서 나며, 난수 수열을 쓰지 않고, 상한 0 은 끈다 */
SW_TEST_CASE( StepEncounterTest, RangeKeepsEveryIntervalInsideItsBounds )
{
    StepEncounterCounter::Rule rule;
    rule._mode     = StepEncounterMode::Range;
    rule._minSteps = 4;
    rule._maxSteps = 9;
    rule._seed     = 7u;

    const auto runSteps = []( const StepEncounterCounter::Rule& stepRule, vector<int32>& outListEncounterStep )
    {
        StepEncounterCounter counter;
        counter.markEncounter(); // 판을 열 때처럼 0 걸음에서 센다
        for ( int32 step = 1; step <= 400; ++step )
        {
            counter.advance();
            if ( counter.roll( stepRule, nullptr ) ) // 난수를 받지 않는다
            {
                counter.markEncounter();
                outListEncounterStep.push_back( step );
            }
        }
    };
    vector<int32> listFirst;
    vector<int32> listSecond;
    runSteps( rule, listFirst );
    runSteps( rule, listSecond );
    SW_REQUIRE_TRUE( listFirst.size() >= 40u ); // 400 걸음을 9 걸음 안쪽으로 나눈다
    SW_EXPECT_TRUE( listFirst == listSecond );
    int32 lastStep     = 0;
    bool  bEveryInside = true;
    bool  bDiffers     = false;
    for ( const int32 step : listFirst )
    {
        const int32 interval = step - lastStep;
        bEveryInside         = bEveryInside && rule._minSteps <= interval && interval <= rule._maxSteps;
        bDiffers             = bDiffers || interval != listFirst.front();
        lastStep             = step;
    }
    SW_EXPECT_TRUE( bEveryInside );
    SW_EXPECT_TRUE( bDiffers ); // 한 값만 나오면 뽑기가 아니다

    // 하한과 상한이 같으면 그 걸음마다다. 조우한 적이 없는 셈은 첫 걸음부터 센다.
    rule._minSteps = 3;
    rule._maxSteps = 3;
    StepEncounterCounter fresh;
    fresh.advance();
    fresh.advance();
    SW_EXPECT_FALSE( fresh.roll( rule, nullptr ) );
    fresh.advance();
    SW_EXPECT_TRUE( fresh.roll( rule, nullptr ) );

    rule._maxSteps = 0; // 끄는 값
    SW_EXPECT_FALSE( fresh.roll( rule, nullptr ) );
}

/** @brief [StepEncounterTest] 세이브 값 되돌리기: 범위 안이면 받고, 음수 · 상한 초과는 바꾸지 않고 거절한다 */
SW_TEST_CASE( StepEncounterTest, RestoreChecksRange )
{
    StepEncounterCounter counter;
    SW_REQUIRE_TRUE( counter.restore( 4, 90 ) );
    SW_EXPECT_EQUAL( 4, counter.getStepsSinceEncounter() );
    SW_EXPECT_EQUAL( 90, counter.getTotalSteps() );
    SW_EXPECT_FALSE( counter.restore( -1, 90 ) );
    SW_EXPECT_FALSE( counter.restore( StepEncounterCounter::kNoEncounterYet + 1, 90 ) );
    SW_EXPECT_FALSE( counter.restore( 4, -1 ) );
    SW_EXPECT_EQUAL( 4, counter.getStepsSinceEncounter() ); // 거절은 셈을 바꾸지 않는다
    SW_EXPECT_EQUAL( 90, counter.getTotalSteps() );
    SW_REQUIRE_TRUE( counter.restore( StepEncounterCounter::kNoEncounterYet, 0 ) ); // "아직 조우 없음" 도 세이브 값이다
}

SW_TEST_FILE_END()
