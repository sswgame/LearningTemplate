/**
 * @file HTTPMessageParser.h
 * @brief 최소 HTTP/1.1 타입을 정의합니다.
 * @details 요청, 응답, 머리, URL, 폼과 쿼리 글, 증분 메시지 파서가 있다. 엔진의 HTTP/1.1 메시지 파서는 이것 하나다.
 *          바깥 HTTPS 호출(외부 로그인 제공자 · 영수증 검증 · 푸시), 개발 전용 평문 GET(`PlainHTTPClient`),
 *          서버(`HTTPServer` 위의 루프백 리다이렉트 · 운영 엔드포인트)가 함께 쓴다. 게임 서비스 통신은 `Online/Service` 의 프레임 프로토콜을 쓴다.
 *
 *          - 연결 하나에 요청 하나(`Connection: close`)만 처리한다. 연결 유지, 파이프라인, 리다이렉트, 압축 응답, 1xx 응답은 지원하지 않는다.
 *            몸은 `Content-Length` 나 chunked 로 읽고, 둘 다 없으면 연결이 닫힐 때까지 읽는다.
 *          - 머리 이름은 대소문자를 가리지 않고 찾는다. 머리 · 트레일러는 `reset` 의 머리 상한, 몸은 몸 상한, 받은 원시 바이트는 머리 + 몸 × 2 까지이고 넘으면 실패한다. */
#pragma once
#include "Core/Base/AsyncLoadState.h"
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/SecretBuffer.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Net/Network/HTTP1MessageHead.h"
#include "Engine/Net/Network/SecureURL.h"
#include "Engine/Net/Network/StreamParseResult.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    ENUM()
    enum class HTTPMethod : uint8
    {
        Get = 0,
        Post
    };

    SW_API const utf8* toString( HTTPMethod method );
} // namespace sw

namespace sw
{
    /**
     * @brief 머리 하나입니다. 쿼리나 폼의 이름과 값 한 쌍으로도 씁니다.
     * @details 값에 자격(`Authorization` 토큰 · 쿠키 · 폼의 `client_secret` · 받은 리다이렉트 코드)이 실리므로 사라지거나 덮일 때 두 글을 지운다.
     *          요청 · 응답 · 파서 · HPACK 표가 모두 이 형식으로 들므로 쓰는 곳마다 지우기를 기억하지 않는다.
     */
    struct SW_API HTTPHeader
    {
        string _name{};
        string _value{};

        HTTPHeader()                    = default;
        HTTPHeader( const HTTPHeader& ) = default;
        HTTPHeader( HTTPHeader&& )      = default; // 짧은 글은 옮겨도 원본에 남는다 — 원본이 사라질 때 지운다
        HTTPHeader& operator=( const HTTPHeader& other );
        HTTPHeader& operator=( HTTPHeader&& other ) noexcept;
        ~HTTPHeader();

        /**
         * @brief 머리 줄로 쓸 수 있으면 true 입니다: 이름은 RFC 9110 token, 값에 CR · LF · NUL 이 없다.
         * @details 칸이 열려 있고 같은 형식이 폼 쌍으로도 쓰이므로(폼 값은 퍼센트 인코딩돼 줄바꿈이 들어가도 된다) 만들 때가 아니라 머리로 쓰는 두 `write` 가 본다.
         *          토큰 · 영수증처럼 바깥에서 온 값이 실리는 자리라, 걸러 내지 않으면 다른 머리나 두 번째 요청이 끼어든다.
         */
        [[nodiscard]] bool isWritable() const;
        /** @brief `Authorization: Bearer <token>` 머리입니다. 값을 머리 글에 바로 써 스택 사본을 두지 않는다. */
        static HTTPHeader makeBearerAuthorization( string_view token );
        /** @brief 머리 목록에서 이름으로 찾습니다. 대소문자는 가리지 않습니다(RFC 9110 5.1). */
        static const HTTPHeader* find( const vector<HTTPHeader>& listHeader, string_view name );
        /** @brief 쌍 목록을 `이름=값&…`(application/x-www-form-urlencoded, 쿼리)으로 @p outBytes 에 씁니다. 폼에 코드 · 검증자 · 어서션이 실리므로 지우는 버퍼에 바로 쓴다. */
        static void encodeForm( const vector<HTTPHeader>& listPair, SecretBuffer& outBytes );
        /** @brief `이름=값&…` 을 쌍 목록으로 풉니다(`+` 는 공백). 틀린 퍼센트 인코딩이 있으면 false 입니다. */
        [[nodiscard]] static bool decodeForm( string_view text, vector<HTTPHeader>& outListPair );
    };
} // namespace sw

