/**
 * @file TestMessageBrokerBench.cpp
 * @brief 구독자에게 배달(`MessageBroker::deliver`)과 이벤트 전달자의 발행(`EventDispatcherSubsystem`) 비용입니다. 시간 문턱은 두지 않고 값을 로그(`MessageBrokerBenchTest.*`)로 남긴다.
 * @details 재는 법: Release `App --test --test-run-disabled --test-filter=MessageBrokerBenchTest.*` 5 번, 줄마다 중앙값.
 *          배달 하나는 그 주제를 구독한 쪽만 만져야 한다. 구독자마다 주제 하나를 고르게 나눠 구독하므로, 주제가 32 개면 배달 하나의 받는 쪽은 1/32 이다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Event/EventDispatcherSubsystem.h"
#include "Core/Event/MessageBroker.h"
#include "Core/Log/Logger.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/MonotonicClock.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestMessageBrokerBench )
using namespace sw;

namespace
{
    /** @brief 채널 발행 비용을 재는 값 하나짜리 이벤트입니다. */
    struct ChannelBenchEvent final : EventBase
    {
        uint32 _value{ 0 };

        SW_DECLARE_GAMEPLAY_EVENT( ChannelBenchEvent );
    };

    struct MessageBrokerBenchInternal
    {
        static constexpr uint32 kArrSubscriberCount[]   = { 10, 1000 };
        static constexpr uint32 kArrTopicCount[]   = { 1, 32 };
        static constexpr uint32 kDeliverRoundCount = 200; ///< 주제마다 배달하는 수. 상한(버리는 자리)에 닿지 않게 라운드마다 꺼낸다
        static constexpr uint32 kArrChannelCount[] = { 1, 32, 1000 };
        static constexpr uint32 kPublishCount      = 200000;

        static vector<string> makeNames( const utf8* pPrefix, uint32 count )
        {
            vector<string> listName;
            for ( uint32 index = 0; index < count; ++index )
            {
                StringBuilder<constant::buffer::kMax64> name;
                name.appendFormat( "%#%#", pPrefix, index );
                listName.push_back( string{ name.view() } );
            }
            return listName;
        }
    };
} // namespace

/**
 * @brief [MessageBrokerBenchTest] 구독자 10 · 1000 개와 주제 1 · 32 개에서 배달 하나와 받는 쪽 하나 몫, 꺼내기 하나의 비용(ns)을 잽니다.
 */
SW_TEST_CASE( MessageBrokerBenchTest, DeliverCost, ._tags = "bench", ._disabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = MessageBrokerBenchInternal;
    for ( const uint32 subscriberCount : Internal::kArrSubscriberCount )
    {
        for ( const uint32 topicCount : Internal::kArrTopicCount )
        {
            const vector<string> listTopic = Internal::makeNames( "topic.", topicCount );
            MessageBroker<uint32>     broker;
            vector<uint64>       listSubscriberID;
            vector<Subscription> listSubscription;
            for ( uint32 index = 0; index < subscriberCount; ++index )
            {
                uint64 subscriberID = 0;
                listSubscription.push_back( broker.registerSubscriber( subscriberID ) );
                listSubscriberID.push_back( subscriberID );
                broker.subscribe( subscriberID, listTopic[index % topicCount] );
            }

            const auto     makeMessage   = []() { return 1u; };
            uint64         receiverCount = 0;
            uint64         takenCount    = 0;
            int64          deliverNanos  = 0;
            int64          takeNanos     = 0;
            vector<uint32> listMessage;
            for ( uint32 round = 0; round < Internal::kDeliverRoundCount; ++round )
            {
                const Stopwatch deliverWatch;
                for ( const string& topic : listTopic )
                {
                    receiverCount += static_cast<uint64>( broker.deliver( topic, makeMessage ) );
                }
                deliverNanos += deliverWatch.getElapsed().toNanoseconds();
                const Stopwatch takeWatch;
                for ( const uint64 subscriberID : listSubscriberID )
                {
                    listMessage.clear();
                    takenCount += static_cast<uint64>( broker.takeMessages( subscriberID, listMessage ) );
                }
                takeNanos += takeWatch.getElapsed().toNanoseconds();
            }
            const int64 deliverCount = static_cast<int64>( Internal::kDeliverRoundCount ) * static_cast<int64>( topicCount );
            SW_EXPECT_EQUAL( static_cast<uint64>( Internal::kDeliverRoundCount ) * subscriberCount, receiverCount );
            SW_EXPECT_EQUAL( receiverCount, takenCount );
            SW_LOG_INFO_ID( "MessageBrokerBenchTest.DeliverCost", "%# subscribers x %# topics: deliver %# ns (%# per receiver), take %# ns per subscriber", subscriberCount, topicCount, deliverNanos / deliverCount,
                            deliverNanos / static_cast<int64>( receiverCount ), takeNanos / static_cast<int64>( receiverCount ) );
        }
    }
}

