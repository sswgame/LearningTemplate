// HTTP1MessageHeadTest — 신뢰 경계: 받은 HTTP/1.1 머리를 읽고 몸 길이를 정하는 공용 파서(평문 GET · 증분 파서 · 운영 엔드포인트가 함께 쓴다).
// 요청 밀반입(CL+TE · 서로 다른 CL · 접힌 줄 · chunked 가 마지막이 아닌 TE), 머리 줄 문법, 시작 줄, 머리 상한, 구간 크기 줄을 소켓 없이 본다(nogpu).
#include "pch.h"

#include "Core/Base/CharUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Network/HTTP/HTTP1MessageHead.h"

#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @struct HTTP1MessageHeadTestAccess @brief `HTTP1MessageHead` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct HTTP1MessageHeadTestAccess
    {
        static const HTTP1MessageHead::Field* findField( const HTTP1MessageHead& self, string_view name )
        {
            for ( const HTTP1MessageHead::Field& field : self._listHeader )
            {
                if ( StringUtil::equals( field._name, name, TextCase::IgnoreCase ) )
                    return &field;
            }
            return nullptr;
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestHTTP1MessageHead )

using namespace sw;

namespace
{
    bool parseRequest( string_view head, HTTP1MessageHead& outValue )
    {
        return HTTP1MessageHead::parse( head, HTTPMessageType::Request, outValue );
    }
    bool parseResponse( string_view head, HTTP1MessageHead& outValue )
    {
        return HTTP1MessageHead::parse( head, HTTPMessageType::Response, outValue );
    }
} // namespace

/**
 * @brief [HTTP1MessageHeadTest] 몸 길이를 둘로 읽을 수 있는 머리는 요청 · 응답 모두 거절한다(RFC 9112 6.1 · 6.3)
 * @details 앞단(프록시)과 이 파서가 다른 길이를 고르면 뒤 요청이 몸에 숨어 들어온다. 이유 글이 남는지도 본다.
 */
SW_TEST_CASE( HTTP1MessageHeadTest, RejectsRequestSmugglingShapes )
{
    for ( const string_view headerLines : {
              string_view{ "Content-Length: 5\r\nTransfer-Encoding: chunked" },          // CL + TE
              string_view{ "Transfer-Encoding: chunked\r\nContent-Length: 0" },          // 순서를 바꿔도
              string_view{ "Content-Length: 5\r\nContent-Length: 6" },                   // 서로 다른 CL
              string_view{ "Content-Length: 5, 6" },                                     // 목록
              string_view{ "Content-Length: 5, 5" },                                     // 같은 값의 목록도 숫자가 아니다
              string_view{ "Content-Length: +5" },                                       // 부호
              string_view{ "Content-Length: 0x5" },                                      // 16 진
              string_view{ "Content-Length: 99999999999999999999" },                     // 자리 넘침
              string_view{ "Content-Length:" },                                          // 빈 값
              string_view{ "Transfer-Encoding: chunked, gzip" },                         // chunked 가 마지막이 아니다
              string_view{ "Transfer-Encoding: gzip" },                                  // chunked 가 없다
              string_view{ "Transfer-Encoding: gzip, chunked" },                         // 풀 수 없는 코딩이 겹쳤다
              string_view{ "Transfer-Encoding: chunked, chunked" },                      // chunked 두 번
              string_view{ "Transfer-Encoding: chunked\r\nTransfer-Encoding: chunked" }, // 두 줄은 한 목록이다
              string_view{ "Transfer-Encoding : chunked" },                              // 이름 뒤 공백(앞단은 다른 이름으로 본다)
              string_view{ "Content-Length: 1\r\n Transfer-Encoding: chunked" },         // 접힌 줄(obs-fold)
              string_view{ "Content-Length: 1\r\n\tX: y" },                              // 탭으로 접힌 줄
              string_view{ "X: a\nTransfer-Encoding: chunked" },                         // 홀로 선 LF
              string_view{ "X: a\rb" },                                                  // 홀로 선 CR
          } )
    {
        string request = "POST / HTTP/1.1\r\nHost: a.test\r\n";
        request.append( headerLines.data(), headerLines.size() );
        HTTP1MessageHead head;
        SW_EXPECT_TRUE_MSG( parseRequest( request, head ) == false, request.c_str() );
        SW_EXPECT_TRUE_MSG( head._pError != nullptr, request.c_str() );

        string response = "HTTP/1.1 200 OK\r\n";
        response.append( headerLines.data(), headerLines.size() );
        SW_EXPECT_TRUE_MSG( parseResponse( response, head ) == false, response.c_str() );
    }
}

/**
 * @brief [HTTP1MessageHeadTest] 받는 꼴: 같은 CL 의 반복, 대소문자가 다른 이름 · 코딩, 값 앞뒤 공백. 몸 길이는 요청이면 없음, 응답이면 닫힐 때까지가 기본이다
 */
SW_TEST_CASE( HTTP1MessageHeadTest, FramingFollowsTheHeaders )
{
    HTTP1MessageHead head;
    SW_REQUIRE_TRUE( parseRequest( "POST /token?x=1 HTTP/1.1\r\nHost: a.test\r\ncontent-length: 2\r\nCONTENT-LENGTH:2  ", head ) );
    SW_EXPECT_TRUE( head._framing == HTTPBodyFraming::ContentLength );
    SW_EXPECT_EQUAL( uint64( 2 ), head._contentLength );
    SW_EXPECT_TRUE( head._method == "POST" );
    SW_EXPECT_TRUE( head._target == "/token?x=1" );

    SW_REQUIRE_TRUE( parseRequest( "POST / HTTP/1.1\r\nhost: a.test\r\nTransfer-Encoding: Chunked", head ) );
    SW_EXPECT_TRUE( head._framing == HTTPBodyFraming::Chunked );
    SW_REQUIRE_TRUE( parseRequest( "GET / HTTP/1.0", head ) );
    SW_EXPECT_TRUE( head._framing == HTTPBodyFraming::None );

    SW_REQUIRE_TRUE( parseResponse( "HTTP/1.1 200 OK\r\nX-Note: \t keep inner  space \t", head ) );
    SW_EXPECT_TRUE( head._framing == HTTPBodyFraming::UntilClose );
    SW_EXPECT_EQUAL( 200, head._statusCode );
    const HTTP1MessageHead::Field* pNote = HTTP1MessageHeadTestAccess::findField( head, "x-note" );
    SW_REQUIRE_TRUE( pNote != nullptr );
    SW_EXPECT_TRUE( pNote->_value == "keep inner  space" );
    SW_EXPECT_TRUE( HTTP1MessageHeadTestAccess::findField( head, "Missing" ) == nullptr );

    // 204 · 304 · 1xx 는 머리가 무엇을 알려도 몸이 없다(RFC 9112 6.3 의 첫 규칙). 길이 모순은 그래도 거절한다.
    for ( const string_view noBody : { string_view{ "HTTP/1.1 204 No Content\r\nContent-Length: 7" }, string_view{ "HTTP/1.1 304 Not Modified" }, string_view{ "HTTP/1.1 100 Continue" } } )
    {
        SW_REQUIRE_TRUE( parseResponse( noBody, head ) );
        SW_EXPECT_TRUE( head._framing == HTTPBodyFraming::None );
    }
    SW_EXPECT_FALSE( parseResponse( "HTTP/1.1 204 No Content\r\nContent-Length: 1\r\nTransfer-Encoding: chunked", head ) );
}

/**
 * @brief [HTTP1MessageHeadTest] 시작 줄: 요청은 `토큰 SP /대상 SP HTTP/1.x`, 응답은 `HTTP/1.x SP 3 자리[ SP 이유]` 만 받는다
 */
SW_TEST_CASE( HTTP1MessageHeadTest, StartLineGrammar )
{
    HTTP1MessageHead head;
    for ( const string_view bad : { string_view{ "garbage" }, string_view{ "GET /" }, string_view{ "GET / HTTP/2.0" }, string_view{ "GET / HTTP/1.1 extra" },
                                    string_view{ "GET http://a.test/ HTTP/1.1" }, string_view{ "GET * HTTP/1.1" }, string_view{ "G(T / HTTP/1.1" },
                                    string_view{ "GET /a\x7F HTTP/1.1" }, string_view{ "GET  / HTTP/1.1" }, string_view{ " GET / HTTP/1.1" }, string_view{ "GET / http/1.1" } } )
    {
        SW_EXPECT_TRUE_MSG( parseRequest( bad, head ) == false, string( bad ).c_str() );
    }
    for ( const string_view bad : { string_view{ "HTTP/2 200 OK" }, string_view{ "HTTP/1.1 20 OK" }, string_view{ "HTTP/1.1 2000 OK" }, string_view{ "HTTP/1.1 099 Low" },
                                    string_view{ "HTTP/1.1 600 High" }, string_view{ "HTTP/1.2 200 OK" }, string_view{ "http/1.1 200 OK" }, string_view{ "HTTP/1.1 2x0 OK" },
                                    string_view{ "HTTP/1.1 200 O\rK" } } )
    {
        SW_EXPECT_TRUE_MSG( parseResponse( bad, head ) == false, string( bad ).c_str() );
    }
    SW_EXPECT_TRUE( parseResponse( "HTTP/1.0 200", head ) );
    SW_EXPECT_TRUE( parseRequest( "DELETE /x HTTP/1.1\r\nHost: a.test", head ) && head._method == "DELETE" ); // 방법을 받을지는 쓰는 쪽이 정한다

    constexpr char arrNulValue[] = "GET / HTTP/1.1\r\nX: a\0b"; // 글 리터럴 그대로면 NUL 에서 끊긴다
    for ( const string_view bad : {
              string_view{ "GET / HTTP/1.1\r\nNoColon" },
              string_view{ "GET / HTTP/1.1\r\n: empty" },
              string_view{ "GET / HTTP/1.1\r\nBad Name: x" },
              string_view{ arrNulValue, sizeof( arrNulValue ) - 1 }
    } )
    {
        SW_EXPECT_FALSE( parseRequest( bad, head ) );
    }
}

/**
 * @brief [HTTP1MessageHeadTest] HTTP/1.1 요청은 `호스트[:포트]` 꼴의 Host 가 꼭 한 줄 있어야 한다(RFC 9112 3.2). HTTP/1.0 · 응답은 없어도 된다
 * @details 두 줄이면 앞단과 이 서버가 서로 다른 Host 로 라우팅 · 검사할 수 있다.
 */
SW_TEST_CASE( HTTP1MessageHeadTest, RequestHostIsRequiredOnceAndWellFormed )
{
    HTTP1MessageHead head;
    for ( const string_view good : { string_view{ "GET / HTTP/1.1\r\nHost: a.test" }, string_view{ "GET / HTTP/1.1\r\nHOST: 127.0.0.1:9100" },
                                     string_view{ "GET / HTTP/1.1\r\nhost: [::1]:9100" }, string_view{ "GET / HTTP/1.1\r\nHost:  localhost \t" },
                                     string_view{ "GET / HTTP/1.0" } } )
    {
        SW_EXPECT_TRUE_MSG( parseRequest( good, head ), string( good ).c_str() );
    }
    for ( const string_view bad : {
              string_view{ "GET / HTTP/1.1" },                                 // 없다
              string_view{ "GET / HTTP/1.1\r\nX-Host: a.test" },               // 다른 이름
              string_view{ "GET / HTTP/1.1\r\nHost: a.test\r\nHost: b.test" }, // 두 줄
              string_view{ "GET / HTTP/1.1\r\nHost: a.test\r\nhost: a.test" }, // 같은 값이어도 두 줄
              string_view{ "GET / HTTP/1.1\r\nHost:" },                        // 빈 값
              string_view{ "GET / HTTP/1.1\r\nHost: user@a.test" },            // 사용자 정보
              string_view{ "GET / HTTP/1.1\r\nHost: a.test:99999" },           // 포트 범위 밖
              string_view{ "GET / HTTP/1.1\r\nHost: a.test:x" },               // 포트가 숫자가 아니다
              string_view{ "GET / HTTP/1.1\r\nHost: a test" },                 // 이름 글자가 아니다
              string_view{ "GET / HTTP/1.1\r\nHost: ::1" },                    // 대괄호 없는 IPv6
              string_view{ "GET / HTTP/1.0\r\nHost: a.test\r\nHost: b.test" }, // HTTP/1.0 도 두 줄은 거절
          } )
    {
        SW_EXPECT_TRUE_MSG( parseRequest( bad, head ) == false, string( bad ).c_str() );
        SW_EXPECT_TRUE_MSG( head._pError != nullptr, string( bad ).c_str() );
    }
    SW_EXPECT_TRUE( parseResponse( "HTTP/1.1 200 OK\r\nHost: a.test\r\nHost: b.test", head ) ); // 응답의 Host 는 뜻이 없다
}

/**
 * @brief [HTTP1MessageHeadTest] 머리 상한은 빈 줄을 찾기 전에도 · 찾은 뒤에도 본다(빈 줄 포함 길이)
 */
SW_TEST_CASE( HTTP1MessageHeadTest, HeadLimitIsCheckedBeforeAndAfterTheEnd )
{
    size_t headBytes = 0;
    SW_EXPECT_TRUE( HTTP1MessageHead::findEnd( "GET / HTTP/1.1\r\nHost: a", 64, headBytes ) == StreamParseResult::NeedMore );
    SW_REQUIRE_TRUE( HTTP1MessageHead::findEnd( "GET / HTTP/1.1\r\n\r\nbody", 64, headBytes ) == StreamParseResult::Complete );
    SW_EXPECT_EQUAL( size_t( 14 ), headBytes );
    SW_EXPECT_TRUE( HTTP1MessageHead::findEnd( "GET / HTTP/1.1\r\n\r\n", 18, headBytes ) == StreamParseResult::Complete );
    SW_EXPECT_TRUE( HTTP1MessageHead::findEnd( "GET / HTTP/1.1\r\n\r\n", 17, headBytes ) == StreamParseResult::Failed ); // 한 번에 다 와도
    const string fill( 65, 'a' );
    SW_EXPECT_TRUE( HTTP1MessageHead::findEnd( fill, 64, headBytes ) == StreamParseResult::Failed ); // 빈 줄 없이 넘쳤다
}

/**
 * @brief [HTTP1MessageHeadTest] 구간 크기 줄은 16 진 1 ~ 15 자리 뒤에 끝이나 `;확장` 만 온다(공백 · 부호 · 홀로 선 CR/LF 거절)
 */
SW_TEST_CASE( HTTP1MessageHeadTest, ChunkSizeLineIsStrict )
{
    uint64 size = 0;
    SW_REQUIRE_TRUE( HTTP1MessageHead::parseChunkSize( "1a", size ) );
    SW_EXPECT_EQUAL( uint64( 26 ), size );
    SW_REQUIRE_TRUE( HTTP1MessageHead::parseChunkSize( "5;name=value", size ) );
    SW_EXPECT_EQUAL( uint64( 5 ), size );
    SW_REQUIRE_TRUE( HTTP1MessageHead::parseChunkSize( "0", size ) );
    SW_EXPECT_EQUAL( uint64( 0 ), size );
    for ( const string_view bad : { string_view{ "" }, string_view{ "zz" }, string_view{ "5 " }, string_view{ " 5" }, string_view{ "-5" }, string_view{ "+5" },
                                    string_view{ "5 ;x" }, string_view{ "1000000000000000" }, string_view{ "5;x\ny" }, string_view{ "5;x\rz" } } )
    {
        SW_EXPECT_TRUE_MSG( HTTP1MessageHead::parseChunkSize( bad, size ) == false, string( bad ).c_str() );
    }
}

/**
 * @brief [HTTP1MessageHeadTest] 상태 코드는 숫자 세 자리 100 ~ 599 만 받는다(HTTP/2 `:status` 도 같은 함수)
 * @details HTTP/2 가 `:status` 를 정수 읽기로 받을 때는 "0" 이 응답 없음(`HTTPResponseType::TransportFailed`)으로, "-1" 이 거절로 읽혔다.
 */
SW_TEST_CASE( HTTP1MessageHeadTest, StatusCodeIsThreeDigitsInRange )
{
    int32 status = 0;
    SW_REQUIRE_TRUE( HTTP1MessageHead::parseStatusCode( "204", status ) );
    SW_EXPECT_EQUAL( 204, status );
    SW_REQUIRE_TRUE( HTTP1MessageHead::parseStatusCode( "100", status ) );
    SW_REQUIRE_TRUE( HTTP1MessageHead::parseStatusCode( "599", status ) );
    SW_EXPECT_EQUAL( 599, status );
    for ( const string_view bad : { string_view{ "" }, string_view{ "0" }, string_view{ "000" }, string_view{ "-1" }, string_view{ "-12" }, string_view{ "+20" },
                                    string_view{ "20" }, string_view{ "2000" }, string_view{ "099" }, string_view{ "600" }, string_view{ "2x0" }, string_view{ " 200" } } )
    {
        SW_EXPECT_TRUE_MSG( HTTP1MessageHead::parseStatusCode( bad, status ) == false, string( bad ).c_str() );
    }
    SW_EXPECT_EQUAL( 599, status ); // 실패는 출력을 바꾸지 않는다
}

SW_TEST_FILE_END()
