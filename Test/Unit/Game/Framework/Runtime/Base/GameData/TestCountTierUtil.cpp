#include "pch.h"

#include "Core/Container/vector.h"

#include "Game/Framework/Runtime/Base/GameData/CountTierUtil.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestCountTierUtil )

using namespace sw;

namespace
{
    /** @brief 효과 칸이 수 하나인 단계입니다. */
    struct TestTier : public CountTierDef
    {
        int32 _value{ 0 };
    };

    vector<TestTier> makeTiers( std::initializer_list<int32> counts )
    {
        vector<TestTier> tiers;
        for ( const int32 count : counts )
        {
            TestTier tier;
            tier._count = count;
            tier._value = count * 10;
            tiers.push_back( tier );
        }
        return tiers;
    }

    /** @brief @p count 개를 모았을 때 걸린 단계의 값 합입니다. */
    int32 sumReached( const vector<TestTier>& tiers, int32 count )
    {
        int32 sum = 0;
        CountTierUtil::forEachReached( tiers, count, [&sum]( const TestTier& tier )
        { sum += tier._value; } );
        return sum;
    }

    /** @brief `forEachProblem` 이 알린 단계의 개수 목록입니다(알린 순서). */
    vector<int32> collectProblems( const vector<TestTier>& tiers, int32 maxCount )
    {
        vector<int32> counts;
        CountTierUtil::forEachProblem( tiers, maxCount, [&counts]( const TestTier& tier, const utf8* pReason )
        {
            SW_EXPECT_TRUE( pReason != nullptr && pReason[0] != '\0' );
            counts.push_back( tier._count );
        } );
        return counts;
    }
} // namespace

/** @brief [CountTierUtil] 채운 단계는 모두 걸린다(가장 높은 하나만이 아니다). 못 채운 단계는 걸리지 않는다 */
SW_TEST_CASE( CountTierUtilTest, EveryReachedTierApplies )
{
    const vector<TestTier> tiers = makeTiers( { 2, 4 } );
    SW_EXPECT_EQUAL( 0, sumReached( tiers, 1 ) );
    SW_EXPECT_EQUAL( 20, sumReached( tiers, 2 ) );
    SW_EXPECT_EQUAL( 20, sumReached( tiers, 3 ) );
    SW_EXPECT_EQUAL( 60, sumReached( tiers, 4 ) );
    SW_EXPECT_EQUAL( 60, sumReached( tiers, 9 ) );
    SW_EXPECT_EQUAL( 0, sumReached( vector<TestTier>{}, 9 ) );
}

/** @brief [CountTierUtil] 다 모아도 못 채우는 개수와 두 번 적은 개수만 알린다 */
SW_TEST_CASE( CountTierUtilTest, UnreachableAndRepeatedTiersAreReported )
{
    SW_EXPECT_TRUE( collectProblems( makeTiers( { 2, 4 } ), 4 ).empty() );

    const vector<int32> unreachableList = collectProblems( makeTiers( { 2, 4, 5 } ), 3 );
    SW_REQUIRE_EQUAL( size_t( 2 ), unreachableList.size() );
    SW_EXPECT_EQUAL( 4, unreachableList[0] );
    SW_EXPECT_EQUAL( 5, unreachableList[1] );

    const vector<int32> repeatedList = collectProblems( makeTiers( { 2, 3, 2 } ), 3 );
    SW_REQUIRE_EQUAL( size_t( 1 ), repeatedList.size() );
    SW_EXPECT_EQUAL( 2, repeatedList[0] );

    // 한 단계가 두 까닭에 다 걸리면 두 번 알린다(까닭마다 한 줄).
    SW_EXPECT_EQUAL( size_t( 3 ), collectProblems( makeTiers( { 5, 5 } ), 1 ).size() );
}

SW_TEST_FILE_END()