namespace sw
{
    /** @brief HTTP 상한 값들입니다. */
    struct HTTPConstant
    {
        static constexpr int32    kMaxHeaderBytes               = 16 * 1024;
        static constexpr int32    kDefaultMaxBodyBytes          = static_cast<int32>( constant::memory::kBytesPerMegabyte );
        static constexpr Duration kDefaultTimeout               = Duration::fromSeconds( 10 );
        static constexpr int32    kStatusOk                     = 200;
        static constexpr int32    kStatusBadRequest             = 400;
        static constexpr int32    kStatusUnauthorized           = 401;
        static constexpr int32    kStatusForbidden              = 403;
        static constexpr int32    kStatusNotFound               = 404;
        static constexpr int32    kStatusMethodNotAllowed       = 405;
        static constexpr int32    kStatusRequestTimeout         = 408;
        static constexpr int32    kStatusGone                   = 410;
        static constexpr int32    kStatusContentTooLarge        = 413;
        static constexpr int32    kStatusMisdirectedRequest     = 421; ///< 이 서버가 답하지 않는 출처(Host)다(RFC 9110 15.5.20)
        static constexpr int32    kStatusTooEarly               = 425;
        static constexpr int32    kStatusHeaderTooLarge         = 431;
        static constexpr int32    kStatusServiceUnavailable     = 503;
        static constexpr int32    kStatusMultipleChoices        = 300; ///< 이 값 앞까지(2xx)가 성공이다
        static constexpr int32    kStatusTooManyRequests        = 429;
        static constexpr int32    kStatusServerError            = 500;                            ///< 이 값과 그 위(5xx)
        static constexpr int64    kMaxRetryAfterSeconds         = constant::time::kSecondsPerDay; ///< `Retry-After` 를 믿는 상한(하루)
        static constexpr int32    kDefaultMaxConcurrentRequests = 32;                             ///< 프로토콜을 협상하는 클라이언트 — 서버가 HTTP/1.1 을 고르면 요청마다 연결이다
        static constexpr int32    kHTTP2MaxConcurrentRequests   = 256;                            ///< HTTP/2 만 받는 클라이언트 — 연결 하나에 스트림을 겹친다
    };

    /** @brief HTTP 클라이언트 설정입니다. */
    struct HTTPClientDesc
    {
        int32 _maxResponseBodyBytes{ HTTPConstant::kDefaultMaxBodyBytes };
        int32 _maxConcurrentRequests{ HTTPConstant::kDefaultMaxConcurrentRequests }; ///< 넘으면 바로 전송 실패(쌓지 않는다)
    };
} // namespace sw

namespace sw
{
    /** @brief 응답의 갈래입니다(`HTTPClientResponse::getKind`). 공급자는 이 위에 자기 뜻만 얹는다 — 상태 코드의 범위를 다시 가르지 않는다. */
    ENUM()
    enum class HTTPResponseKind : uint8
    {
        TransportFailed = 0, ///< 응답을 받지 못했다(연결 · TLS · 시한 · 상한)
        Success,             ///< 2xx
        Denied,              ///< 401 · 403 — 우리 자격이 거절됐다
        NotFound,            ///< 404
        Gone,                ///< 410
        RateLimited,         ///< 429
        RetryLater,          ///< 408 · 425. 서버가 이번 요청을 처리하지 않았고 같은 요청을 다시 보내면 된다(RFC 9110 15.5.9, RFC 8470 5.2)
        ServerError,         ///< 5xx
        Unexpected,          ///< 1xx · 3xx. 요청에 대한 판단이 없다. 클라이언트가 리다이렉트를 따라가지 않으므로 주소나 중간 장비의 상태다
        Refused              ///< 그 밖의 4xx. 요청이 거절됐고 다시 보내도 같다
    };

