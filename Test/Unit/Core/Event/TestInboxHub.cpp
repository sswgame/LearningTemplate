#include "pch.h"

#include "Core/Event/InboxHub.h"

#include "Framework/TestCaseRegistration.h"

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

SW_TEST_FILE_END()
