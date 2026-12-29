#include "pch.h"

#include "Engine/Network/Server/ServerFrameHistory.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestServerFrameHistory )

// 서버 프레임 이력 — 용량 안에서는 순서대로, 넘치면 가장 오래된 것부터 덮고, 용량 0 은 아무것도 남기지 않으며, 덤프 본문에 머리와 칸이 든다.

using namespace sw;

namespace
{
    /** @struct ServerFrameHistoryTestAccess @brief `ServerFrameHistory` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ServerFrameHistoryTestAccess
    {
        static constexpr const utf8* kRingField = "_ring";
        static constexpr const utf8* kTryGetSample = "tryGetSample";

        static bool tryGetLatest( const ServerFrameHistory& self, ServerFrameHistory::Sample& outSample )
        {
            return test::ReflectedFieldRead::readReference<RingBuffer<ServerFrameHistory::Sample, kRingDynamicCapacity>>( self, kRingField ).empty() == false && test::ReflectedMethod<bool( uint32, ServerFrameHistory::Sample& )>::call( self, kTryGetSample, test::ReflectedFieldRead::readReference<RingBuffer<ServerFrameHistory::Sample, kRingDynamicCapacity>>( self, kRingField ).size() - 1, outSample );
        }
        static bool tryGetSample( const ServerFrameHistory& self, uint32 index, ServerFrameHistory::Sample& outSample ) { return test::ReflectedMethod<bool( uint32, ServerFrameHistory::Sample& )>::call( self, kTryGetSample, index, outSample ); }
    };

    ServerFrameHistory::Sample makeSample( uint64 tick, int64 bodyMicroseconds )
    {
        ServerFrameHistory::Sample sample;
        sample._tick             = tick;
        sample._bodyMicroseconds = bodyMicroseconds;
        sample._connectionCount  = 3;
        return sample;
    }
} // namespace

SW_TEST_CASE( ServerFrameHistoryTest, KeepsTheNewestSamplesInOrder )
{
    ServerFrameHistory history;
    history.initialize( 3 );
    SW_EXPECT_EQUAL( history.getCount(), 0u );
    history.record( makeSample( 1, 10 ) );
    history.record( makeSample( 2, 20 ) );
    SW_EXPECT_EQUAL( history.getCount(), 2u );
    history.record( makeSample( 3, 30 ) );
    history.record( makeSample( 4, 40 ) ); // 1 번 틱을 덮는다
    SW_REQUIRE_EQUAL( history.getCount(), 3u );
    ServerFrameHistory::Sample sample;
    SW_REQUIRE_TRUE( ServerFrameHistoryTestAccess::tryGetSample( history, 0, sample ) );
    SW_EXPECT_EQUAL( sample._tick, uint64( 2 ) );
    SW_REQUIRE_TRUE( ServerFrameHistoryTestAccess::tryGetSample( history, 2, sample ) );
    SW_EXPECT_EQUAL( sample._tick, uint64( 4 ) );
    SW_EXPECT_FALSE( ServerFrameHistoryTestAccess::tryGetSample( history, 3, sample ) );
    SW_REQUIRE_TRUE( ServerFrameHistoryTestAccess::tryGetLatest( history, sample ) );
    SW_EXPECT_EQUAL( sample._bodyMicroseconds, int64( 40 ) );
}

SW_TEST_CASE( ServerFrameHistoryTest, ZeroCapacityKeepsNothing )
{
    ServerFrameHistory history;
    history.initialize( 0 );
    history.record( makeSample( 1, 10 ) );
    SW_EXPECT_EQUAL( history.getCount(), 0u );
    ServerFrameHistory::Sample sample;
    SW_EXPECT_FALSE( ServerFrameHistoryTestAccess::tryGetLatest( history, sample ) );
}

SW_TEST_CASE( ServerFrameHistoryTest, ReportHasTheHeaderAndOneLinePerSample )
{
    ServerFrameHistory history;
    history.initialize( 4 );
    history.record( makeSample( 1, 100 ) );
    history.record( makeSample( 2, 900 ) );
    string text;
    history.writeReport( text, "slow_tick", "SESSION", "Net traffic stats connections=3" );
    SW_EXPECT_TRUE_MSG( text.find( "reason slow_tick\n" ) != string::npos, text.c_str() );
    SW_EXPECT_TRUE_MSG( text.find( "session SESSION\n" ) != string::npos, text.c_str() );
    SW_EXPECT_TRUE_MSG( text.find( "body_us avg 500 max 900 at tick 2\n" ) != string::npos, text.c_str() );
    SW_EXPECT_TRUE_MSG( text.find( "tick=1 body_us=100 connections=3 dropped=0\n" ) != string::npos, text.c_str() );
    SW_EXPECT_TRUE_MSG( text.find( "tick=2 body_us=900 connections=3 dropped=0\n" ) != string::npos, text.c_str() );
    SW_EXPECT_TRUE_MSG( text.find( "Net traffic stats connections=3\n" ) != string::npos, text.c_str() );
}

SW_TEST_FILE_END()
