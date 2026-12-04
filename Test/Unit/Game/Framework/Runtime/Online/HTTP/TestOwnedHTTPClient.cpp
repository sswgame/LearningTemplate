// OwnedClientTest — HTTP/1.1 · HTTP/2 소유 묶음이 한 TLS 등록 규칙(`HTTPClientTLSSet::add`)을 쓴다. 평문은 ALPN 이 없는 HTTP/1.1 만 TLS 없이 받고, https 는 프로토콜과 상관없이 신뢰 파일이 있어야 한다.
#include "pch.h"

#include "Core/Time/IClock.h"

#include "Game/Framework/Runtime/Online/HTTP/OwnedHTTPClient.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;

/** @brief [OwnedClientTest] 빈 주소는 건너뛰고, 개발 빌드의 평문 루프백은 TLS 없이 받는다(HTTP/1.1 은 ALPN 이 없다) */
SW_TEST_CASE( OwnedClientTest, HTTP1AcceptsEmptyAndPlainLoopbackWithoutTLS )
{
    ManualClock     clock{ MonotonicMilliseconds{ 1000 } };
    OwnedHTTPClient client{ clock };
    SW_EXPECT_TRUE( client.registerHostTLS( SecureURL{}, "", "loginTrustFile" ).has_value() );
    const SecureURL plainURL = SecureURL::parseFromConfig( "http://127.0.0.1:1112/login" ).value();
    SW_EXPECT_TRUE( client.registerHostTLS( plainURL, "", "loginTrustFile" ).has_value() );
}

/** @brief [OwnedClientTest] https 주소에 신뢰 파일이 없으면 오류다. 개발 인증서로 바꿔 실제 제공자에 닿지 못한 채 뜨지 않는다 */
SW_TEST_CASE( OwnedClientTest, HTTP1RefusesSecureURLWithoutTrustFile )
{
    ManualClock     clock{ MonotonicMilliseconds{ 1000 } };
    OwnedHTTPClient client{ clock };
    const SecureURL secureURL = SecureURL::parseFromConfig( "https://login.example.com/token" ).value();
    SW_EXPECT_FALSE( client.registerHostTLS( secureURL, "", "loginTrustFile" ).has_value() );
}
