#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"

#include <cmath>
#include <limits>

namespace sw
{
    /** @struct DeterministicRandom32TestAccess @brief `DeterministicRandom32` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct DeterministicRandom32TestAccess
    {
        template <typename... Args>
        static decltype( auto ) findWeightedIndex( Args&&... args )
        {
            return DeterministicRandom32::findWeightedIndex( std::forward<Args>( args )... );
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestDeterministicRandom32 )

// DeterministicRandom32Test — 결정적 난수의 도우미: 가중치 고르기(가중치 형식이 정수 · 실수 계산을 고름, 0 · 음수 가중치는 고르지 않음, 합 0 은 비어 있음, 비율,
// 난수를 한 번만 씀, "없음" 몫, 값으로 찾기의 경계, int32 를 넘는 정수 합), Fisher-Yates 섞기(결정성 · 순열 · 난수 n - 1 번), 범위 실수의 위 끝, 확률 0 · 1.
// 수열 · 정수 범위 · 씨앗 0 거절은 `TestMath.cpp`, 좌표 해시 · 값 노이즈는 `TestNoise.cpp`. nogpu.

namespace
{
    struct WeightedItem
    {
        int32 _weight{ 0 };
    };

    int32 getWeight( const WeightedItem& item )
    {
        return item._weight;
    }

    float32 getFloatWeight( const WeightedItem& item )
    {
        return static_cast<float32>( item._weight );
    }
} // namespace

/**
 * @brief [DeterministicRandom32Test] 정수 가중치: 0 · 음수는 고르지 않고, 합이 0 이하이거나 비었으면 비어 있으며, 고른 비율이 가중치를 따른다
 */
SW_TEST_CASE( DeterministicRandom32Test, IntWeightsSkipNonPositiveAndFollowRatio )
{
    sw::DeterministicRandom32      random( 2024u );
    const sw::vector<WeightedItem> listItem   = { { 1 }, { 0 }, { -5 }, { 3 } };
    int32                          arrHit[4]  = {};
    constexpr int32                kDrawCount = 4000;
    for ( int32 draw = 0; draw < kDrawCount; ++draw )
    {
        const sw::optional<int32> index = random.pickWeightedIndex( listItem, getWeight );
        SW_REQUIRE_TRUE( index == 0 || index == 3 );
        ++arrHit[*index];
    }
    SW_EXPECT_EQUAL( 0, arrHit[1] );
    SW_EXPECT_EQUAL( 0, arrHit[2] );
    SW_EXPECT_NEAR( 0.25, static_cast<float64>( arrHit[0] ) / kDrawCount, 0.03 );

    const sw::vector<WeightedItem> listZero = { { 0 }, { -1 } };
    SW_EXPECT_FALSE( random.pickWeightedIndex( listZero, getWeight ).has_value() );
    SW_EXPECT_FALSE( random.pickWeightedIndex( sw::vector<WeightedItem>{}, getWeight ).has_value() );
    const sw::vector<WeightedItem> listOne = { { 0 }, { 7 }, { 0 } };
    SW_EXPECT_TRUE( random.pickWeightedIndex( listOne, getWeight ) == 1 );
}

/**
 * @brief [DeterministicRandom32Test] 가중치 고르기는 난수를 정확히 한 번 쓴다(정수 가중치는 `nextInt( 0, 합 - 1 )`, 실수는 `nextFloat`) — 고르기가 끼어도 뒤 수열이 같다. 합 0 이면 쓰지 않는다
 */
SW_TEST_CASE( DeterministicRandom32Test, WeightedPickConsumesExactlyOneDraw )
{
    const sw::vector<WeightedItem> listItem = { { 2 }, { 5 }, { 1 } };

    sw::DeterministicRandom32 picked( 99u );
    sw::DeterministicRandom32 manual( 99u );
    SW_EXPECT_TRUE( picked.pickWeightedIndex( listItem, getWeight ) == sw::DeterministicRandom32TestAccess::findWeightedIndex( listItem, getWeight, manual.nextInt( 0, 7 ) ) );
    SW_EXPECT_EQUAL( manual.getState(), picked.getState() );

    SW_EXPECT_TRUE( picked.pickWeightedIndex( listItem, getFloatWeight ) == sw::DeterministicRandom32TestAccess::findWeightedIndex( listItem, getFloatWeight, manual.nextFloat() * 8.0f ) );
    SW_EXPECT_EQUAL( manual.getState(), picked.getState() );

    const uint32                   stateBefore = picked.getState();
    const sw::vector<WeightedItem> listZero    = { { 0 } };
    SW_EXPECT_FALSE( picked.pickWeightedIndex( listZero, getFloatWeight ).has_value() );
    SW_EXPECT_FALSE( picked.pickWeightedIndex( listZero, getWeight, 5 ).has_value() ); // "없음" 몫만 있으면 고를 것이 없다
    SW_EXPECT_EQUAL( stateBefore, picked.getState() );
}

/**
 * @brief [DeterministicRandom32Test] 실수 가중치도 0 · 음수는 고르지 않고 양수 하나뿐이면 늘 그것이다
 */
SW_TEST_CASE( DeterministicRandom32Test, FloatWeightsNeverPickNonPositive )
{
    sw::DeterministicRandom32      random( 5u );
    const sw::vector<WeightedItem> listItem  = { { 0 }, { 4 }, { -2 }, { 1 } };
    int32                          arrHit[4] = {};
    for ( int32 draw = 0; draw < 2000; ++draw )
    {
        const sw::optional<int32> index = random.pickWeightedIndex( listItem, getFloatWeight );
        SW_REQUIRE_TRUE( index.has_value() && 0 <= *index && *index < 4 );
        ++arrHit[*index];
    }
    SW_EXPECT_EQUAL( 0, arrHit[0] );
    SW_EXPECT_EQUAL( 0, arrHit[2] );
    SW_EXPECT_NEAR( 0.8, static_cast<float64>( arrHit[1] ) / 2000.0, 0.04 );

    const sw::vector<WeightedItem> listLast = { { 0 }, { 0 }, { 3 } };
    for ( int32 draw = 0; draw < 50; ++draw )
    {
        SW_EXPECT_TRUE( random.pickWeightedIndex( listLast, getFloatWeight ) == 2 );
    }
}

/**
 * @brief [DeterministicRandom32Test] "없음" 몫은 목록 뒤에 붙는다 — 그 몫에 떨어지면 비어 있고 비율이 몫을 따른다. 음수 몫은 0 이다
 */
SW_TEST_CASE( DeterministicRandom32Test, NoneWeightLeavesTheTailEmpty )
{
    sw::DeterministicRandom32      random( 77u );
    const sw::vector<WeightedItem> listItem  = { { 1 }, { 1 } };
    int32                          noneCount = 0;
    for ( int32 draw = 0; draw < 4000; ++draw )
    {
        noneCount += random.pickWeightedIndex( listItem, getFloatWeight, 2.0f ).has_value() ? 0 : 1;
    }
    SW_EXPECT_NEAR( 0.5, static_cast<float64>( noneCount ) / 4000.0, 0.03 );
    for ( int32 draw = 0; draw < 50; ++draw )
    {
        SW_EXPECT_TRUE( random.pickWeightedIndex( listItem, getWeight, -3 ).has_value() );
    }
}

/**
 * @brief [DeterministicRandom32Test] 값으로 찾기: 누적 구간의 왼쪽 끝은 그 원소, 오른쪽 끝은 다음 원소이고, 합 이상은 비어 있다. 0 가중치는 구간이 없다
 */
SW_TEST_CASE( DeterministicRandom32Test, FindWeightedIndexUsesHalfOpenRanges )
{
    const sw::vector<WeightedItem> listItem = { { 3 }, { 0 }, { 2 } };
    SW_EXPECT_TRUE( sw::DeterministicRandom32TestAccess::findWeightedIndex( listItem, getWeight, 0 ) == 0 );
    SW_EXPECT_TRUE( sw::DeterministicRandom32TestAccess::findWeightedIndex( listItem, getWeight, 2 ) == 0 );
    SW_EXPECT_TRUE( sw::DeterministicRandom32TestAccess::findWeightedIndex( listItem, getWeight, 3 ) == 2 );
    SW_EXPECT_TRUE( sw::DeterministicRandom32TestAccess::findWeightedIndex( listItem, getWeight, 4 ) == 2 );
    SW_EXPECT_FALSE( sw::DeterministicRandom32TestAccess::findWeightedIndex( listItem, getWeight, 5 ).has_value() );
    SW_EXPECT_EQUAL( 5, sw::DeterministicRandom32::sumWeights( listItem, getWeight ) );
}

/**
 * @brief [DeterministicRandom32Test] 섞기는 같은 씨앗이면 같은 순서, 원소를 잃거나 겹치지 않으며, 난수를 n - 1 번 쓴다. 0 · 1 개는 난수를 쓰지 않는다
 */
SW_TEST_CASE( DeterministicRandom32Test, ShuffleIsDeterministicPermutation )
{
    sw::vector<int32> listFirst;
    for ( int32 value = 0; value < 20; ++value )
    {
        listFirst.push_back( value );
    }
    sw::vector<int32> listSecond = listFirst;

    sw::DeterministicRandom32 randomA( 31337u );
    sw::DeterministicRandom32 randomB( 31337u );
    randomA.shuffle( listFirst );
    randomB.shuffle( listSecond );
    SW_EXPECT_TRUE( listFirst == listSecond );

    bool arrSeen[20] = {};
    for ( const int32 value : listFirst )
    {
        SW_REQUIRE_TRUE( 0 <= value && value < 20 );
        SW_EXPECT_FALSE( arrSeen[value] );
        arrSeen[value] = true;
    }

    sw::DeterministicRandom32 manual( 31337u );
    for ( int32 index = 19; index > 0; --index )
    {
        (void)manual.nextInt( 0, index );
    }
    SW_EXPECT_EQUAL( manual.getState(), randomA.getState() );

    const uint32      stateBefore = randomA.getState();
    sw::vector<int32> listEmpty;
    sw::vector<int32> listSingle = { 7 };
    randomA.shuffle( listEmpty );
    randomA.shuffle( listSingle );
    SW_EXPECT_EQUAL( stateBefore, randomA.getState() );
    SW_EXPECT_EQUAL( 7, listSingle[0] );
}

/**
 * @brief [DeterministicRandom32Test] 값으로 섞기: 원소가 둘 미만이면 자리 함수를 부르지 않고, 부를 때는 남은 칸 수를 큰 쪽부터 주며 순열이 보존된다
 */
SW_TEST_CASE( DeterministicRandom32Test, ShuffleWithIndexAsksOncePerRemainingSlot )
{
    int32             callCount = 0;
    sw::vector<int32> listEmpty;
    sw::vector<int32> listSingle = { 7 };
    const auto        countCalls = [&callCount]( size_t )
    {
        ++callCount;
        return size_t{ 0 };
    };
    sw::DeterministicRandom32::shuffleWithIndex( listEmpty, countCalls );
    sw::DeterministicRandom32::shuffleWithIndex( listSingle, countCalls );
    SW_EXPECT_EQUAL( 0, callCount );
    SW_EXPECT_EQUAL( 7, listSingle[0] );

    // 늘 첫 자리를 고르면 뒤에서부터 첫 칸과 바꾼다: {0,1,2,3} → {3,1,2,0} → {2,1,3,0} → {1,2,3,0}
    sw::vector<int32>  listValue = { 0, 1, 2, 3 };
    sw::vector<size_t> listAsked;
    sw::DeterministicRandom32::shuffleWithIndex( listValue, [&listAsked]( size_t count )
    {
        listAsked.push_back( count );
        return size_t{ 0 };
    } );
    SW_EXPECT_TRUE( ( listAsked == sw::vector<size_t>{ 4, 3, 2 } ) );
    SW_EXPECT_TRUE( ( listValue == sw::vector<int32>{ 1, 2, 3, 0 } ) );
}

/**
 * @brief [DeterministicRandom32Test] 범위 실수는 위 끝을 내지 않는다 — 난수가 가장 클 때 `1 + ( 1 - 2^-24 )` 가 반올림으로 2 가 되던 결함(감사 AA)
 * @details 씨앗 0x849BA73E 의 다음 값이 0xFFFFFF00 이라 `nextFloat` 가 가장 큰 값(1 - 2^-24)을 낸다. 64 비트 수열도 같은 함수(`mapToHalfOpenRange`)를 쓴다.
 */
SW_TEST_CASE( DeterministicRandom32Test, RangeNeverReturnsItsUpperEnd )
{
    constexpr uint32 kSeedBeforeLargestUnit = 0x849BA73Eu;
    static_assert( sw::DeterministicRandom32::step( kSeedBeforeLargestUnit ) == 0xFFFFFF00u, "다음 값이 단위 실수가 읽는 비트를 모두 켠다" );
    constexpr float32 kLargestUnit = sw::DeterministicRandom32::toUnit24( 0xFFFFFF00u );
    SW_EXPECT_TRUE_MSG( 1.0f + ( 2.0f - 1.0f ) * kLargestUnit == 2.0f, "자르지 않은 보간은 끝값으로 반올림된다(이 자르기가 없애는 결함)" );

    sw::DeterministicRandom32 random( kSeedBeforeLargestUnit );
    const float32             value = random.nextRange( 1.0f, 2.0f );
    SW_EXPECT_TRUE( value == std::nextafter( 2.0f, 1.0f ) );

    SW_EXPECT_TRUE( sw::DeterministicRandom32::mapToHalfOpenRange( kLargestUnit, 2.0f, 1.0f ) > 1.0f ); // 뒤집힌 범위도 끝을 내지 않는다
    SW_EXPECT_TRUE( sw::DeterministicRandom32::mapToHalfOpenRange( 0.0f, 1.0f, 2.0f ) == 1.0f );
    SW_EXPECT_TRUE( sw::DeterministicRandom32::mapToHalfOpenRange( 0.5f, 3.0f, 3.0f ) == 3.0f );  // 빈 범위는 그 값이다
    SW_EXPECT_TRUE( sw::DeterministicRandom32::mapToHalfOpenRange( 0.5f, -3.0f, 5.0f ) == 1.0f ); // 끝에 닿지 않는 값은 그대로다
}

/**
 * @brief [DeterministicRandom32Test] 확률 0 은 늘 거짓, 1 은 늘 참이다 — 난수가 가장 작을 때(0)와 가장 클 때(1 - 2^-24)도 같다
 */
SW_TEST_CASE( DeterministicRandom32Test, ChanceZeroIsNeverAndOneIsAlways )
{
    constexpr uint32 kSeedBeforeSmallestUnit = 0xCED634A1u;
    constexpr uint32 kSeedBeforeLargestUnit  = 0x849BA73Eu;
    static_assert( sw::DeterministicRandom32::toUnit24( sw::DeterministicRandom32::step( kSeedBeforeSmallestUnit ) ) == 0.0f, "the next unit float is 0" );

    sw::DeterministicRandom32 smallest( kSeedBeforeSmallestUnit );
    SW_EXPECT_FALSE( smallest.nextChance( 0.0f ) );
    sw::DeterministicRandom32 largest( kSeedBeforeLargestUnit );
    SW_EXPECT_TRUE( largest.nextChance( 1.0f ) );

    sw::DeterministicRandom32 random( 11u );
    for ( int32 draw = 0; draw < 2000; ++draw )
    {
        SW_REQUIRE_FALSE( random.nextChance( 0.0f ) );
        SW_REQUIRE_TRUE( random.nextChance( 1.0f ) );
    }
}

/**
 * @brief [DeterministicRandom32Test] 맞는 원소의 몫: 음수 가중치는 0 으로 치고, 합이 0 이하이거나 비었으면 0 이다
 */
SW_TEST_CASE( DeterministicRandom32Test, WeightedChanceCountsNegativeWeightsAsZero )
{
    const auto isHeavy = []( const WeightedItem& item )
    { return item._weight >= 3 || item._weight < 0; };

    const sw::vector<WeightedItem> listItem = { { 1 }, { 3 }, { -8 }, { 4 } };
    SW_EXPECT_NEAR( 7.0f / 8.0f, sw::DeterministicRandom32::computeWeightedChance( listItem, getWeight, isHeavy ), 1e-6f );
    SW_EXPECT_NEAR( 7.0f / 8.0f, sw::DeterministicRandom32::computeWeightedChance( listItem, getFloatWeight, isHeavy ), 1e-6f );

    const sw::vector<WeightedItem> listNonPositive = { { 0 }, { -2 } };
    SW_EXPECT_EQUAL( 0.0f, sw::DeterministicRandom32::computeWeightedChance( listNonPositive, getWeight, isHeavy ) );
    SW_EXPECT_EQUAL( 0.0f, sw::DeterministicRandom32::computeWeightedChance( sw::vector<WeightedItem>{}, getWeight, isHeavy ) );
}

/**
 * @brief [DeterministicRandom32Test] 정수 가중치 합이 int32 를 넘으면 단언하고 최댓값에서 멈춘다(감사 AB — 그대로 더하면 부호 있는 넘침이고 감긴 음수 합은 "고를 것 없음" 이 된다)
 */
SW_TEST_CASE( DeterministicRandom32Test, IntWeightSumPastInt32AssertsAndSaturates )
{
    constexpr int32                kMaxWeight = std::numeric_limits<int32>::max();
    const sw::vector<WeightedItem> listWithin = { { kMaxWeight - 1 }, { 1 } };
    {
        const sw::test::ScopedAssertCapture capture;
        SW_EXPECT_EQUAL( kMaxWeight, sw::DeterministicRandom32::sumWeights( listWithin, getWeight ) ); // 꼭 닿는 합은 넘침이 아니다
        SW_EXPECT_EQUAL( 0u, capture.getCount() );
    }

    SW_EXPECT_LOG( SW_ASSERT_LOG_ID );
    const sw::test::ScopedAssertCapture capture;
    const sw::vector<WeightedItem>      listOver = { { kMaxWeight }, { kMaxWeight }, { 5 } };
    SW_EXPECT_EQUAL( kMaxWeight, sw::DeterministicRandom32::sumWeights( listOver, getWeight ) );
    if constexpr ( sw::test::ScopedAssertCapture::kAssertsAreActive )
        SW_EXPECT_EQUAL( 2u, capture.getCount() );

    sw::DeterministicRandom32 random( 3u );
    const sw::optional<int32> index = random.pickWeightedIndex( listOver, getWeight );
    SW_EXPECT_TRUE( index == 0 ); // 굴림은 [0, 최댓값) 이라 첫 원소의 구간 안이다
}

/**
 * @brief [DeterministicRandom32Test] 원판 점은 반지름 안에 있고, 난수를 거리 → 각 차례로 두 번 쓰며, 넓이에 고르다
 * @details 변이: 거리의 제곱근을 빼면 안쪽 절반 반지름에 드는 비율이 1/4 에서 1/2 로 올라 마지막 단언이 진다. 차례를 바꾸면 둘째 단언이 진다.
 */
SW_TEST_CASE( DeterministicRandom32Test, NextInDiskIsUniformAndOrdered )
{
    constexpr float32 kRadius = 10.0f;
    constexpr uint32  kSeed   = 20261228u;

    sw::DeterministicRandom32 random( kSeed );
    sw::DeterministicRandom32 reference( kSeed );
    const sw::float2          first    = random.nextInDisk( kRadius );
    const float32             distance = kRadius * sw::MathUtil::sqrt( reference.nextFloat() );
    const float32             angle    = reference.nextFloat() * sw::MathUtil::kTwoPi;
    SW_EXPECT_NEAR( sw::MathUtil::cos( angle ) * distance, first._x, 1e-5 );
    SW_EXPECT_NEAR( sw::MathUtil::sin( angle ) * distance, first._y, 1e-5 );
    SW_EXPECT_EQUAL( reference.getState(), random.getState() ); // 난수 두 번

    constexpr int32 kSampleCount = 4000;
    int32           innerCount   = 0;
    for ( int32 index = 0; index < kSampleCount; ++index )
    {
        const float32 length = random.nextInDisk( kRadius ).getLength();
        SW_EXPECT_TRUE( length <= kRadius + 1e-4f );
        innerCount += length < kRadius * 0.5f ? 1 : 0;
    }
    // 안쪽 절반 반지름의 넓이는 전체의 1/4 이다(표본 4000 의 표준 편차는 약 27).
    SW_EXPECT_TRUE( 850 <= innerCount && innerCount <= 1150 );
}

SW_TEST_FILE_END()