    /** @brief 받은 응답 하나입니다. 전송이 실패하면(연결, TLS, 시한, 상한) 갈래가 `TransportFailed` 이고 상태 코드는 0 입니다. */
    struct SW_API HTTPClientResponse
    {
        vector<HTTPHeader> _listHeader{};
        SecretBuffer       _bodyBytes{}; ///< 토큰 응답(OAuth 액세스 토큰 · 서비스 계정 토큰)이 실린다. 응답이 사라질 때 지워지고 복사되지 않는다
        uint64             _requestID{ 0 };

        /** @brief 상태 줄을 받았습니다(HTTP 클라이언트가 부른다). */
        void setStatusCode( int32 statusCode ) { _statusCode = statusCode; }
        /** @brief 응답 없이 끝났습니다(HTTP 클라이언트가 부른다). */
        void setTransportFailed( string_view failureText )
        {
            _failureText = string( failureText );
            _statusCode  = 0;
        }
        /** @brief 응답 없이 끝난 요청 @p requestID 의 응답입니다(HTTP/1.1 · HTTP/2 경로가 함께 쓴다). */
        [[nodiscard]] static HTTPClientResponse makeTransportFailed( uint64 requestID, string_view failureText )
        {
            HTTPClientResponse response;
            response._requestID = requestID;
            response.setTransportFailed( failureText );
            return response;
        }

        HTTPResponseKind getKind() const;
        bool             isSuccess() const { return getKind() == HTTPResponseKind::Success; }
        /** @brief 나중에 다시 보내면 될 수 있는 실패입니다 — 전송 실패 · 408 · 425 · 429 · 5xx. 공급자마다 이 목록을 손으로 적지 않는다. */
        bool isTransientFailure() const;
        /**
         * @brief 서버가 기다리라고 한 시간(`Retry-After`)입니다. 없거나 읽지 못하면 0 이고, 지난 날짜도 0 이다.
         * @details 초(`120`)와 HTTP 날짜(`Fri, 31 Dec 1999 23:59:59 GMT`) 두 꼴을 모두 읽는다(RFC 9110 10.2.3) — 초만 읽으면 날짜로 답하는 서버(CDN)를 곧바로 다시 친다.
         */
        Duration getRetryAfter( UnixMilliseconds now ) const;
        /** @brief 로그에 적을 상태 코드입니다(0 이면 응답이 없다). 가르는 데는 `getKind` 를 쓴다. */
        int32         getStatusCode() const { return _statusCode; }
        const string& getFailureText() const { return _failureText; }

        const HTTPHeader* findHeader( string_view name ) const;
        string_view       getBodyText() const { return _bodyBytes.view(); }

        /** @brief HTTP 날짜(IMF-fixdate, `Sun, 06 Nov 1994 08:49:37 GMT`)를 유닉스 시각(밀리초)으로 읽습니다. 꼴이 다르면 비어 있습니다. */
        [[nodiscard]] static optional<int64> parseDate( string_view text );

    private:
        string _failureText{};
        int32  _statusCode{ 0 };
    };
} // namespace sw

namespace sw
{
    /** @brief 서버가 받은 요청 하나입니다. 루프백 리다이렉트와 테스트 서버가 씁니다. */
    struct SW_API HTTPServerRequest
    {
        vector<HTTPHeader> _listHeader{};
        vector<HTTPHeader> _listQuery{}; ///< 경로 뒤 `?` 의 이름 = 값(퍼센트 풀림)
        SecretBuffer       _bodyBytes{}; ///< 파서가 받은 몸을 그대로 옮긴다(폼에 비밀이 실릴 수 있다)
        string             _path{};      ///< `?` 앞(퍼센트 그대로)
        HTTPMethod         _method{ HTTPMethod::Get };

        const HTTPHeader* findHeader( string_view name ) const;
        const HTTPHeader* findQuery( string_view name ) const;
        string_view       getBodyText() const { return _bodyBytes.view(); }
    };
} // namespace sw

namespace sw
{
    /** @brief 서버가 돌려줄 응답입니다. */
    struct SW_API HTTPServerResponse
    {
        vector<HTTPHeader> _listHeader{}; ///< `Content-Length` · `Connection` 은 서버가 붙인다(목록의 같은 이름과 `Host` · `Transfer-Encoding` 은 쓰지 않는다)
        vector<uint8>      _bodyBytes{};
        int32              _statusCode{ HTTPConstant::kStatusOk };

