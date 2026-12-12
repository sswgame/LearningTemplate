// HTTPClientTest — 응답을 기다리는 `waitForProgress` 는 쌓인 응답에 바로 돌아오고, 가장 가까운 요청 시한을 넘겨 잠들지 않는다.
// 시계는 가짜(`ManualClock`)이고 전송은 루프백 망이다. 깨우지 못하는 결함이면 긴 대기가 케이스 시한에 걸린다.
#include "pch.h"

#include "Core/String/StringBuilder.h"
#include "Core/Time/IClock.h"

#include "Engine/Network/HTTPServer.h"

#include "Game/Framework/Runtime/Online/HTTP/HTTPClient.h"

#include "Foundation/Network/Transport/StreamTransportDesc.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/LoopbackStreamNetwork.h"

using namespace sw;

namespace
{
    constexpr Duration kLongWait = Duration::fromSeconds( 3600 ); ///< 사건이나 시한이 깨우지 않으면 케이스 시한에 걸리는 길이

    /** @brief 서버 처리기입니다. 케이스가 서버의 `update` 를 돌리지 않으므로 불리지 않고, 요청은 끝나지 않은 채 남는다. */
    void answerOk( const HTTPServerRequest&, HTTPServerResponse& outResponse )
    {
        outResponse._statusCode = HTTPConstant::kStatusOk;
    }
} // namespace

/** @brief [HTTPClientTest] 쌓인 응답이 있으면 바로 돌아오고, 시한이 지난 요청은 1 ms 안에 깨어 `update` 가 전송 실패로 끝낸다 */
SW_TEST_CASE( HTTPClientTest, WaitForProgressWakesOnResponseAndDeadline )
{
    LoopbackStreamNetwork network{ 7u };
    ManualClock           clock{ MonotonicMilliseconds{ 0 } };
    HTTPServer            server{ clock };
    HTTPClient            client{ clock };
    StreamTransportDesc   transportSettings;
    transportSettings._ioThreadCount = 0;
    HTTPServerDesc serverSettings;
    serverSettings._requestTimeoutMs = Duration::fromSeconds( 60 );
    SW_REQUIRE_TRUE( server.initialize( network.createTransport(), transportSettings, serverSettings, SW_DELEGATE_FUNCTION( HTTPRequestFunction, &answerOk ) ) );
    SW_REQUIRE_TRUE( client.initialize( network.createTransport(), transportSettings, HTTPClientDesc{} ) );

    vector<HTTPClientResponse> listResponse;
    (void)client.submitRequest( HTTPClientRequest{} ); // 주소가 없어 바로 실패가 쌓인다
    client.waitForProgress( kLongWait );
    SW_EXPECT_EQUAL( 1, client.pollResponses( listResponse ) );

    HTTPClientRequest                       request;
    StringBuilder<constant::buffer::kMax64> url;
    url.appendFormat( "http://127.0.0.1:%#/never", static_cast<int32>( server.getListenPort() ) );
    request._url     = SecureURL::parseFromConfig( url.view() ).value();
    request._timeout = Duration::fromMilliseconds( 5 );
    (void)client.submitRequest( request );
    clock.advance( Duration::fromMilliseconds( 10 ) );
    client.waitForProgress( kLongWait );
    client.update();
    listResponse.clear();
    SW_REQUIRE_EQUAL( 1, client.pollResponses( listResponse ) );
    SW_EXPECT_TRUE( listResponse[0].getKind() == HTTPResponseKind::TransportFailed );

    client.shutdown();
    server.shutdown();
}

/** @brief [HTTPClientTest] 이름 해석을 기다리는 요청도 동시 상한에 든다. 상한 1 에서 이름 호스트 요청 둘을 맡기면 둘째는 바로 전송 실패다 */
SW_TEST_CASE( HTTPClientTest, ConcurrencyLimitCountsResolvingRequests )
{
    LoopbackStreamNetwork network{ 7u };
    ManualClock           clock{ MonotonicMilliseconds{ 0 } };
    HTTPClient            client{ clock };
    StreamTransportDesc   transportSettings;
    transportSettings._ioThreadCount = 0;
    HTTPClientDesc settings;
    settings._maxConcurrentRequests = 1;
    SW_REQUIRE_TRUE( client.initialize( network.createTransport(), transportSettings, settings ) );

    // `localhost` 는 숫자 주소가 아니라 해석 줄에 선다. `update` 를 부르지 않으므로 해석이 끝나도 줄에 남는다.
    HTTPClientRequest request;
    request._url = SecureURL::parseFromConfig( "http://localhost:9/a" ).value();
    (void)client.submitRequest( request );
    (void)client.submitRequest( request );

    vector<HTTPClientResponse> listResponse;
    SW_REQUIRE_EQUAL( 1, client.pollResponses( listResponse ) );
    SW_EXPECT_TRUE( listResponse[0].getKind() == HTTPResponseKind::TransportFailed );
    SW_EXPECT_EQUAL( 1, client.getPendingCount() );

    client.shutdown();
}
