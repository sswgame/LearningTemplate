#include "pch.h"

#include "Core/Event/MessageBroker.h"

#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @brief 안을 보는 테스트 창구입니다(`friend`). */
    struct MessageBrokerTestAccess
    {
        /** @brief 상한에서 버린 메시지 수입니다. */
        template <typename TMessage>
        static uint64 getDroppedMessageCount( const MessageBroker<TMessage>& broker )
        {
            return broker._droppedMessageCount.get();
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestMessageBroker )

using namespace sw;

/**
 * @brief [MessageBrokerTest] 구독한 쪽에만 넣고 받은 수 · 꺼낸 수를 돌려주며, 구독을 풀거나 구독자 등록이 사라지면 더 받지 않는다
 */
SW_TEST_CASE( MessageBrokerTest, DeliversToSubscribersAndStopsAfterRelease )
{
    MessageBroker<unique_ptr<int32>> broker; // 이동만 되는 메시지도 받는다
    uint64                      firstID      = 0;
    uint64                      secondID     = 0;
    Subscription                first        = broker.registerSubscriber( firstID );
    Subscription                second       = broker.registerSubscriber( secondID );
    const auto                  makeMessage  = []()
    { return make_unique<int32>( 7 ); };
    broker.subscribe( firstID, "a" );
    broker.subscribe( firstID, "a" ); // 같은 주제를 두 번 구독해도 한 번 받는다
    broker.subscribe( secondID, "b" );

    SW_EXPECT_EQUAL( 1, broker.deliver( "a", makeMessage ) );
    SW_EXPECT_EQUAL( 0, broker.deliver( "c", makeMessage ) );
    vector<unique_ptr<int32>> messages;
    SW_EXPECT_EQUAL( 1, broker.takeMessages( firstID, messages ) );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), messages.size() );
    SW_EXPECT_EQUAL( 7, *messages[0] );
    SW_EXPECT_EQUAL( 0, broker.takeMessages( secondID, messages ) );

    broker.unsubscribe( firstID, "a" );
    SW_EXPECT_EQUAL( 0, broker.deliver( "a", makeMessage ) );

    broker.subscribe( secondID, "a" );
    second.reset(); // 구독자가 지워진다
    SW_EXPECT_EQUAL( 0, broker.deliver( "a", makeMessage ) );
    SW_EXPECT_EQUAL( 0, broker.takeMessages( secondID, messages ) );
    broker.subscribe( secondID, "a" ); // 지운 구독자의 구독은 무시한다
    SW_EXPECT_EQUAL( 0, broker.deliver( "a", makeMessage ) );
}

/**
 * @brief [MessageBrokerTest] 한 주제의 메시지는 그 주제를 구독한 쪽에 구독한 차례로 하나씩 만들어 넣고, 다른 주제의 구독자는 건드리지 않는다
 * @details 전달은 주제 → 구독자 색인으로 찾는다(감사 I — 구독자 전부의 주제 목록을 훑었다). 구독을 풀거나 구독자가 사라지면 색인에서도 빠진다.
 */
SW_TEST_CASE( MessageBrokerTest, DeliversInSubscriptionOrderThroughTheTopicIndex )
{
    MessageBroker<int32> broker;
    uint64          firstID  = 0;
    uint64          secondID = 0;
    uint64          thirdID  = 0;
    Subscription    first    = broker.registerSubscriber( firstID );
    Subscription    second   = broker.registerSubscriber( secondID );
    Subscription    third    = broker.registerSubscriber( thirdID );
    broker.subscribe( secondID, "t" );
    broker.subscribe( firstID, "t" );
    broker.subscribe( thirdID, "other" );

    int32      nextValue   = 0;
    const auto makeMessage = [&nextValue]()
    { return nextValue++; };
    SW_EXPECT_EQUAL( 2, broker.deliver( "t", makeMessage ) );
    SW_EXPECT_EQUAL( 2, nextValue ); // 받는 쪽마다 한 번만 만든다

    vector<int32> messages;
    SW_EXPECT_EQUAL( 1, broker.takeMessages( secondID, messages ) );
    SW_EXPECT_EQUAL( 1, broker.takeMessages( firstID, messages ) );
    SW_EXPECT_EQUAL( 0, broker.takeMessages( thirdID, messages ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, messages.size() );
    SW_EXPECT_EQUAL( 0, messages[0] ); // 먼저 구독한 둘째가 먼저 받는다
    SW_EXPECT_EQUAL( 1, messages[1] );

    // 가운데 구독자를 빼도 남은 구독자는 그대로 받고, 구독자가 사라지면 그 주제 전부에서 빠진다
    broker.subscribe( thirdID, "t" );
    broker.unsubscribe( firstID, "t" );
    second.reset();
    SW_EXPECT_EQUAL( 1, broker.deliver( "t", makeMessage ) );
    messages.clear();
    SW_EXPECT_EQUAL( 1, broker.takeMessages( thirdID, messages ) );
    SW_EXPECT_EQUAL( 0, broker.takeMessages( firstID, messages ) );
    third.reset();
    SW_EXPECT_EQUAL( 0, broker.deliver( "t", makeMessage ) );
    SW_EXPECT_EQUAL( 0, broker.deliver( "other", makeMessage ) );
}

/**
 * @brief [MessageBrokerTest] 꺼내지 않는 구독자는 상한에서 오래된 절반을 버리고 최근 것을 남긴다(감사 J — 상한이 없어 계속 자랐다). 버린 수는 개발 구성에서 센다
 */
SW_TEST_CASE( MessageBrokerTest, UndrainedSubscriberKeepsTheLatestAndCountsTheDropped )
{
    constexpr int32 kMaxPending = static_cast<int32>( EventBuffer<int32>::kNotificationMaxPending );
    MessageBroker<int32> broker;
    uint64          subscriberID = 0;
    Subscription    subscriber   = broker.registerSubscriber( subscriberID );
    broker.subscribe( subscriberID, "t" );

    int32      nextValue   = 0;
    const auto makeMessage = [&nextValue]()
    { return nextValue++; };
    for ( int32 index = 0; index < kMaxPending; ++index )
    {
        (void)broker.deliver( "t", makeMessage );
    }
    SW_EXPECT_EQUAL( uint64{ 0 }, MessageBrokerTestAccess::getDroppedMessageCount( broker ) ); // 상한까지는 버리지 않는다

    SW_EXPECT_EQUAL( 1, broker.deliver( "t", makeMessage ) ); // 상한을 넘는 하나가 오래된 절반을 민다
    const int32 droppedCount = kMaxPending - kMaxPending / 2;
    SW_EXPECT_EQUAL( static_cast<uint64>( droppedCount ), MessageBrokerTestAccess::getDroppedMessageCount( broker ) );

    vector<int32> messages;
    SW_EXPECT_EQUAL( kMaxPending + 1 - droppedCount, broker.takeMessages( subscriberID, messages ) );
    SW_REQUIRE_TRUE( messages.empty() == false );
    SW_EXPECT_EQUAL( droppedCount, messages.front() ); // 남은 것 가운데 가장 오래된 것
    SW_EXPECT_EQUAL( kMaxPending, messages.back() );   // 방금 넣은 것
}

SW_TEST_FILE_END()
