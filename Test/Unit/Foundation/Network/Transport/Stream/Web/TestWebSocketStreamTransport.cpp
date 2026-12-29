// WebSocketStreamTransport(웹) — 브라우저 이벤트 없이 정해지는 부분: 처리기 없는 초기화 · 리슨 거절, 열리기 전 보내기, 내릴 때 닫힘 알림 한 번.
// 열린 뒤의 왕복은 이 케이스가 볼 수 없다. 브라우저 이벤트는 메인 런타임 스레드가 이벤트 루프로 돌아간 뒤에만 오는데 테스트 케이스는 그 스레드를 놓지 않고, 상대 서버도 브라우저 밖에 있어야 한다.
#include "pch.h"

#include "Foundation/Network/Transport/Stream/IStreamTransport.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/Transport/Stream/StreamTransportPair.h"

SW_TEST_FILE_BEGIN( TestWebSocketStreamTransport )

using namespace sw;

/** @brief [WebSocketStreamTransportTest] 처리기가 없으면 초기화가 지고, 브라우저는 접속을 받지 못하므로 리슨은 까닭을 적고 진다 */
SW_TEST_CASE( WebSocketStreamTransportTest, RefusesMissingHandlerAndListen )
{
    SW_EXPECT_LOG( "WebSocketStreamTransport.ListenUnsupported" );
    test::StreamTestRecorder           recorder; // 전송보다 먼저 선언한다(전송이 죽으며 닫힘을 알린다)
    const unique_ptr<IStreamTransport> transport = StreamTransportFactory::createPlatformTransport();
    SW_REQUIRE_TRUE( transport != nullptr );
    SW_EXPECT_FALSE( transport->initialize( nullptr, StreamTransportDesc{} ) );
    SW_REQUIRE_TRUE( transport->initialize( &recorder, StreamTransportDesc{} ) );
    SW_EXPECT_FALSE( transport->listen( NetAddress::makeLoopback( 0 ) ) );
    SW_EXPECT_EQUAL( 0, static_cast<int32>( transport->getListenPort() ) );
}

/** @brief [WebSocketStreamTransportTest] 열리기 전 보내기는 Closed 이고, 내리면 연결마다 닫힘(Shutdown)을 한 번만 알린다 */
SW_TEST_CASE( WebSocketStreamTransportTest, ShutdownClosesAPendingConnectionOnce )
{
    test::StreamTestRecorder           recorder;
    const unique_ptr<IStreamTransport> transport = StreamTransportFactory::createPlatformTransport();
    SW_REQUIRE_TRUE( transport != nullptr );
    SW_REQUIRE_TRUE( transport->initialize( &recorder, StreamTransportDesc{} ) );
    const NetAddress             remote = NetAddress::makeLoopback( 45123 ); // 듣는 이가 없어도 된다. 브라우저가 막는 낮은 포트는 소켓 만들기부터 진다
    const StreamConnectionHandle handle = transport->connect( remote );
    SW_REQUIRE_TRUE( handle.isValid() );
    SW_EXPECT_TRUE( transport->getRemoteAddress( handle ) == remote );
    const uint8 arrByte[] = { 1, 2, 3 };
    SW_EXPECT_TRUE( transport->send( handle, arrByte, 3 ) == StreamSendResult::Closed );

    transport->shutdown();
    transport->shutdown();
    SW_REQUIRE_EQUAL( 1, recorder.getClosedCount() );
    SW_EXPECT_TRUE( recorder.getClosedReason( 0 ) == StreamCloseReason::Shutdown );
    SW_EXPECT_EQUAL( 0, recorder.getOpenedCount() );
    SW_EXPECT_TRUE( transport->send( handle, arrByte, 3 ) == StreamSendResult::Closed ); // 옛 핸들
}

SW_TEST_FILE_END()