        /** @brief 상태 줄 · 머리 · 본문을 씁니다. 쓸 수 없는 머리(`HTTPHeader::isWritable`)가 있으면 아무것도 쓰지 않고 false 입니다. */
        [[nodiscard]] static bool write( const HTTPServerResponse& response, vector<uint8>& outBytes );
    };
} // namespace sw

namespace sw
{
    /** @brief 요청이 받아들이는 HTTP 프로토콜입니다(`HTTPClientRequest::_protocolMode`). 제공자를 소유하는 묶음(`OwnedHTTPClient`)도 같은 값으로 TLS 를 등록한다. */
    ENUM()
    enum class HTTPProtocolMode : uint8
    {
        Negotiated = 0, ///< TLS 의 ALPN 이 고른 것을 쓴다. 서버가 `h2` 를 고르면 HTTP/2, 고르지 않으면 HTTP/1.1 이다
        RequireHTTP2    ///< `h2` 가 협상되지 않으면 보내지 않고 전송 실패다(HTTP/2 만 받는 APNs). 평문 주소도 전송 실패다
    };

    /** @brief 나가는 요청 하나입니다. */
    struct SW_API HTTPClientRequest
    {
        vector<HTTPHeader> _listHeader{}; ///< `Host`, `Content-Length`, `Connection` 은 클라이언트가 붙인다
        SecretBuffer       _bodyBytes{};  ///< 폼 · 어서션 · 키가 실린다. 요청은 복사되지 않는다(옮기기만)
        SecureURL          _url{};        ///< `https://` 만(개발 빌드는 루프백의 `http://` 도). 비면 클라이언트가 보내지 않는다
        Duration           _timeout{ HTTPConstant::kDefaultTimeout };
        HTTPMethod         _method{ HTTPMethod::Get };
        HTTPProtocolMode   _protocolMode{ HTTPProtocolMode::Negotiated };

        /**
         * @brief 주소(`HTTPAddress::isWritable`)와 머리(`HTTPHeader::isWritable`)가 줄 주입 꼴이 아니면 true 입니다.
         * @details HTTP/1.1 쓰기(`write`)와 HTTP/2 부호화가 같은 판정을 쓴다. HTTP/2 는 길이로 끊어 줄 주입이 틀을 깨지는 않지만, 값의 NUL · CR · LF 는 보내면 안 되는
         *          잘못된 메시지다(RFC 9113 8.2.1, https://www.rfc-editor.org/rfc/rfc9113#section-8.2.1). 뒤에서 HTTP/1.1 로 넘기는 중간 장치에서 요청 밀반입이 된다.
         */
        [[nodiscard]] static bool isWritable( const HTTPClientRequest& request, const HTTPAddress& url );
        /**
         * @brief 요청 줄 · 머리 · 본문을 씁니다. 머리와 본문에 키 · 토큰이 실리므로 늘릴 때마다 옛 블록을 지우는 버퍼에 쓴다.
         * @return 쓸 수 없는 꼴(`isWritable`)이면 아무것도 쓰지 않고 false 입니다.
         */
        [[nodiscard]] static bool write( const HTTPClientRequest& request, const HTTPAddress& url, SecretBuffer& outBytes );
    };
} // namespace sw

namespace sw
{
    /**
     * @class HTTPMessageParser
     * @brief 증분 HTTP/1.1 메시지 파서입니다.
     * @details 바이트를 넣으면 머리와 몸을 모은다. 머리 문법과 몸 길이 규칙(요청 밀반입 거절)은 `HTTP1MessageHead` 가 정하고,
     *          몸은 그 결과대로 Content-Length, chunked, 연결이 닫힐 때까지 중 하나로 읽는다.
     */
    class SW_API HTTPMessageParser
    {
    public:
        HTTPMessageParser();

