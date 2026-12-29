#include "pch.h"

#include "Foundation/Network/Connection/NetFlowLog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/RandomMix.h"

#if !defined( SW_SHIPPING )

    #include "Core/Algorithm/CompareUtil.h"
    #include "Core/Container/RingBuffer.h"
    #include "Core/Diagnostics/ProfilerTimeline.h"
    #include "Core/Time/MonotonicClock.h"

namespace sw
{
    namespace
    {
        /**
         * @brief 프로세스에 하나인 흐름 링입니다. 연결(`NetConnection`)이 보낼 때마다 잠금 없이 기록하는 핫 경로라 서비스 범위를 찾지 않는다(Core 의 아래 층이기도 하다).
         * @details 원자 변수뿐이라 상수 초기화되므로 지연 생성하는 접근자를 두지 않고 이 변수 하나가 소유한다. 기록 중인 타임라인이 없으면(`ProfilerTimeline::isAnyTimelineRecording`) 쓰지 않는다.
         *          Dev 모듈로 옮기지 않는다: 연결이 보내기 · 받기 핫 경로에서 부르고 Foundation 은 Dev 를 모른다. 프로파일 구간과 같은 부류라 배포는 빌드 스위치로 뺀다(언리얼 Net Trace 도 런타임 모듈에 둔다).
         */
        RingBuffer<NetFlowEvent, NetFlowLog::kCapacity, RingThreading::SeqlockMultipleWriters> s_ring;
    } // namespace

    uint64 NetFlowLog::makeFlowID( uint64 connectionToken, NetPeerRole sender, NetChannelType channel, uint64 wireIndex )
    {
        constexpr uint64 kIndexBits      = 24;
        constexpr uint64 kChannelBits    = 2;
        constexpr uint64 kConnectionBits = 27;
        static_assert( kIndexBits + kChannelBits + kConnectionBits == 53, "the flow id must fit a double's mantissa" );
        static_assert( static_cast<uint64>( NetChannelType::Count ) <= ( 1ull << kChannelBits ), "the channel field must hold every channel" );
        // 방향은 토큰에 황금비를 섞어 가른다 — 같은 연결의 두 방향이 같은 번호를 쓴다.
        const uint64 direction  = sender == NetPeerRole::Server ? RandomMix::kGoldenRatio64 : 0ull;
        const uint64 connection = RandomMix::mix64( connectionToken ^ direction ) & ( ( 1ull << kConnectionBits ) - 1ull );
        const uint64 channelBit = static_cast<uint64>( channel ) & ( ( 1ull << kChannelBits ) - 1ull );
        return ( connection << ( kIndexBits + kChannelBits ) ) | ( channelBit << kIndexBits ) | ( wireIndex & ( ( 1ull << kIndexBits ) - 1ull ) );
    }

    void NetFlowLog::record( uint64 id, uint8 type, NetFlowDirection direction )
    {
        if ( ProfilerTimeline::isAnyTimelineRecording() == false )
            return;
        NetFlowEvent flow;
        flow._nanos     = static_cast<uint64>( MonotonicClock::now().count() );
        flow._id        = id;
        flow._type      = type;
        flow._direction = direction;
        s_ring.push( flow );
    }

    void NetFlowLog::collect( uint64 beginNanos, uint64 endNanos, vector<NetFlowEvent>& outListFlow )
    {
        outListFlow.clear();
        s_ring.forEach( [&]( const NetFlowEvent& flow )
        {
            if ( beginNanos <= flow._nanos && flow._nanos <= endNanos )
                outListFlow.push_back( flow );
        } );
        VectorUtil::sort<SortStability::Stable>( outListFlow, Ascending<&NetFlowEvent::_nanos>{} );
    }
} // namespace sw

#endif // !SW_SHIPPING
