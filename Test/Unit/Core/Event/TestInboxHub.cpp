#include "pch.h"

#include "Core/Event/InboxHub.h"

#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @brief 안을 보는 테스트 창구입니다(`friend`). */
    struct InboxHubTestAccess
    {
        /** @brief 상한에서 버린 메시지 수입니다. */
        template <typename TMessage>
        static uint64 getDroppedMessageCount( const InboxHub<TMessage>& hub )
        {
            return hub._droppedMessageCount.get();
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestInboxHub )

using namespace sw;

/**
 * @brief [InboxHubTest] 구독한 받은편지함에만 넣고 받은 수 · 꺼낸 수를 돌려주며, 구독을 풀거나 받은편지함 구독이 사라지면 더 받지 않는다
 */
SW_TEST_CASE( InboxHubTest, DeliversToSubscribersAndStopsAfterRelease )
{
    InboxHub<unique_ptr<int32>> hub; // 이동만 되는 메시지도 받는다
    uint64                      firstID      = 0;
    uint64                      secondID     = 0;
    Subscription                first        = hub.registerInbox( firstID );
    Subscription                second       = hub.registerInbox( secondID );
    const auto                  makeMessage  = []()
    { return make_unique<int32>( 7 ); };
    hub.subscribe( firstID, "a" );
    hub.subscribe( firstID, "a" ); // 같은 주제를 두 번 구독해도 한 번 받는다
    hub.subscribe( secondID, "b" );

    SW_EXPECT_EQUAL( 1, hub.deliver( "a", makeMessage ) );
    SW_EXPECT_EQUAL( 0, hub.deliver( "c", makeMessage ) );
    vector<unique_ptr<int32>> listMessage;
    SW_EXPECT_EQUAL( 1, hub.takeMessages( firstID, listMessage ) );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), listMessage.size() );
    SW_EXPECT_EQUAL( 7, *listMessage[0] );
    SW_EXPECT_EQUAL( 0, hub.takeMessages( secondID, listMessage ) );

    hub.unsubscribe( firstID, "a" );
    SW_EXPECT_EQUAL( 0, hub.deliver( "a", makeMessage ) );

    hub.subscribe( secondID, "a" );
    second.reset(); // 받은편지함이 지워진다
    SW_EXPECT_EQUAL( 0, hub.deliver( "a", makeMessage ) );
    SW_EXPECT_EQUAL( 0, hub.takeMessages( secondID, listMessage ) );
    hub.subscribe( secondID, "a" ); // 지운 받은편지함 구독은 무시한다
    SW_EXPECT_EQUAL( 0, hub.deliver( "a", makeMessage ) );
}

/**
 * @brief [InboxHubTest] 한 주제의 메시지는 그 주제를 구독한 받은편지함에 구독한 차례로 하나씩 만들어 넣고, 다른 주제의 받은편지함은 건드리지 않는다
 * @details 전달은 주제 → 받은편지함 색인으로 찾는다(감사 I — 받은편지함 전부의 주제 목록을 훑었다). 구독을 풀거나 받은편지함이 사라지면 색인에서도 빠진다.
 */
SW_TEST_CASE( InboxHubTest, DeliversInSubscriptionOrderThroughTheTopicIndex )
{
    InboxHub<int32> hub;
    uint64          firstID  = 0;
    uint64          secondID = 0;
    uint64          thirdID  = 0;
    Subscription    first    = hub.registerInbox( firstID );
    Subscription    second   = hub.registerInbox( secondID );
    Subscription    third    = hub.registerInbox( thirdID );
    hub.subscribe( secondID, "t" );
    hub.subscribe( firstID, "t" );
    hub.subscribe( thirdID, "other" );

    int32      nextValue   = 0;
    const auto makeMessage = [&nextValue]()
    { return nextValue++; };
    SW_EXPECT_EQUAL( 2, hub.deliver( "t", makeMessage ) );
    SW_EXPECT_EQUAL( 2, nextValue ); // 받는 쪽마다 한 번만 만든다

    vector<int32> listMessage;
    SW_EXPECT_EQUAL( 1, hub.takeMessages( secondID, listMessage ) );
    SW_EXPECT_EQUAL( 1, hub.takeMessages( firstID, listMessage ) );
    SW_EXPECT_EQUAL( 0, hub.takeMessages( thirdID, listMessage ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listMessage.size() );
    SW_EXPECT_EQUAL( 0, listMessage[0] ); // 먼저 구독한 둘째가 먼저 받는다
    SW_EXPECT_EQUAL( 1, listMessage[1] );

    // 가운데 구독자를 빼도 남은 구독자는 그대로 받고, 받은편지함이 사라지면 그 주제 전부에서 빠진다
    hub.subscribe( thirdID, "t" );
    hub.unsubscribe( firstID, "t" );
    second.reset();
    SW_EXPECT_EQUAL( 1, hub.deliver( "t", makeMessage ) );
    listMessage.clear();
    SW_EXPECT_EQUAL( 1, hub.takeMessages( thirdID, listMessage ) );
    SW_EXPECT_EQUAL( 0, hub.takeMessages( firstID, listMessage ) );
    third.reset();
    SW_EXPECT_EQUAL( 0, hub.deliver( "t", makeMessage ) );
    SW_EXPECT_EQUAL( 0, hub.deliver( "other", makeMessage ) );
}

/**
 * @brief [InboxHubTest] 꺼내지 않는 받은편지함은 상한에서 오래된 절반을 버리고 최근 것을 남긴다(감사 J — 상한이 없어 계속 자랐다). 버린 수는 개발 구성에서 센다
 */
SW_TEST_CASE( InboxHubTest, UndrainedInboxKeepsTheLatestAndCountsTheDropped )
{
    constexpr int32 kMaxPending = static_cast<int32>( EventBuffer<int32>::kNotificationMaxPending );
    InboxHub<int32> hub;
    uint64          inboxID = 0;
    Subscription    inbox   = hub.registerInbox( inboxID );
    hub.subscribe( inboxID, "t" );

    int32      nextValue   = 0;
    const auto makeMessage = [&nextValue]()
    { return nextValue++; };
    for ( int32 index = 0; index < kMaxPending; ++index )
    {
        (void)hub.deliver( "t", makeMessage );
    }
    SW_EXPECT_EQUAL( uint64{ 0 }, InboxHubTestAccess::getDroppedMessageCount( hub ) ); // 상한까지는 버리지 않는다

    SW_EXPECT_EQUAL( 1, hub.deliver( "t", makeMessage ) ); // 상한을 넘는 하나가 오래된 절반을 민다
    const int32 droppedCount = kMaxPending - kMaxPending / 2;
    SW_EXPECT_EQUAL( static_cast<uint64>( droppedCount ), InboxHubTestAccess::getDroppedMessageCount( hub ) );

    vector<int32> listMessage;
    SW_EXPECT_EQUAL( kMaxPending + 1 - droppedCount, hub.takeMessages( inboxID, listMessage ) );
    SW_REQUIRE_TRUE( listMessage.empty() == false );
    SW_EXPECT_EQUAL( droppedCount, listMessage.front() ); // 남은 것 가운데 가장 오래된 것
    SW_EXPECT_EQUAL( kMaxPending, listMessage.back() );   // 방금 넣은 것
}

SW_TEST_FILE_END()
