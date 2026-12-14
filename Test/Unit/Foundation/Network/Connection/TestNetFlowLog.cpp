#include "pch.h"

#include "Core/Diagnostics/ProfilerTimeline.h"
#include "Core/Time/MonotonicClock.h"

#include "Foundation/Network/Connection/NetConnection.h"
#include "Framework/TestCaseRegistration.h"

// NetFlowLog — 흐름 id 계산과, 기록 중인 타임라인이 있을 때만 남는 흐름 링.

#if !defined( SW_SHIPPING )

SW_TEST_FILE_BEGIN( TestNetFlowLog )

/**
 * @brief [NetFlowLogTest] 흐름 id 는 연결 · 방향 · 순서 번호마다 다르고, 같은 셋이면 같다(양쪽이 따로 계산한다). 53 비트 안이다
 */
SW_TEST_CASE( NetFlowLogTest, FlowIDMatchesOnBothEndsAndSeparatesDirections )
{
    constexpr uint64 kToken = 0x1234567890ABCDEFull;
    const uint64     sent   = sw::NetFlowLog::makeFlowID( kToken, sw::NetPeerRole::Client, sw::NetChannelKind::ReliableOrdered, 7 );
    SW_EXPECT_EQUAL( sent, sw::NetFlowLog::makeFlowID( kToken, sw::NetPeerRole::Client, sw::NetChannelKind::ReliableOrdered, 7 ) );
    SW_EXPECT_TRUE( sent != sw::NetFlowLog::makeFlowID( kToken, sw::NetPeerRole::Server, sw::NetChannelKind::ReliableOrdered, 7 ) );     // 반대 방향의 7 번째
    SW_EXPECT_TRUE( sent != sw::NetFlowLog::makeFlowID( kToken, sw::NetPeerRole::Client, sw::NetChannelKind::ReliableOrdered, 8 ) );     // 다음 메시지
    SW_EXPECT_TRUE( sent != sw::NetFlowLog::makeFlowID( kToken ^ 1, sw::NetPeerRole::Client, sw::NetChannelKind::ReliableOrdered, 7 ) ); // 다른 연결
    SW_EXPECT_TRUE( sent != sw::NetFlowLog::makeFlowID( kToken, sw::NetPeerRole::Client, sw::NetChannelKind::Unreliable, 7 ) );          // 다른 채널의 같은 번호
    SW_EXPECT_EQUAL( 0ull, sent >> 53 );
}

/**
 * @brief [NetFlowLogTest] 흐름 사건은 기록 중인 타임라인이 있을 때만 남고, 구간 안의 것만 시각 순으로 모인다
 */
SW_TEST_CASE( NetFlowLogTest, FlowsAreKeptOnlyWhileATimelineRecords )
{
    sw::vector<sw::NetFlowEvent> listFlow;
    {
        sw::ProfilerTimeline timeline; // 꺼진 채로 — 흐름도 남지 않는다
        sw::NetFlowLog::record( 0xAAAAull, 0x81, sw::NetFlowDirection::Send );
        sw::NetFlowLog::collect( 0, ~0ull, listFlow );
        for ( const sw::NetFlowEvent& flow : listFlow )
        {
            SW_EXPECT_TRUE( flow._id != 0xAAAAull );
        }
    }

    // 링은 프로세스에 하나라 앞 회차(`--test-repeat`)의 흐름도 남아 있다 — 이 회차가 쓴 구간만 모은다
    const uint64         beginNanos = static_cast<uint64>( sw::MonotonicClock::now().count() );
    sw::ProfilerTimeline timeline;
    timeline.setRecording( true );
    sw::NetFlowLog::record( 0xBBBBull, 0x81, sw::NetFlowDirection::Send );
    sw::NetFlowLog::record( 0xBBBBull, 0x81, sw::NetFlowDirection::Receive );
    timeline.setRecording( false );
    sw::NetFlowLog::record( 0xCCCCull, 0x82, sw::NetFlowDirection::Send ); // 꺼진 뒤 — 남지 않는다

    sw::NetFlowLog::collect( beginNanos, ~0ull, listFlow );
    uint32 sentCount     = 0;
    uint32 receivedCount = 0;
    for ( size_t index = 0; index < listFlow.size(); ++index )
    {
        const sw::NetFlowEvent& flow = listFlow[index];
        SW_EXPECT_TRUE( flow._id != 0xCCCCull );
        if ( index > 0 )
            SW_EXPECT_TRUE( listFlow[index - 1]._nanos <= flow._nanos );
        if ( flow._id != 0xBBBBull )
            continue;
        SW_EXPECT_EQUAL( static_cast<uint8>( 0x81 ), flow._kind );
        ++( flow._direction == sw::NetFlowDirection::Receive ? receivedCount : sentCount );
    }
    SW_EXPECT_EQUAL( 1u, sentCount );
    SW_EXPECT_EQUAL( 1u, receivedCount );

    // 구간 밖이면 빠진다.
    sw::NetFlowLog::collect( 0, 0, listFlow );
    SW_EXPECT_TRUE( listFlow.empty() );
}

SW_TEST_FILE_END()

#endif // !SW_SHIPPING