        /**
         * @param maxBodyBytes 몸 상한(0 이면 몸을 받지 않는다)
         * @param maxHeadBytes 시작 줄 + 머리(빈 줄까지) 상한이고, chunked 트레일러 합에도 같은 상한이다. 받은 원시 바이트는 `maxHeadBytes + 2 × maxBodyBytes` 까지다(작은 청크로 메모리를 채우지 못하게)
         */
        void reset( HTTPMessageKind kind, int64 maxBodyBytes, int64 maxHeadBytes = HTTPConstant::kMaxHeaderBytes );
        /** @brief 받은 바이트를 넣습니다. 완료나 실패 뒤의 바이트는 버립니다. */
        StreamParseResult append( const uint8* pData, size_t size );
        /** @brief 연결이 닫혔음을 알립니다. 길이가 없는 응답 몸이면 여기서 끝납니다. */
        StreamParseResult finishOnClose();
        /** @brief 끝난 요청을 @p outRequest 로 옮깁니다(대상은 경로 · 쿼리로 나눈다). 쿼리의 퍼센트 인코딩이 틀리면 false 입니다. */
        [[nodiscard]] bool takeRequest( HTTPServerRequest& outRequest );

        StreamParseResult getState() const { return _state; }
        const string&     getFailureText() const { return _failureText; }
        /** @brief 실패한 요청에 서버가 돌려줄 상태 코드입니다(431 머리 · 트레일러 상한, 413 몸 · 원시 바이트 상한, 405 받지 않는 방법, 그 밖 400). */
        int32                     getFailureStatus() const { return _failureStatus; }
        int32                     getStatusCode() const { return _statusCode; }
        HTTPMethod                getMethod() const { return _method; }
        const string&             getTarget() const { return _target; }
        const vector<HTTPHeader>& getHeaders() const { return _listHeader; }
        vector<HTTPHeader>&       getHeaders() { return _listHeader; } // 끝난 응답의 머리를 옮겨 가는 쪽이 쓴다(`getBody` 와 같다)
        SecretBuffer&             getBody() { return _bodyBytes; }

    private:
        ENUM()
        enum class Phase : uint8
        {
            Head = 0,
            FixedBody,
            ChunkSize,
            ChunkData,
            ChunkDataEnd,
            Trailer,
            UntilClose,
            Done
        };

        StreamParseResult fail( const utf8* pReason, int32 failureStatus = HTTPConstant::kStatusBadRequest );
        /** @brief 공용 파서가 읽은 머리를 이 파서의 칸으로 옮기고 몸 단계를 정합니다. 받지 않는 방법 · 긴 대상 · 상한 넘는 길이는 실패를 남기고 false 다. */
        [[nodiscard]] bool takeHead( const HTTP1MessageHead& head );
        /** @brief 버퍼에서 읽을 수 있는 데까지 단계를 넘깁니다. 단계마다 짧은 분기이고, 긴 단계는 아래 함수로 나눴습니다. */
        StreamParseResult advance();
        /**
         * @brief 머리를 끝까지 받았으면 읽고 몸을 읽는 방식(청크, 길이, 닫힐 때까지)을 정합니다.
         * @details 아래 단계 함수는 모두 같은 계약입니다. 다음 단계로 넘어갔으면 true, 데이터가 더 필요하거나 실패했으면 false 입니다.
         *          실패는 `fail` 이 상태에 남깁니다.
         */
        bool advanceHead();
        /** @brief 남은 몸 바이트를 버퍼에서 옮깁니다. 다 받으면 @p nextPhase 로 넘어갑니다. 고정 길이 몸과 청크 데이터가 같이 씁니다. */
        bool takeBodyBytes( Phase nextPhase );
        /** @brief 청크 크기 줄을 읽습니다. 크기 0 이면 트레일러로 넘어갑니다. */
        bool advanceChunkSize();

    private:
        vector<HTTPHeader> _listHeader;
        SecretBuffer       _buffer; ///< 아직 해석하지 않은 바이트. 앞을 덜 때 밀려 빈 꼬리를 지운다(머리 · 몸에 토큰이 실린다)
        SecretBuffer       _bodyBytes;
        string             _target;
        string             _failureText;
        int64              _remainingBytes;
        int64              _maxBodyBytes;
        int64              _maxHeadBytes;
        int64              _rawBytes;     ///< 지금까지 받은 바이트(원시 상한)
        int64              _trailerBytes; ///< 지금까지 읽은 트레일러 바이트(머리 상한)
        int32              _statusCode;
        int32              _failureStatus;
        HTTPMethod         _method;
        HTTPMessageKind    _kind;
        StreamParseResult  _state;
        Phase              _phase;
    };
} // namespace sw
