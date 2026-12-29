// PlainHTTPClientTest — 개발 전용 평문 HTTP GET 클라이언트(Fileserve 장치 전송)가 믿지 않는 응답 바이트를 푸는 규칙: 상태 줄 · 헤더 문법, Content-Length · chunked ·
// 닫힘까지 본문, 머리말 · 본문 · 원시 바이트 상한, 끝나기 전 닫힘, 그리고 URL 나누기(요청 줄에 CR · LF · 공백이 들어가지 않는다). 소켓 없이 바이트 열로 본다(nogpu).
#include "pch.h"

#include "Dev/Engine/Network/HTTP/PlainHTTPClient.h"

#include "Engine/Network/HTTP/HTTPMessageParser.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestPlainHTTPClient )

using namespace sw;

namespace
{
    /** @struct PlainHTTPClientTestAccess @brief `PlainHTTPClient` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PlainHTTPClientTestAccess
    {
        static constexpr const utf8* kParseResponse = "parseResponse";
        static constexpr const utf8* kSplitURL = "splitURL";

        static StreamParseResult parseResponse( string_view bytes, bool bStreamEnded, uint32 maxHeaderBytes, uint32 maxBodyBytes, HTTPClientResponse& outResponse ) { return test::ReflectedMethod<StreamParseResult( string_view, bool, uint32, uint32, HTTPClientResponse& )>::callStatic<PlainHTTPClient>( kParseResponse, bytes, bStreamEnded, maxHeaderBytes, maxBodyBytes, outResponse ); }
        static bool              splitURL( string_view url, string& outHostAndPort, string& outTarget ) { return test::ReflectedMethod<bool( string_view, string&, string& )>::callStatic<PlainHTTPClient>( kSplitURL, url, outHostAndPort, outTarget ); }
    };

    constexpr uint32 kHeaderLimit = 256;
    constexpr uint32 kBodyLimit   = 64;

    StreamParseResult parse( string_view bytes, bool bStreamEnded, HTTPClientResponse& outResponse )
    {
        return PlainHTTPClientTestAccess::parseResponse( bytes, bStreamEnded, kHeaderLimit, kBodyLimit, outResponse );
    }

    StreamParseResult parse( string_view bytes, bool bStreamEnded = false )
    {
        HTTPClientResponse response;
        return parse( bytes, bStreamEnded, response );
    }

    string bodyText( const HTTPClientResponse& response )
    {
        return string( response.getBodyText() );
    }
} // namespace

SW_TEST_CASE( PlainHTTPClientTest, ContentLengthBodyCompletesOnlyWhenWhole )
{
    const string       whole = "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nContent-Type: text/plain\r\n\r\nhello";
    HTTPClientResponse response;
    SW_REQUIRE_TRUE( parse( whole, false, response ) == StreamParseResult::Complete );
    SW_REQUIRE_EQUAL( 200, response.getStatusCode() );
    SW_REQUIRE_TRUE( bodyText( response ) == "hello" );

    const string_view cut = string_view{ whole }.substr( 0, whole.size() - 2 );
    SW_REQUIRE_TRUE( parse( cut, false, response ) == StreamParseResult::NeedMore );
    SW_REQUIRE_TRUE( parse( cut, true, response ) == StreamParseResult::Failed ); // 끝나기 전 닫힘
    SW_REQUIRE_EQUAL( 0, response.getStatusCode() );
    SW_REQUIRE_TRUE( response.getFailureText().empty() == false );

    SW_REQUIRE_TRUE( parse( "HTTP/1.1 200 OK\r\nContent-Le", false ) == StreamParseResult::NeedMore ); // 머리말 중간
    SW_REQUIRE_TRUE( parse( "HTTP/1.1 200 OK\r\nContent-Le", true ) == StreamParseResult::Failed );
}

SW_TEST_CASE( PlainHTTPClientTest, StatusLineAndNoBodyResponses )
{
    HTTPClientResponse response;
    SW_REQUIRE_TRUE( parse( "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n", false, response ) == StreamParseResult::Complete );
    SW_REQUIRE_EQUAL( 404, response.getStatusCode() );
    SW_REQUIRE_TRUE( parse( "HTTP/1.1 204 No Content\r\n\r\n", false, response ) == StreamParseResult::Complete );
    SW_REQUIRE_EQUAL( 204, response.getStatusCode() );
    // 길이 없는 본문은 닫힘이 끝이다.
    SW_REQUIRE_TRUE( parse( "HTTP/1.0 200\r\n\r\nabc", false ) == StreamParseResult::NeedMore );
    SW_REQUIRE_TRUE( parse( "HTTP/1.0 200\r\n\r\nabc", true, response ) == StreamParseResult::Complete );
    SW_REQUIRE_TRUE( bodyText( response ) == "abc" );

    for ( const string_view bad : { string_view{ "HTTP/2 200 OK\r\n\r\n" }, string_view{ "HTTP/1.1 20 OK\r\n\r\n" }, string_view{ "HTTP/1.1 2000 OK\r\n\r\n" },
                                    string_view{ "HTTP/1.1 099 Low\r\n\r\n" }, string_view{ "HTTP/1.1 600 High\r\n\r\n" }, string_view{ "HTTP/1.1 100 Continue\r\n\r\n" },
                                    string_view{ "HTTP/1.2 200 OK\r\n\r\n" }, string_view{ "http/1.1 200 OK\r\n\r\n" }, string_view{ "HTTP/1.1 2x0 OK\r\n\r\n" },
                                    string_view{ "HTTP/1.1 200 O\rK\r\n\r\n" } } )
    {
        SW_REQUIRE_TRUE( parse( bad, true ) == StreamParseResult::Failed );
    }
}

// 머리 줄 문법 · 길이 규칙의 경우 목록은 HTTP1MessageHeadTest 에 있다. 여기서는 그 거절이 응답 실패(`getFailureText`)로 나오는지만 본다.
SW_TEST_CASE( PlainHTTPClientTest, MalformedOrAmbiguousHeadersAreRejected )
{
    for ( const string_view bad : {
              string_view{ "HTTP/1.1 200 OK\r\nContent-Length: 1\r\n folded\r\n\r\nx" },                            // 접힌 줄
              string_view{ "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nContent-Length: 1\r\n\r\n0\r\n\r\n" }, // 둘 다(밀반입)
          } )
    {
        HTTPClientResponse rejected;
        SW_REQUIRE_TRUE( parse( bad, true, rejected ) == StreamParseResult::Failed );
        SW_REQUIRE_TRUE( rejected.getFailureText().empty() == false );
    }
    // 같은 길이가 두 번이면 받는다(RFC 9110 8.6). 이름은 대소문자를 가리지 않는다.
    HTTPClientResponse response;
    SW_REQUIRE_TRUE( parse( "HTTP/1.1 200 OK\r\ncontent-length: 1\r\nCONTENT-LENGTH: 1\r\n\r\nx", false, response ) == StreamParseResult::Complete );
    SW_REQUIRE_TRUE( bodyText( response ) == "x" );
}

SW_TEST_CASE( PlainHTTPClientTest, ChunkedBodyIsJoinedAndChecked )
{
    const string       whole = "HTTP/1.1 200 OK\r\nTransfer-Encoding: Chunked\r\n\r\n5;name=value\r\nhello\r\n6\r\n world\r\n0\r\nX-Trailer: 1\r\n\r\n";
    HTTPClientResponse response;
    SW_REQUIRE_TRUE( parse( whole, false, response ) == StreamParseResult::Complete );
    SW_REQUIRE_TRUE( bodyText( response ) == "hello world" );
    SW_REQUIRE_TRUE( parse( "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nA\r\n0123456789\r\n0\r\n\r\n", false, response ) == StreamParseResult::Complete );
    SW_REQUIRE_TRUE( bodyText( response ) == "0123456789" );

    // 어디서 끊겨도 끝나기 전에는 NeedMore, 닫혔으면 거절이다.
    for ( size_t cut = whole.find( "\r\n\r\n" ) + 4; cut < whole.size(); ++cut )
    {
        const string_view part = string_view{ whole }.substr( 0, cut );
        SW_REQUIRE_TRUE( parse( part, false ) == StreamParseResult::NeedMore );
        SW_REQUIRE_TRUE( parse( part, true ) == StreamParseResult::Failed );
    }

    for ( const string_view bad : {
              string_view{ "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\nhello\r\n0\r\n\r\n" }, // 16 진 아님
              string_view{ "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5 \r\nhello\r\n0\r\n\r\n" }, // 크기 뒤 공백
              string_view{ "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n-5\r\nhello\r\n0\r\n\r\n" }, // 부호
              string_view{ "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhelloXX0\r\n\r\n" },    // 데이터 뒤 CRLF 없음
              string_view{ "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n10000000000000000\r\n" },    // 자리 넘침
          } )
    {
        SW_REQUIRE_TRUE( parse( bad, true ) == StreamParseResult::Failed );
    }
}

SW_TEST_CASE( PlainHTTPClientTest, LimitsRejectOversizedResponses )
{
    // 머리말: 끝 줄이 오기 전에 상한을 넘으면 기다리지 않고 거절한다.
    string longHeader = "HTTP/1.1 200 OK\r\nX-Fill: ";
    longHeader.append( kHeaderLimit, 'a' );
    SW_REQUIRE_TRUE( parse( longHeader, false ) == StreamParseResult::Failed );
    // 본문: 알린 길이가 상한 위면 본문을 받기 전에 거절한다.
    SW_REQUIRE_TRUE( parse( "HTTP/1.1 200 OK\r\nContent-Length: 65\r\n\r\n", false ) == StreamParseResult::Failed );
    SW_REQUIRE_TRUE( parse( "HTTP/1.1 200 OK\r\nContent-Length: 64\r\n\r\n", false ) == StreamParseResult::NeedMore );
    // 길이 없는 본문 · chunked 합.
    string longBody = "HTTP/1.1 200 OK\r\n\r\n";
    longBody.append( kBodyLimit + 1, 'b' );
    SW_REQUIRE_TRUE( parse( longBody, false ) == StreamParseResult::Failed );
    string chunked = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n";
    for ( uint32 index = 0; index < 3; ++index )
    {
        chunked += "20\r\n"; // 32 × 3 > 64
        chunked.append( 32, 'c' );
        chunked += "\r\n";
    }
    SW_REQUIRE_TRUE( parse( chunked, false ) == StreamParseResult::Failed );
    // 원시 바이트: 1 바이트 구간에 긴 확장을 붙여 본문은 작아도 받은 바이트가 커지면 거절한다.
    string padded = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n";
    while ( padded.size() <= kHeaderLimit + kBodyLimit * 2 )
    {
        padded += "1;";
        padded.append( 100, 'e' );
        padded += "\r\nx\r\n";
    }
    SW_REQUIRE_TRUE( parse( padded, false ) == StreamParseResult::Failed );
}

SW_TEST_CASE( PlainHTTPClientTest, SplitsOnlyPlainHTTPURLs )
{
    string hostAndPort;
    string target;
    SW_REQUIRE_TRUE( PlainHTTPClientTestAccess::splitURL( "http://127.0.0.1:1112/stat?path=Packs/a.pack", hostAndPort, target ) );
    SW_REQUIRE_TRUE( hostAndPort == "127.0.0.1:1112" );
    SW_REQUIRE_TRUE( target == "/stat?path=Packs/a.pack" );
    SW_REQUIRE_TRUE( PlainHTTPClientTestAccess::splitURL( "http://pc.local", hostAndPort, target ) );
    SW_REQUIRE_TRUE( hostAndPort == "pc.local" && target == "/" );
    SW_REQUIRE_TRUE( PlainHTTPClientTestAccess::splitURL( "http://[::1]:80?x=1", hostAndPort, target ) );
    SW_REQUIRE_TRUE( hostAndPort == "[::1]:80" && target == "/?x=1" );

    for ( const string_view bad : { string_view{ "https://pc/" }, string_view{ "ftp://pc/" }, string_view{ "http://" }, string_view{ "http:///stat" },
                                    string_view{ "http://pc/a b" }, string_view{ "http://pc/a\r\nX-Injected: 1" }, string_view{ "http://user@pc/" },
                                    string_view{ "http://pc/#frag" }, string_view{ "http://pc/\xED\x95\x9C" } } )
    {
        SW_REQUIRE_FALSE( PlainHTTPClientTestAccess::splitURL( bad, hostAndPort, target ) );
    }
}

SW_TEST_CASE( PlainHTTPClientTest, ServerRootURLHasNoPathQueryOrTrailingSlash )
{
    SW_REQUIRE_TRUE( PlainHTTPClient::isServerRootURL( "http://127.0.0.1:1112" ) );
    SW_REQUIRE_TRUE( PlainHTTPClient::isServerRootURL( "http://pc.local" ) );
    SW_REQUIRE_FALSE( PlainHTTPClient::isServerRootURL( "http://127.0.0.1:1112/" ) ); // 끝점을 붙이면 `//stat` 이 된다
    SW_REQUIRE_FALSE( PlainHTTPClient::isServerRootURL( "http://127.0.0.1:1112/packs" ) );
    SW_REQUIRE_FALSE( PlainHTTPClient::isServerRootURL( "http://127.0.0.1:1112?x=1" ) );
    SW_REQUIRE_FALSE( PlainHTTPClient::isServerRootURL( "https://127.0.0.1:1112" ) );
}

SW_TEST_CASE( PlainHTTPClientTest, SendRefusesWithoutNetworkForNonGETOrBadURL )
{
    FileServeSettings settings;
    settings._maxResponseHeaderBytes = kHeaderLimit;
    settings._maxResponseBodyBytes   = kBodyLimit;
    settings._requestTimeout         = Duration::fromMilliseconds( 1 );
    PlainHTTPClient   client{ settings };
    HTTPClientRequest request;
    request._method               = HTTPMethod::Post;
    request._url                  = SecureURL::parseFromConfig( "http://127.0.0.1:1/" ).value(); // 루프백 평문은 개발 빌드만 받는다
    const HTTPClientResponse post = client.send( request );
    SW_REQUIRE_EQUAL( 0, post.getStatusCode() );
    SW_REQUIRE_TRUE( post.getFailureText().empty() == false );
    request._method                = HTTPMethod::Get;
    request._url                   = SecureURL::parse( "https://127.0.0.1:1/" ).value();
    const HTTPClientResponse https = client.send( request );
    SW_REQUIRE_EQUAL( 0, https.getStatusCode() );
    SW_REQUIRE_TRUE( https.getFailureText().empty() == false );
    request._url                   = SecureURL{};
    const HTTPClientResponse empty = client.send( request ); // 빈 주소는 보내지 않는다
    SW_REQUIRE_EQUAL( 0, empty.getStatusCode() );
}

/** @brief [PlainHTTPClientTest] 엔진 요청 주소도 같은 규칙이다 — 개발 빌드도 루프백 밖의 평문은 담을 수 없고, https 는 어디든 받는다 */
SW_TEST_CASE( PlainHTTPClientTest, RequestURLTakesPlainTextOnlyForLoopback )
{
    SW_EXPECT_TRUE( SecureURL::parseFromConfig( "http://127.0.0.1:1112" ).has_value() );
    SW_EXPECT_TRUE( SecureURL::parseFromConfig( "http://localhost:1112/stat?path=a" ).has_value() );
    SW_EXPECT_FALSE( SecureURL::parseFromConfig( "http://192.168.0.10:1112" ).has_value() ); // 같은 망의 PC 는 adb reverse 로 루프백에 건다
    SW_EXPECT_FALSE( SecureURL::parse( "http://127.0.0.1:1112" ).has_value() );
    SW_EXPECT_TRUE( SecureURL::parse( "https://telemetry.example.com/v1" ).has_value() );
    const SecureURL base = SecureURL::parseFromConfig( "http://127.0.0.1:1112" ).value();
    SW_EXPECT_TRUE( base.parseSameOrigin( "http://127.0.0.1:1112/file?path=a" ).has_value() );
    SW_EXPECT_FALSE( base.parseSameOrigin( "http://127.0.0.1:1113/file" ).has_value() );
}

SW_TEST_FILE_END()
