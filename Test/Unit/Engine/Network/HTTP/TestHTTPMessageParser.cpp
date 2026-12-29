#include "pch.h"

#include "Engine/Network/HTTP/HTTPMessageParser.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <type_traits>

SW_TEST_FILE_BEGIN( TestHTTPMessageParser )
using namespace sw;

namespace
{
    /** @struct HTTPClientResponseTestAccess @brief `HTTPClientResponse` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct HTTPClientResponseTestAccess
    {
        static constexpr const utf8* kParseDate = "parseDate";

        static optional<int64> parseDate( string_view text ) { return test::ReflectedMethod<optional<int64>( string_view )>::callStatic<HTTPClientResponse>( kParseDate, text ); }
    };
} // namespace

// HTTPMessageParserTest — 신뢰 경계: 받은 바이트를 요청 · 응답으로 읽는 증분 파서. 쪼개 넣기, chunked, 상한, 길이 머리의 모순을 본다(nogpu).

// 받은 몸(토큰 응답 · 폼)은 지우는 버퍼에 있고, 응답 · 요청은 복사되지 않는다(지울 책임 없는 사본이 생긴다)
static_assert( std::is_same_v<decltype( sw::HTTPClientResponse::_bodyBytes ), sw::SecretBuffer> );
static_assert( std::is_same_v<decltype( sw::HTTPServerRequest::_bodyBytes ), sw::SecretBuffer> );
static_assert( std::is_copy_constructible_v<sw::HTTPClientResponse> == false );
static_assert( std::is_move_constructible_v<sw::HTTPClientResponse> );
// 나가는 요청의 몸(폼 · 어서션)도 지우는 버퍼이고, 요청은 옮기기만 한다
static_assert( std::is_same_v<decltype( sw::HTTPClientRequest::_bodyBytes ), sw::SecretBuffer> );
static_assert( std::is_copy_constructible_v<sw::HTTPClientRequest> == false );
static_assert( std::is_nothrow_move_constructible_v<sw::HTTPHeader> );

namespace
{
    sw::StreamParseResult feed( sw::HTTPMessageParser& parser, sw::string_view text )
    {
        return parser.append( reinterpret_cast<const uint8*>( text.data() ), text.size() );
    }

    /** @brief 한 바이트씩 넣습니다 — 경계에서 끊긴 머리 · 청크를 이어 읽는지 본다. */
    sw::StreamParseResult feedByteByByte( sw::HTTPMessageParser& parser, sw::string_view text )
    {
        sw::StreamParseResult state = sw::StreamParseResult::NeedMore;
        for ( const utf8 ch : text )
        {
            state = parser.append( reinterpret_cast<const uint8*>( &ch ), 1 );
        }
        return state;
    }

    sw::string bodyText( sw::HTTPMessageParser& parser )
    {
        return sw::string( reinterpret_cast<const utf8*>( parser.getBody().data() ), parser.getBody().size() );
    }
} // namespace

/**
 * @brief [HTTPMessageParserTest] 한 바이트씩 들어온 요청을 끝까지 읽는다 — 방법 · 대상 · 머리 · 몸
 */
SW_TEST_CASE( HTTPMessageParserTest, ReadsARequestFedByteByByte )
{
    sw::HTTPMessageParser parser;
    parser.reset( sw::HTTPMessageType::Request, 1024 );
    SW_REQUIRE_TRUE( feedByteByByte( parser, "POST /token?x=1 HTTP/1.1\r\nHost: a.test\r\nContent-Length: 5\r\n\r\nhello" ) == sw::StreamParseResult::Complete );
    SW_REQUIRE_TRUE( sw::HTTPHeader::find( parser.getHeaders(), "host" ) != nullptr );
    SW_EXPECT_EQUAL( sw::string( "hello" ), bodyText( parser ) );
    sw::HTTPServerRequest request;
    SW_REQUIRE_TRUE( parser.takeRequest( request ) );
    SW_EXPECT_TRUE( request._method == sw::HTTPMethod::Post );
    SW_EXPECT_EQUAL( sw::string( "/token" ), request._path );
    SW_EXPECT_EQUAL( size_t( 1 ), request._listQuery.size() );
}

/**
 * @brief [HTTPMessageParserTest] chunked 응답을 이어 붙이고, 길이가 없는 응답은 연결이 닫힐 때 끝난다
 */
