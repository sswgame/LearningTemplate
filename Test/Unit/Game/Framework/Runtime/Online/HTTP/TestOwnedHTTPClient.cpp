// OwnedHTTPClientTest — 소유 묶음의 TLS 등록 규칙(`OwnedHTTPClient::registerHostTLS`). 평문은 프로토콜을 협상하는 묶음만 TLS 없이 받고(개발 빌드의 루프백), https 는 프로토콜과 상관없이 신뢰 파일이 있어야 한다.
#include "pch.h"

#include "Core/Time/IClock.h"

#include "Game/Framework/Runtime/Online/HTTP/OwnedHTTPClient.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestOwnedHTTPClient )

using namespace sw;

/** @brief [OwnedHTTPClientTest] 빈 주소는 건너뛰고, 개발 빌드의 평문 루프백은 TLS 없이 받는다(ALPN 이 없어 HTTP/1.1 로 간다) */
SW_TEST_CASE( OwnedHTTPClientTest, NegotiatedAcceptsEmptyAndPlainLoopbackWithoutTLS )
{
    ManualClock     clock{ MonotonicMilliseconds{ 1000 } };
    OwnedHTTPClient client{ clock, HTTPProtocolMode::Negotiated };
    SW_EXPECT_TRUE( client.registerHostTLS( SecureURL{}, "", "loginTrustFile" ).has_value() );
    const SecureURL plainURL = SecureURL::parseFromConfig( "http://127.0.0.1:1112/login" ).value();
    SW_EXPECT_TRUE( client.registerHostTLS( plainURL, "", "loginTrustFile" ).has_value() );
}

/** @brief [OwnedHTTPClientTest] https 주소에 신뢰 파일이 없으면 오류다. 개발 인증서로 바꿔 실제 제공자에 닿지 못한 채 뜨지 않는다 */
SW_TEST_CASE( OwnedHTTPClientTest, NegotiatedRefusesSecureURLWithoutTrustFile )
{
    ManualClock     clock{ MonotonicMilliseconds{ 1000 } };
    OwnedHTTPClient client{ clock, HTTPProtocolMode::Negotiated };
    const SecureURL secureURL = SecureURL::parseFromConfig( "https://login.example.com/token" ).value();
    SW_EXPECT_FALSE( client.registerHostTLS( secureURL, "", "loginTrustFile" ).has_value() );
}

/** @brief [OwnedHTTPClientTest] HTTP/2 만 받는 묶음은 빈 주소를 건너뛰고, 개발 빌드가 담은 평문 루프백 주소는 거절한다(ALPN 없이는 `h2` 가 서지 않는다) */
SW_TEST_CASE( OwnedHTTPClientTest, RequireHTTP2RefusesPlainURLs )
{
    ManualClock     clock{ MonotonicMilliseconds{ 1000 } };
    OwnedHTTPClient client{ clock, HTTPProtocolMode::RequireHTTP2 };
    SW_EXPECT_TRUE( client.registerHostTLS( SecureURL{}, "", "pushTrustFile" ).has_value() );
    const SecureURL plainURL = SecureURL::parseFromConfig( "http://127.0.0.1:1112/push" ).value();
    SW_EXPECT_FALSE( client.registerHostTLS( plainURL, "trust.pem", "pushTrustFile" ).has_value() );
}

SW_TEST_FILE_END()
