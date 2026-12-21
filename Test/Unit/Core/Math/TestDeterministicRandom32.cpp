#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestDeterministicRandom32 )

// DeterministicRandom32Test — 결정적 난수의 도우미: 가중치 고르기(가중치 형식이 정수 · 실수 계산을 고름, 0 · 음수 가중치는 고르지 않음, 합 0 은 비어 있음, 비율,
// 난수를 한 번만 씀, "없음" 몫, 값으로 찾기의 경계), Fisher-Yates 섞기(결정성 · 순열 · 난수 n - 1 번). 수열 · 범위 · 씨앗 0 거절은 `TestMath.cpp`,
// 좌표 해시 · 값 노이즈는 `TestValueNoise.cpp`. nogpu.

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
    SW_EXPECT_TRUE( picked.pickWeightedIndex( listItem, getWeight ) == sw::DeterministicRandom32::findWeightedIndex( listItem, getWeight, manual.nextInt( 0, 7 ) ) );
    SW_EXPECT_EQUAL( manual.getState(), picked.getState() );

    SW_EXPECT_TRUE( picked.pickWeightedIndex( listItem, getFloatWeight ) == sw::DeterministicRandom32::findWeightedIndex( listItem, getFloatWeight, manual.nextFloat() * 8.0f ) );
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
    SW_EXPECT_TRUE( sw::DeterministicRandom32::findWeightedIndex( listItem, getWeight, 0 ) == 0 );
    SW_EXPECT_TRUE( sw::DeterministicRandom32::findWeightedIndex( listItem, getWeight, 2 ) == 0 );
    SW_EXPECT_TRUE( sw::DeterministicRandom32::findWeightedIndex( listItem, getWeight, 3 ) == 2 );
    SW_EXPECT_TRUE( sw::DeterministicRandom32::findWeightedIndex( listItem, getWeight, 4 ) == 2 );
    SW_EXPECT_FALSE( sw::DeterministicRandom32::findWeightedIndex( listItem, getWeight, 5 ).has_value() );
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

SW_TEST_FILE_END()