SW_TEST_CASE( HTTPMessageParserTest, ReadsChunkedAndUntilCloseResponses )
{
    sw::HTTPMessageParser chunked;
    chunked.reset( sw::HTTPMessageType::Response, 1024 );
    SW_REQUIRE_TRUE( feedByteByByte( chunked, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n4\r\nWiki\r\n5;ext=1\r\npedia\r\n0\r\n\r\n" ) ==
                     sw::StreamParseResult::Complete );
    SW_EXPECT_EQUAL( 200, chunked.getStatusCode() );
    SW_EXPECT_EQUAL( sw::string( "Wikipedia" ), bodyText( chunked ) );

    sw::HTTPMessageParser untilClose;
    untilClose.reset( sw::HTTPMessageType::Response, 1024 );
    SW_EXPECT_TRUE( feed( untilClose, "HTTP/1.1 200 OK\r\n\r\nstream" ) == sw::StreamParseResult::NeedMore );
    SW_EXPECT_TRUE( untilClose.finishOnClose() == sw::StreamParseResult::Complete );
    SW_EXPECT_EQUAL( sw::string( "stream" ), bodyText( untilClose ) );
}

/**
 * @brief [HTTPMessageParserTest] 상한을 넘는 몸 · 머리는 거절한다 — 머리가 한 번에 다 들어와도 같다
 */
SW_TEST_CASE( HTTPMessageParserTest, RefusesOversizedMessages )
{
    sw::HTTPMessageParser bigBody;
    bigBody.reset( sw::HTTPMessageType::Request, 4 );
    SW_EXPECT_TRUE( feed( bigBody, "POST / HTTP/1.1\r\nHost: a.test\r\nContent-Length: 5\r\n\r\nhello" ) == sw::StreamParseResult::Failed );
    SW_EXPECT_EQUAL( sw::HTTPConstant::kStatusContentTooLarge, bigBody.getFailureStatus() );

    sw::HTTPMessageParser bigChunks;
    bigChunks.reset( sw::HTTPMessageType::Response, 4 );
    SW_EXPECT_TRUE( feed( bigChunks, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nabc\r\n3\r\ndef\r\n0\r\n\r\n" ) == sw::StreamParseResult::Failed );

    sw::string hugeHead = "GET / HTTP/1.1\r\nX-Fill: ";
    hugeHead.append( static_cast<size_t>( sw::HTTPConstant::kMaxHeaderBytes ), 'a' );
    hugeHead += "\r\n\r\n";
    sw::HTTPMessageParser oneShot;
    oneShot.reset( sw::HTTPMessageType::Request, 1024 );
    SW_EXPECT_TRUE( feed( oneShot, hugeHead ) == sw::StreamParseResult::Failed );
    SW_EXPECT_EQUAL( sw::HTTPConstant::kStatusHeaderTooLarge, oneShot.getFailureStatus() );
}

/**
 * @brief [HTTPMessageParserTest] 파서를 하나로 합치며 가장 엄격한 쪽을 남긴 거절 — 트레일러 합 상한, 원시 바이트 상한, 긴 청크 줄, 1xx 응답, 서버가 돌려줄 상태 코드
 * @details 변이: 트레일러를 줄마다만 보던 때는 짧은 줄을 끝없이 보내도 지나갔다. 확장을 붙인 1 바이트 청크로는 몸 상한 안에서 받은 바이트만 불었다.
 */
SW_TEST_CASE( HTTPMessageParserTest, KeepsTheStrictestLimits )
{
    sw::HTTPMessageParser trailer;
    trailer.reset( sw::HTTPMessageType::Response, 1024, 128 );
    sw::string longTrailer = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n";
    for ( int32 line = 0; line < 20; ++line )
    {
        longTrailer += "X-T: 1\r\n";
    }
    SW_EXPECT_TRUE( feed( trailer, longTrailer ) == sw::StreamParseResult::Failed );

    sw::HTTPMessageParser raw;
    raw.reset( sw::HTTPMessageType::Response, 8, 128 ); // 원시 상한 128 + 8 × 2
    sw::string padded = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n";
    for ( int32 chunk = 0; chunk < 8; ++chunk )
    {
        padded += "1;a=bcdefghij\r\nx\r\n";
    }
    SW_EXPECT_TRUE( feed( raw, padded ) == sw::StreamParseResult::Failed );
    SW_EXPECT_EQUAL( sw::HTTPConstant::kStatusContentTooLarge, raw.getFailureStatus() );

    sw::HTTPMessageParser longLine;
    longLine.reset( sw::HTTPMessageType::Response, 1024 );
    sw::string extension = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n1;";
    extension.append( 100, 'e' );
    extension += "\r\nx\r\n0\r\n\r\n";
    SW_EXPECT_TRUE( feed( longLine, extension ) == sw::StreamParseResult::Failed );

    sw::HTTPMessageParser informational;
    informational.reset( sw::HTTPMessageType::Response, 1024 );
    SW_EXPECT_TRUE( feed( informational, "HTTP/1.1 100 Continue\r\n\r\n" ) == sw::StreamParseResult::Failed );

    sw::HTTPMessageParser noBody;
    noBody.reset( sw::HTTPMessageType::Request, 0 );
    SW_EXPECT_TRUE( feed( noBody, "POST / HTTP/1.1\r\nHost: a.test\r\nContent-Length: 1\r\n\r\nx" ) == sw::StreamParseResult::Failed );
    SW_EXPECT_EQUAL( sw::HTTPConstant::kStatusContentTooLarge, noBody.getFailureStatus() );

    sw::HTTPMessageParser method;
    method.reset( sw::HTTPMessageType::Request, 0 );
    SW_EXPECT_TRUE( feed( method, "PUT / HTTP/1.1\r\nHost: a.test\r\n\r\n" ) == sw::StreamParseResult::Failed );
    SW_EXPECT_EQUAL( sw::HTTPConstant::kStatusMethodNotAllowed, method.getFailureStatus() );

    // RFC 9112 3.2: Host 가 없거나 두 줄인 HTTP/1.1 요청은 400 이다.
    for ( const utf8* pBadHost : { "GET / HTTP/1.1\r\n\r\n", "GET / HTTP/1.1\r\nHost: a.test\r\nHost: b.test\r\n\r\n" } )
    {
        sw::HTTPMessageParser host;
        host.reset( sw::HTTPMessageType::Request, 0 );
        SW_EXPECT_TRUE_MSG( feed( host, pBadHost ) == sw::StreamParseResult::Failed, pBadHost );
        SW_EXPECT_EQUAL( sw::HTTPConstant::kStatusBadRequest, host.getFailureStatus() );
    }
}

/**
 * @brief [HTTPMessageParserTest] 몸의 길이를 둘로 읽을 수 있는 머리는 거절한다 — 서로 다른 Content-Length 둘, 모르는 전송 부호화, 틀린 길이 · 청크 크기
 * @details 앞단과 이 파서가 다른 길이를 고르면 뒤 요청이 몸에 숨어 들어온다(요청 밀반입, RFC 9112 6.3).
 */
SW_TEST_CASE( HTTPMessageParserTest, RefusesAmbiguousLengths )
{
    sw::HTTPMessageParser twoLengths;
    twoLengths.reset( sw::HTTPMessageType::Request, 1024 );
    SW_EXPECT_TRUE( feed( twoLengths, "POST / HTTP/1.1\r\nHost: a.test\r\nContent-Length: 5\r\nContent-Length: 10\r\n\r\nhello" ) == sw::StreamParseResult::Failed );

    sw::HTTPMessageParser gzip;
    gzip.reset( sw::HTTPMessageType::Request, 1024 );
    SW_EXPECT_TRUE( feed( gzip, "POST / HTTP/1.1\r\nHost: a.test\r\nTransfer-Encoding: gzip\r\n\r\n" ) == sw::StreamParseResult::Failed );

    sw::HTTPMessageParser negative;
    negative.reset( sw::HTTPMessageType::Request, 1024 );
    SW_EXPECT_TRUE( feed( negative, "POST / HTTP/1.1\r\nHost: a.test\r\nContent-Length: -1\r\n\r\n" ) == sw::StreamParseResult::Failed );

    sw::HTTPMessageParser badChunk;
    badChunk.reset( sw::HTTPMessageType::Response, 1024 );
    SW_EXPECT_TRUE( feed( badChunk, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\n" ) == sw::StreamParseResult::Failed );

    // 변이: 이 파서가 따로 읽던 때는 CL 과 TE 가 함께 오면 TE 를 골라 받았고, 접힌 줄을 이름 앞 공백째 머리로 받았다. 공용 파서(HTTP1MessageHead)가 거절한다.
    for ( const utf8* pAmbiguous : { "POST / HTTP/1.1\r\nHost: a.test\r\nContent-Length: 4\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n",
                                     "POST / HTTP/1.1\r\nHost: a.test\r\nContent-Length: 1\r\n Transfer-Encoding: chunked\r\n\r\nx",
                                     "POST / HTTP/1.1\r\nHost: a.test\r\nTransfer-Encoding: chunked, gzip\r\n\r\n" } )
    {
        sw::HTTPMessageParser ambiguous;
        ambiguous.reset( sw::HTTPMessageType::Request, 1024 );
        SW_EXPECT_TRUE_MSG( feed( ambiguous, pAmbiguous ) == sw::StreamParseResult::Failed, pAmbiguous );
        SW_EXPECT_TRUE_MSG( ambiguous.getFailureText().empty() == false, pAmbiguous );
    }

    sw::HTTPMessageParser sameTwice; // 같은 값이 두 번이면 모순이 아니다
    sameTwice.reset( sw::HTTPMessageType::Request, 1024 );
    SW_EXPECT_TRUE( feed( sameTwice, "POST / HTTP/1.1\r\nHost: a.test\r\nContent-Length: 2\r\nContent-Length: 2\r\n\r\nok" ) == sw::StreamParseResult::Complete );
}

/**
 * @brief [HTTPMessageParserTest] IPv6 URL 은 대괄호 없이 호스트가 되고(TLS 이름 · 주소 풀이), 머리에는 다시 대괄호로 적으며 기본 포트는 뺀다. 대괄호가 틀리면 거절한다
 */
SW_TEST_CASE( HTTPMessageParserTest, Ipv6Addresses )
{
    sw::HTTPAddress address;
    SW_REQUIRE_TRUE( sw::HTTPAddress::parse( "https://[2001:db8::1]/v1", address ) );
    SW_EXPECT_EQUAL( sw::string( "2001:db8::1" ), address._host );
    SW_EXPECT_EQUAL( uint16( 443 ), address._port );
    SW_EXPECT_EQUAL( sw::string( "[2001:db8::1]" ), address.makeAuthority() );
    SW_REQUIRE_TRUE( sw::HTTPAddress::parse( "http://[::1]:8080?x=1", address ) );
    SW_EXPECT_EQUAL( sw::string( "::1" ), address._host );
    SW_EXPECT_EQUAL( sw::string( "/?x=1" ), address._target );
    SW_EXPECT_EQUAL( sw::string( "[::1]:8080" ), address.makeAuthority() );
    SW_REQUIRE_TRUE( sw::HTTPAddress::parse( "http://api.test", address ) );
    SW_EXPECT_EQUAL( sw::string( "api.test" ), address.makeAuthority() );
    SW_EXPECT_FALSE( sw::HTTPAddress::parse( "https://2001:db8::1/", address ) );
    SW_EXPECT_FALSE( sw::HTTPAddress::parse( "https://[2001:db8::1/", address ) );
    SW_EXPECT_FALSE( sw::HTTPAddress::parse( "https://[api.test]/", address ) );
    SW_EXPECT_FALSE( sw::HTTPAddress::parse( "https://[::1]8443/", address ) );
    SW_EXPECT_FALSE( sw::HTTPAddress::parse( "https://[::1]:/", address ) );
    SW_EXPECT_FALSE( sw::HTTPAddress::parse( "https://a]b/", address ) );
}

/**
 * @brief [HTTPMessageParserTest] 제공자 주소 형식은 `https://` 만 받는다. 설정 읽기는 개발 빌드(테스트)에서 루프백의 `http://` 만 더 받고, 다른 호스트의 평문은 거절한다
 * @details 변이: `registerHostTLS` 가 `http://` 를 성공으로 넘기던 결함이다. 평문 주소 하나로 서명 어서션 · 액세스 토큰이 평문으로 나갔다.
 */
SW_TEST_CASE( HTTPMessageParserTest, ProviderURLIsHTTPSOnly )
{
    SW_EXPECT_TRUE( sw::SecureURL::parse( "https://oauth2.googleapis.com/token" ).has_value() );
    SW_EXPECT_FALSE( sw::SecureURL::parse( "http://oauth2.googleapis.com/token" ).has_value() );
    SW_EXPECT_FALSE( sw::SecureURL::parse( "http://127.0.0.1:8080/token" ).has_value() );
    SW_EXPECT_FALSE( sw::SecureURL::parse( "not a url" ).has_value() );
    const sw::expected<sw::SecureURL> secure = sw::SecureURL::parse( "https://api.test:8443/v1" );
    SW_REQUIRE_TRUE( secure.has_value() );
    SW_EXPECT_EQUAL( sw::string( "https://api.test:8443/v1" ), secure->str() );
    SW_EXPECT_EQUAL( sw::string( "api.test" ), secure->getAddress()._host );

    SW_EXPECT_TRUE( sw::SecureURL::parseFromConfig( "https://api.test/v1" ).has_value() );
    // 루프백 판정은 저장소 드라이버와 같은 `TransportSecurity::isLocalHost` 다. 대문자 호스트는 `HTTPAddress::parse` 가 소문자로 맞춘다.
    for ( const utf8* pLoopback : { "http://127.0.0.1:8080/token", "http://[::1]:8080/", "http://localhost:9000", "http://LOCALHOST:9000" } )
    {
        SW_EXPECT_TRUE_MSG( sw::SecureURL::parseFromConfig( pLoopback ).has_value(), pLoopback );
    }
    for ( const utf8* pRemote : { "http://api.test/v1", "http://10.0.0.5/", "http://127.0.0.1.example/", "http://localhost.example/" } )
    {
        SW_EXPECT_TRUE_MSG( sw::SecureURL::parseFromConfig( pRemote ).has_value() == false, pRemote );
    }
}

/**
 * @brief [HTTPMessageParserTest] 요청 주소는 `SecureURL` 이라 평문을 담지 못하고(빈 요청은 보내지 않는다), 기반 주소에 붙인 글은 그 호스트 · 포트 · 방식을 벗어나지 못한다
 * @details 변이: HTTP 클라이언트가 요청의 `http://` 글을 그대로 보내던 결함이다. 등록하지 않은 평문 주소로도 나갔다.
 */
SW_TEST_CASE( HTTPMessageParserTest, RequestURLIsASecureURL )
{
    const sw::HTTPClientRequest request;
    SW_EXPECT_TRUE( request._url.empty() );

    const sw::expected<sw::SecureURL> base = sw::SecureURL::parse( "https://api.test" );
    SW_REQUIRE_TRUE( base.has_value() );
    SW_EXPECT_TRUE( base->parseSameOrigin( "https://api.test/v1/tx?id=7" ).has_value() );
    SW_EXPECT_FALSE( base->parseSameOrigin( "https://api.test.evil/v1" ).has_value() );
    SW_EXPECT_FALSE( base->parseSameOrigin( "https://api.test:8443/v1" ).has_value() );
    SW_EXPECT_FALSE( base->parseSameOrigin( "http://api.test/v1" ).has_value() );
    SW_EXPECT_FALSE( sw::SecureURL{}.parseSameOrigin( "https://api.test/v1" ).has_value() );
}

/**
 * @brief [HTTPMessageParserTest] 같은 출처 비교는 방식 · 호스트의 대소문자와 기본 포트를 정규화하고, 오류에는 요청 주소(키 · 토큰)를 싣지 않는다
 * @details 변이: 호스트를 글자 그대로 견주어 `API.test` 가 다른 출처로 거절되던 것, 오류의 대상 글에 쿼리의 비밀 키가 복사되어 로그로 나가던 것이다.
 */
SW_TEST_CASE( HTTPMessageParserTest, SameOriginNormalizesAndKeepsSecretsOutOfTheError )
{
    const sw::expected<sw::SecureURL> base = sw::SecureURL::parse( "https://Api.Test" );
    SW_REQUIRE_TRUE( base.has_value() );
    SW_EXPECT_EQUAL( sw::string( "api.test" ), base->getAddress()._host );
    for ( const utf8* pSame : { "https://api.test/v1", "HTTPS://API.TEST/v1", "https://api.test:443/v1" } )
    {
        SW_EXPECT_TRUE_MSG( base->parseSameOrigin( pSame ).has_value(), pSame );
    }
    for ( const utf8* pOther : { "https://api.test:444/v1", "https://api.test.evil/v1", "https://api.test@evil.test/v1", "https://api.test/v1#x", "ftp://api.test/v1" } )
    {
        SW_EXPECT_TRUE_MSG( base->parseSameOrigin( pOther ).has_value() == false, pOther );
    }

    const sw::expected<sw::SecureURL> leaving = base->parseSameOrigin( "https://evil.test/v1?key=SECRET" );
    SW_REQUIRE_FALSE( leaving.has_value() );
    SW_EXPECT_EQUAL( sw::string( "evil.test" ), sw::string( leaving.error().detail() ) );
    const sw::expected<sw::SecureURL> malformed = base->parseSameOrigin( "https://api.test/v1?key=SECRET#frag" );
    SW_REQUIRE_FALSE( malformed.has_value() );
    SW_EXPECT_TRUE( leaving.error().detail().find( "SECRET" ) == sw::string_view::npos );
    SW_EXPECT_TRUE( malformed.error().detail().find( "SECRET" ) == sw::string_view::npos );
}

/**
 * @brief [HTTPMessageParserTest] 제공자 설정 칸(`SecureURL`)의 덮어쓰기: 빈 글은 공식 주소를 두고, 평문 원격 주소는 오류이며 값을 바꾸지 않는다
 * @details 변이: 설정 칸이 `string` 이라 `baseUrl` · `tokenUrl` · `sendUrl` 의 `http://` 가 요청을 만들 때까지 남던 결함이다.
 */
SW_TEST_CASE( HTTPMessageParserTest, ProviderSettingOverrideKeepsTheRule )
{
    sw::SecureURL url = sw::SecureURL::parse( "https://official.test" ).value();
    SW_EXPECT_TRUE( url.overrideFromConfig( "" ).has_value() );
    SW_EXPECT_EQUAL( sw::string( "https://official.test" ), url.str() );
    SW_EXPECT_FALSE( url.overrideFromConfig( "http://fake.test" ).has_value() );
    SW_EXPECT_EQUAL( sw::string( "https://official.test" ), url.str() );
    SW_EXPECT_TRUE( url.overrideFromConfig( "http://127.0.0.1:9000" ).has_value() ); // 개발 빌드(테스트)의 가짜 서버
    SW_EXPECT_EQUAL( sw::string( "127.0.0.1" ), url.getAddress()._host );
}

/**
 * @brief [HTTPMessageParserTest] URL 나누기는 사용자 정보 · 조각 · 빈 호스트 · 틀린 포트를 거절하고, 퍼센트 풀기는 틀린 `%` 를 거절한다
 */
SW_TEST_CASE( HTTPMessageParserTest, AddressAndPercentRules )
{
    sw::HTTPAddress address;
    SW_REQUIRE_TRUE( sw::HTTPAddress::parse( "https://api.test:8443/v1/x?y=2", address ) );
    SW_EXPECT_EQUAL( sw::string( "api.test" ), address._host );
    SW_EXPECT_EQUAL( uint16( 8443 ), address._port );
    SW_EXPECT_EQUAL( sw::string( "/v1/x?y=2" ), address._target );
    SW_EXPECT_TRUE( address._bSecure == SW_TRUE );
    SW_EXPECT_FALSE( sw::HTTPAddress::parse( "https://user@api.test/", address ) );
    SW_EXPECT_FALSE( sw::HTTPAddress::parse( "https://api.test/#frag", address ) );
    SW_EXPECT_FALSE( sw::HTTPAddress::parse( "https:///path", address ) );
    SW_EXPECT_FALSE( sw::HTTPAddress::parse( "http://api.test:99999/", address ) );
}

/** @brief [HTTPClientResponseTest] 갈래: 상태 코드마다 한 갈래이고, 다시 보내면 될 수 있는 것은 전송 실패 · 408 · 425 · 429 · 5xx 뿐이다. 3xx 는 거절이 아니다 */
SW_TEST_CASE( HTTPClientResponseTest, TypeOfStatus )
{
    sw::HTTPClientResponse response;
    response.setTransportFailed( "down" );
    SW_EXPECT_TRUE( response.getType() == sw::HTTPResponseType::TransportFailed );
    SW_EXPECT_TRUE( response.isTransientFailure() );
    SW_EXPECT_FALSE( response.isSuccess() );

    const auto check = [&]( int32 status, sw::HTTPResponseType type, bool bTransient )
    {
        response.setStatusCode( status );
        SW_EXPECT_TRUE( response.getType() == type );
        SW_EXPECT_TRUE( response.isTransientFailure() == bTransient );
        SW_EXPECT_TRUE( response.isSuccess() == ( type == sw::HTTPResponseType::Success ) );
    };
    check( 200, sw::HTTPResponseType::Success, false );
    check( 204, sw::HTTPResponseType::Success, false );
    check( 101, sw::HTTPResponseType::Unexpected, false );
    check( 301, sw::HTTPResponseType::Unexpected, false );
    check( 302, sw::HTTPResponseType::Unexpected, false );
    check( 400, sw::HTTPResponseType::Refused, false );
    check( 408, sw::HTTPResponseType::RetryLater, true );
    check( 409, sw::HTTPResponseType::Refused, false );
    check( 425, sw::HTTPResponseType::RetryLater, true );
    check( 401, sw::HTTPResponseType::Denied, false );
    check( 403, sw::HTTPResponseType::Denied, false );
    check( 404, sw::HTTPResponseType::NotFound, false );
    check( 410, sw::HTTPResponseType::Gone, false );
    check( 429, sw::HTTPResponseType::RateLimited, true );
    check( 500, sw::HTTPResponseType::ServerError, true );
    check( 503, sw::HTTPResponseType::ServerError, true );
}

/** @brief [HTTPClientResponseTest] `Retry-After` 는 초와 HTTP 날짜 두 꼴을 읽고, 지난 날짜 · 틀린 글 · 음수는 0 이며 상한에서 자른다 */
SW_TEST_CASE( HTTPClientResponseTest, RetryAfterReadsSecondsAndDate )
{
    constexpr int64 kDateMs = 784111777000ll; // RFC 9110 의 본보기 날짜
    const auto      read    = [&]( sw::string_view value, int64 now )
    {
        sw::HTTPClientResponse response;
        response.setStatusCode( 503 );
        response._listHeader.push_back( sw::HTTPHeader{ "retry-after", sw::string( value ) } );
        return response.getRetryAfter( sw::UnixMilliseconds{ now } ).toMilliseconds(); // 아래 기대값이 밀리초 수다
    };
    SW_EXPECT_EQUAL( int64( 120000 ), read( "120", kDateMs ) );
    SW_EXPECT_EQUAL( int64( 5000 ), read( "Sun, 06 Nov 1994 08:49:37 GMT", kDateMs - 5000 ) );
    SW_EXPECT_EQUAL( int64( 0 ), read( "Sun, 06 Nov 1994 08:49:37 GMT", kDateMs + 1 ) );
    SW_EXPECT_EQUAL( int64( 0 ), read( "-3", 0 ) );
    SW_EXPECT_EQUAL( int64( 0 ), read( "soon", 0 ) );
    SW_EXPECT_EQUAL( sw::HTTPConstant::kMaxRetryAfterSeconds * 1000, read( "9223372036854775807", 0 ) );
    SW_EXPECT_EQUAL( sw::HTTPConstant::kMaxRetryAfterSeconds * 1000, read( "Sun, 06 Nov 1994 08:49:37 GMT", 0 ) );
    SW_EXPECT_TRUE( sw::HTTPClientResponse{}.getRetryAfter( sw::UnixMilliseconds{ 0 } ) == sw::Duration::zero() );

    const sw::optional<int64> date = HTTPClientResponseTestAccess::parseDate( "Sun, 06 Nov 1994 08:49:37 GMT" );
    SW_REQUIRE_TRUE( date.has_value() );
    SW_EXPECT_EQUAL( kDateMs, *date );
    for ( const utf8* pText : { "", "Sun, 06 Xxx 1994 08:49:37 GMT", "Sun, 06 anF 1994 08:49:37 GMT", "Sun, 31 Feb 1994 08:49:37 GMT", "Sun, 06 Nov 1994 24:00:00 GMT", "Sun, 06 Nov 1994 08:49:37 KST", "Sunday, 06-Nov-94 08:49:37 GMT" } )
    {
        SW_EXPECT_FALSE( HTTPClientResponseTestAccess::parseDate( pText ).has_value() );
    }
}

/**
 * @brief [HTTPMessageParserTest] 요청 바이트는 지우는 버퍼(`SecretBuffer`)에 쓴다. 다시 쓰면 앞 요청은 남지 않고, 클라이언트가 지키는 머리는 요청이 덮어쓰지 못한다
 * @details 변이: `vector<uint8>` 에 쓰던 때는 늘릴 때마다 키 · 토큰 머리의 사본이 놓인 블록에 남았다(값 검사로는 보이지 않아 형식으로 막는다).
 */
SW_TEST_CASE( HTTPMessageParserTest, RequestIsWrittenIntoASecretBuffer )
{
    sw::HTTPClientRequest request;
    request._method = sw::HTTPMethod::Post;
    request._url    = sw::SecureURL::parse( "https://api.test/v1/token" ).value();
    request._listHeader.push_back( sw::HTTPHeader{ "Authorization", "Bearer test-only-value" } );
    request._listHeader.push_back( sw::HTTPHeader{ "Host", "other.test" } );
    request._bodyBytes.append( "a=1" );
    sw::SecretBuffer bytes;
    SW_REQUIRE_TRUE( sw::HTTPClientRequest::write( request, request._url.getAddress(), bytes ) );
    SW_EXPECT_EQUAL( sw::string( "POST /v1/token HTTP/1.1\r\nHost: api.test\r\nConnection: close\r\nContent-Length: 3\r\nAuthorization: Bearer test-only-value\r\n\r\na=1" ),
                     sw::string( bytes.view() ) );

    sw::HTTPClientRequest next;
    next._url = sw::SecureURL::parse( "https://api.test/" ).value();
    SW_REQUIRE_TRUE( sw::HTTPClientRequest::write( next, next._url.getAddress(), bytes ) );
    SW_EXPECT_EQUAL( sw::string( "GET / HTTP/1.1\r\nHost: api.test\r\nConnection: close\r\n\r\n" ), sw::string( bytes.view() ) );
}

/**
 * @brief [HTTPMessageParserTest] 머리 · 주소에 CR LF 가 든 요청 · 응답은 쓰지 않는다. 응답 목록의 틀 머리(`Content-Length` · `Transfer-Encoding`)는 서버 것이 이긴다
 * @details 변이: 바깥 값(토큰 · 영수증)이 머리 값에 실리면 `\r\n` 뒤로 다른 머리나 두 번째 요청이 끼어들었다(요청 분할 · 응답 분할).
 */
SW_TEST_CASE( HTTPMessageParserTest, LineBreaksInHeadersAndTargetsAreNotWritten )
{
    sw::HTTPClientRequest request;
    request._url = sw::SecureURL::parse( "https://api.test/v1" ).value();
    request._listHeader.push_back( sw::HTTPHeader{ "X-Token", "abc\r\nX-Admin: 1" } );
    sw::SecretBuffer bytes;
    SW_EXPECT_FALSE( sw::HTTPClientRequest::write( request, request._url.getAddress(), bytes ) );
    SW_EXPECT_TRUE( bytes.empty() );
    request._listHeader.clear();
    request._listHeader.push_back( sw::HTTPHeader{ "X-Bad Name", "v" } );
    SW_EXPECT_FALSE( sw::HTTPClientRequest::write( request, request._url.getAddress(), bytes ) );

    sw::HTTPAddress address;
    SW_EXPECT_FALSE( sw::HTTPAddress::parse( "https://api.test/a\r\nX-Admin: 1", address ) );
    SW_EXPECT_FALSE( sw::HTTPAddress::parse( "https://api.test/a b", address ) );
    SW_EXPECT_FALSE( sw::HTTPAddress::parse( "https://api\r\n.test/", address ) );

    sw::HTTPServerResponse response;
    response._listHeader.push_back( sw::HTTPHeader{ "Set-Cookie", "a=1\r\nLocation: https://evil.test" } );
    sw::vector<uint8> responseBytes;
    SW_EXPECT_FALSE( sw::HTTPServerResponse::write( response, responseBytes ) );
    response._listHeader.clear();
    response._listHeader.push_back( sw::HTTPHeader{ "Transfer-Encoding", "chunked" } );
    response._bodyBytes = { 'h', 'i' };
    SW_REQUIRE_TRUE( sw::HTTPServerResponse::write( response, responseBytes ) );
    const sw::string text( reinterpret_cast<const utf8*>( responseBytes.data() ), responseBytes.size() );
    SW_EXPECT_TRUE( text.find( "Transfer-Encoding" ) == sw::string::npos );
    SW_EXPECT_TRUE( text.find( "Content-Length: 2\r\n" ) != sw::string::npos );
}

/** @brief [HTTPMessageParserTest] 폼은 지우는 버퍼에 퍼센트 인코딩으로 바로 쓰이고(앞 값은 지운 뒤 바뀐다), Bearer 머리는 토큰을 값에 그대로 싣는다. 머리를 짧은 값으로 덮어도 앞 값이 이어 붙지 않는다 */
SW_TEST_CASE( HTTPMessageParserTest, FormAndBearerAreWrittenIntoWipedStorage )
{
    sw::SecretBuffer form;
    form.append( "stale" );
    sw::HTTPHeader::encodeForm( {
                                    sw::HTTPHeader{         "code", "a b&c"},
                                    sw::HTTPHeader{"code_verifier",   "x~y"}
    },
                                form );
    SW_EXPECT_EQUAL( sw::string( "code=a%20b%26c&code_verifier=x~y" ), sw::string( form.view() ) );

    sw::HTTPHeader header = sw::HTTPHeader::makeBearerAuthorization( "test-token" );
    SW_EXPECT_EQUAL( sw::string( "Authorization" ), header._name );
    SW_EXPECT_EQUAL( sw::string( "Bearer test-token" ), header._value );
    header = sw::HTTPHeader{ "Accept", "x" };
    SW_EXPECT_EQUAL( sw::string( "x" ), header._value );
}

SW_TEST_FILE_END()
