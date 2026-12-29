#include "pch.h"

#include "Core/Time/MonotonicClock.h"

#include "Foundation/Network/Replication/NetPrioritizer.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestNetPrioritizer )

// 누적 우선도 — 늘 같은 순서, 보낸 것만 0 으로, 잃은 비신뢰 몫은 되돌린다.

using namespace sw;

namespace
{
    /** @struct NetPrioritizerTestAccess @brief `NetPrioritizer` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct NetPrioritizerTestAccess
    {
        static constexpr const utf8* kFindEntry = "findEntry";

        static constexpr const utf8* kListEntryField = "_listEntry";
        static constexpr const utf8* kListRankScratchField = "_listRankScratch";

        static void clear( NetPrioritizer& self )
        {
            test::ReflectedFieldRead::edit<vector<NetPrioritizer::Entry>>( self, kListEntryField ).clear();
            test::ReflectedFieldRead::edit<vector<NetPrioritizer::Entry>>( self, kListRankScratchField ).clear();
        }

        static float32 getAccumulated( const NetPrioritizer& self, uint32 netObjectID )
        {
            const NetPrioritizer::Entry* pEntry = test::ReflectedMethod<const NetPrioritizer::Entry*( uint32 )>::call( self, kFindEntry, netObjectID );
            return pEntry != nullptr ? pEntry->_accumulated : 0.0f;
        }
        static int32 getCount( const NetPrioritizer& self ) { return static_cast<int32>( test::ReflectedFieldRead::readReference<vector<NetPrioritizer::Entry>>( self, kListEntryField ).size() ); }
    };
} // namespace

/**
 * @brief [NetPrioritizerTest] 누적 우선도는 큰 것부터 · 같으면 id 순으로 늘 같은 순서이고, 보낸 것만 0 으로 돌아가 예산이 늘 차도 낮은 우선도가 차례를 얻는다
 */
SW_TEST_CASE( NetPrioritizerTest, PrioritizerOrderIsDeterministic )
{
    NetPrioritizer prioritizer;
    vector<uint32> listOrder;
    prioritizer.beginAccumulate();
    prioritizer.accumulate( 30, 2.0f, 0.5f );
    prioritizer.accumulate( 10, 1.0f, 1.0f );
    prioritizer.accumulate( 20, 4.0f, 1.0f );
    prioritizer.accumulate( 5, 1.0f, 1.0f );
    prioritizer.removeUntouched();
    prioritizer.collectOrder( listOrder );
    SW_REQUIRE_EQUAL( size_t{ 4 }, listOrder.size() );
    SW_EXPECT_EQUAL( 20u, listOrder[0] );
    SW_EXPECT_EQUAL( 5u, listOrder[1] ); // 1.0 셋 — id 순
    SW_EXPECT_EQUAL( 10u, listOrder[2] );
    SW_EXPECT_EQUAL( 30u, listOrder[3] );

    // 이번 틱에 쌓이지 않은 것(더는 관련 없음)은 잊는다.
    prioritizer.beginAccumulate();
    prioritizer.accumulate( 20, 4.0f, 1.0f );
    prioritizer.accumulate( 10, 1.0f, 1.0f );
    prioritizer.removeUntouched();
    SW_EXPECT_EQUAL( 2, NetPrioritizerTestAccess::getCount( prioritizer ) );
    SW_EXPECT_NEAR( 8.0f, NetPrioritizerTestAccess::getAccumulated( prioritizer, 20 ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.0f, NetPrioritizerTestAccess::getAccumulated( prioritizer, 5 ), 1.0e-6f );

    // 한 번에 둘만 보낼 수 있고 우선도 10 둘이 늘 있다 — 우선도 1 은 쌓여서 열 번째쯤 차례가 온다.
    NetPrioritizerTestAccess::clear( prioritizer );
    int32 firstLowRound = -1;
    for ( int32 round = 0; round < 30 && firstLowRound < 0; ++round )
    {
        prioritizer.beginAccumulate();
        prioritizer.accumulate( 1, 10.0f, 1.0f );
        prioritizer.accumulate( 2, 10.0f, 1.0f );
        prioritizer.accumulate( 3, 1.0f, 1.0f );
        prioritizer.removeUntouched();
        prioritizer.collectOrder( listOrder );
        for ( size_t index = 0; index < 2; ++index )
        {
            prioritizer.markSent( listOrder[index] );
            if ( listOrder[index] == 3 )
                firstLowRound = round;
        }
    }
    SW_EXPECT_TRUE( 8 <= firstLowRound && firstLowRound <= 12 );
    prioritizer.remove( 3 );
    SW_EXPECT_EQUAL( 2, NetPrioritizerTestAccess::getCount( prioritizer ) );
}

/**
 * @brief [NetPrioritizerTest] 비신뢰로 실은 몫은 확인을 기다린다 — 잃었다고 판정하면 0 으로 돌렸던 몫이 돌아와 다음 차례에 바로 앞서고, 받았으면 그대로 0 이다
 */
SW_TEST_CASE( NetPrioritizerTest, PrioritizerRestoresAnUnconfirmedSendThatWasLost )
{
    NetPrioritizer prioritizer;
    prioritizer.beginAccumulate();
    prioritizer.accumulate( 1, 3.0f, 1.0f );
    prioritizer.accumulate( 2, 5.0f, 1.0f );
    prioritizer.removeUntouched();
    prioritizer.markSentUnconfirmed( 1, 10 );
    prioritizer.markSentUnconfirmed( 2, 10 );
    uint32 sentTick = 0;
    SW_REQUIRE_TRUE( prioritizer.tryGetUnconfirmedSendTick( 1, sentTick ) );
    SW_EXPECT_EQUAL( 10u, sentTick );
    SW_EXPECT_NEAR( 0.0f, NetPrioritizerTestAccess::getAccumulated( prioritizer, 1 ), 1.0e-6f );

    // 확인 전에 또 실었다 — 몫은 더해지고 틱은 새 것.
    prioritizer.beginAccumulate();
    prioritizer.accumulate( 1, 3.0f, 1.0f );
    prioritizer.accumulate( 2, 5.0f, 1.0f );
    prioritizer.removeUntouched();
    prioritizer.markSentUnconfirmed( 1, 11 );
    SW_REQUIRE_TRUE( prioritizer.tryGetUnconfirmedSendTick( 1, sentTick ) );
    SW_EXPECT_EQUAL( 11u, sentTick );

    prioritizer.resolveSend( 1, false ); // 잃었다 — 3 + 3 이 돌아온다
    prioritizer.resolveSend( 2, true );  // 받았다 — 이번 틱에 쌓인 5 만
    SW_EXPECT_NEAR( 6.0f, NetPrioritizerTestAccess::getAccumulated( prioritizer, 1 ), 1.0e-6f );
    SW_EXPECT_NEAR( 5.0f, NetPrioritizerTestAccess::getAccumulated( prioritizer, 2 ), 1.0e-6f );
    SW_EXPECT_FALSE( prioritizer.tryGetUnconfirmedSendTick( 1, sentTick ) );
    prioritizer.resolveSend( 1, false ); // 기다리는 것이 없으면 아무것도 하지 않는다
    SW_EXPECT_NEAR( 6.0f, NetPrioritizerTestAccess::getAccumulated( prioritizer, 1 ), 1.0e-6f );

    // 받는 쪽이 이미 지금 상태 — 기억도 지운다.
    prioritizer.markSentUnconfirmed( 2, 12 );
    prioritizer.markSent( 2 );
    SW_EXPECT_FALSE( prioritizer.tryGetUnconfirmedSendTick( 2, sentTick ) );
}

/**
 * @brief [NetPrioritizerTest] NaN · 무한 우선도는 쌓지 않는다 — 누적 값이 NaN 이면 정렬 비교가 엄격 약순서를 깨고 그 오브젝트는 다시 0 으로 돌아오지 않았다
 */
SW_TEST_CASE( NetPrioritizerTest, NonFinitePriorityIsNotAccumulated )
{
    NetPrioritizer prioritizer;
    vector<uint32> listOrder;
    prioritizer.beginAccumulate();
    prioritizer.accumulate( 1, std::numeric_limits<float32>::quiet_NaN(), 1.0f );
    prioritizer.accumulate( 2, std::numeric_limits<float32>::infinity(), 1.0f );
    prioritizer.accumulate( 3, 2.0f, 1.0f );
    prioritizer.removeUntouched();
    SW_EXPECT_EQUAL( 3, NetPrioritizerTestAccess::getCount( prioritizer ) ); // 쌓지는 않아도 이번 틱에 관련 있는 것이다
    SW_EXPECT_EQUAL( 0.0f, NetPrioritizerTestAccess::getAccumulated( prioritizer, 1 ) );
    SW_EXPECT_EQUAL( 0.0f, NetPrioritizerTestAccess::getAccumulated( prioritizer, 2 ) );
    prioritizer.collectOrder( listOrder );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listOrder.size() );
    SW_EXPECT_EQUAL( 3u, listOrder[0] );
}

/**
 * @brief [NetPrioritizerBenchTest] 관련 오브젝트 N 개의 순서 매기기(`collectOrder` — 전체 정렬) 비용입니다(감사 072-17 의 후보: 예산이 앞 몇 개만 쓰면 부분 정렬로 줄일 수 있다). 값을 로그(`NetPrioritizerBenchTest.CollectOrderCost`)로 남긴다.
 * @details 재는 법: Release 에서 `App --test --test-run-disabled --test-filter=NetPrioritizerBenchTest.*` 5 번, 중앙값. 연결 × 틱마다 부르므로 오브젝트 수천에서 틱 예산의 몫을 보고 고칠지 정한다.
 */
SW_TEST_CASE( NetPrioritizerBenchTest, CollectOrderCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    static constexpr int32 kRoundCount = 100;
    for ( const uint32 objectCount : { 256u, 1024u, 4096u } )
    {
        NetPrioritizer prioritizer;
        vector<uint32> listOrder;
        uint64         checksum = 0;
        const Stopwatch orderWatch;
        for ( int32 round = 0; round < kRoundCount; ++round )
        {
            prioritizer.beginAccumulate();
            for ( uint32 id = 0; id < objectCount; ++id )
            {
                prioritizer.accumulate( id, static_cast<float32>( ( id * 7u + static_cast<uint32>( round ) ) % 97u ), 1.0f / 60.0f ); // 우선도를 고르게 흩는다
            }
            prioritizer.removeUntouched();
            prioritizer.collectOrder( listOrder );
            checksum += listOrder.empty() ? 0u : listOrder[0];
            prioritizer.markSent( listOrder[0] );
        }
        SW_LOG_INFO_ID( "NetPrioritizerBenchTest.CollectOrderCost", "NetPrioritizer: 오브젝트 %# 개, 틱마다 %# ns(accumulate + collectOrder, 검사합 %#)", objectCount,
                        orderWatch.getElapsed().toNanoseconds() / kRoundCount, checksum );
        SW_EXPECT_EQUAL( objectCount, static_cast<uint32>( listOrder.size() ) );
    }
}

SW_TEST_FILE_END()