/**
 * @brief [MessageBrokerBenchTest] 채널 1 · 32 · 1000 개에 구독자를 하나씩 두고, 바로 발행 · 큐를 거친 발행 · 구독자 없는 발행 하나의 비용(ns)을 잽니다.
 */
SW_TEST_CASE( MessageBrokerBenchTest, EventChannelCost, ._tags = "bench", ._disabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = MessageBrokerBenchInternal;
    for ( const uint32 channelCount : Internal::kArrChannelCount )
    {
        vector<hashed_string> listChannel;
        for ( const string& name : Internal::makeNames( "bench.channel.", channelCount ) )
        {
            listChannel.push_back( hashed_string{ name.c_str() } );
        }
        const hashed_string      silentChannel{ "bench.channel.silent" };
        EventDispatcherSubsystem dispatcher;
        uint64                   sum = 0;
        vector<Subscription>     listSubscription;
        for ( const hashed_string& channel : listChannel )
        {
            listSubscription.push_back( dispatcher.subscribe<ChannelBenchEvent>( channel, [&sum]( const ChannelBenchEvent& event ) { sum += event._value; } ) );
        }
        ChannelBenchEvent event;
        event._value = 1;

        const Stopwatch publishWatch;
        for ( uint32 index = 0; index < Internal::kPublishCount; ++index )
        {
            dispatcher.publish( listChannel[index % channelCount], event );
        }
        const int64 publishNanos = publishWatch.getElapsed().toNanoseconds() / static_cast<int64>( Internal::kPublishCount );

        const Stopwatch silentWatch;
        for ( uint32 index = 0; index < Internal::kPublishCount; ++index )
        {
            dispatcher.publish( silentChannel, event );
        }
        const int64 silentNanos = silentWatch.getElapsed().toNanoseconds() / static_cast<int64>( Internal::kPublishCount );

        // 한 프레임에 1000 개씩 넣고 비운다.
        static constexpr uint32 kEventsPerFrame = 1000;
        const Stopwatch         queueWatch;
        for ( uint32 frameStart = 0; frameStart < Internal::kPublishCount; frameStart += kEventsPerFrame )
        {
            for ( uint32 index = 0; index < kEventsPerFrame; ++index )
            {
                dispatcher.push( listChannel[index % channelCount], event );
            }
            dispatcher.processEvents( ScopedMemoryTag{ MemoryTag::EngineMisc } );
        }
        const int64 queueNanos = queueWatch.getElapsed().toNanoseconds() / static_cast<int64>( Internal::kPublishCount );
        SW_LOG_INFO_ID( "MessageBrokerBenchTest.EventChannelCost", "%# channels: publish %# / publish without subscribers %# / push + process %# ns per event", channelCount, publishNanos, silentNanos,
                        queueNanos );
        SW_EXPECT_EQUAL( static_cast<uint64>( Internal::kPublishCount ) * 2u, sum );
    }
}

SW_TEST_FILE_END()
