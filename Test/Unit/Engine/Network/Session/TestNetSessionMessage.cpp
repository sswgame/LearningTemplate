// NetSessionMessageTest — 엔진 세션이 쓰는 메시지 본문의 왕복 · 잘림 · 상한(nogpu).
#include "pch.h"

#include "Engine/Network/Session/NetSessionSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"

SW_TEST_FILE_BEGIN( TestNetSessionMessage )

using namespace sw;

/** @brief [NetSessionMessageTest] 다섯 본문은 왕복하고 잘리거나 남으면 거절된다. 부하 메시지는 채움 상한에서도 조각나지 않고, 상한을 넘으면 쓰지 않는다 */
SW_TEST_CASE( NetSessionMessageTest, BodiesAreStrict )
{
    SW_EXPECT_LOG( "Net.MessageBodyOutOfRange" );
    test::NetBodyTestUtil::expectStrict<NetSessionMessage::Table::MessageOf<NetSessionServerTickMessage>>( NetServerTickBody{ 0x1122334455667788ull } );
    test::NetBodyTestUtil::expectStrict<NetSessionMessage::Table::MessageOf<NetSessionShutdownNotificationMessage>>( NetShutdownNotification{ NetShutdownReason::Maintenance, 30u } );
    test::NetBodyTestUtil::expectStrict<NetSessionMessage::Table::MessageOf<NetSessionAssetDigestMessage>>( NetAssetDigestBody{ 1u, 2u, 3u } );
    NetLimitSettings limits;
    test::NetBodyTestUtil::expectStrict<NetSessionMessage::Table::MessageOf<NetSessionLimitMessage>>( limits );
    limits._maxObjectStateBytes = NetLimitSettings::kMaxObjectStateLimit + 1;
    test::NetBodyTestUtil::expectWriteRefused<NetSessionMessage::Table::MessageOf<NetSessionLimitMessage>>( limits );

    NetTrafficBody traffic;
    test::NetBodyTestUtil::expectStrict<NetSessionMessage::Table::MessageOf<NetSessionTrafficMessage>>( traffic );
    traffic._padding.resize( static_cast<size_t>( NetTrafficBody::kMaxPaddingBytes ) );
    test::NetBodyTestUtil::expectStrict<NetSessionMessage::Table::MessageOf<NetSessionTrafficMessage>>( traffic );
    NetMessageWriter writer;
    SW_EXPECT_TRUE( ( writer.writeMessage<NetSessionMessage::Table, NetSessionTrafficMessage>( traffic ) ) );
    SW_EXPECT_TRUE( writer.getByteCount() <= NetConnection::kMaxSingleMessageSize );
    traffic._padding.push_back( 0 );
    test::NetBodyTestUtil::expectWriteRefused<NetSessionMessage::Table::MessageOf<NetSessionTrafficMessage>>( traffic );
}

SW_TEST_FILE_END()
