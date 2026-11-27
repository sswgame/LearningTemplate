/**
 * @file HTTPTypes.h
 * @brief 최소 HTTP/1.1 타입을 정의합니다.
 * @details 요청, 응답, 머리, URL, 폼과 쿼리 글, 증분 메시지 파서가 있다.
 *          외부 로그인 제공자(JWKS, 토큰, 프로필 API)와 영수증 검증과 푸시가 쓰는 바깥 HTTPS 호출에 쓴다.
 *          PC 외부 로그인의 루프백 리다이렉트를 받을 때도 쓴다.
 *          게임 서비스 통신은 이것을 쓰지 않고 `Online/Service` 의 프레임 프로토콜을 쓴다.
 *
 *          - 연결 하나에 요청 하나(`Connection: close`)만 처리한다. 연결 유지, 파이프라인, 리다이렉트, 압축 응답은 지원하지 않는다.
 *            몸은 `Content-Length` 나 chunked 로 읽고, 둘 다 없으면 연결이 닫힐 때까지 읽는다.
 *          - 머리 이름은 대소문자를 가리지 않고 찾는다. 상한(머리 16 KiB, 몸은 설정값)을 넘으면 파서가 실패한다.
 *          - 호스트는 IPv4 글자나 `localhost` 만 쓸 수 있다. Core 주소에 이름 해석이 없기 때문이며, 실제 제공자 호스트 이름은 후보 절(`Candidates-network.md`)에 있다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Constants.h"
#include "Core/Foundation/Expected.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/Types.h"
#include "Core/Time/TimePoint.h"

#include "GameFramework/GameFrameworkExports.h"

namespace sw
{
    enum class HTTPMethod : uint8
    {
        Get = 0,
        Post
    };

    SW_GF_API const utf8* toString( HTTPMethod method );
} // namespace sw

namespace sw
{
    /** @brief 머리 하나입니다. 쿼리나 폼의 이름과 값 한 쌍으로도 씁니다. */
    struct SW_GF_API HTTPHeader
    {
        string _name{};
        string _value{};

        /** @brief 머리 목록에서 이름으로 찾습니다. 대소문자는 가립니다. */
        static const HTTPHeader* find( const vector<HTTPHeader>& listHeader, string_view name );
    };
} // namespace sw

namespace sw
{
    /** @brief HTTP 상한 값들입니다. */
    struct HTTPConstant
    {
        static constexpr int32 kMaxHeaderBytes               = 16 * 1024;
        static constexpr int32 kDefaultMaxBodyBytes          = static_cast<int32>( constant::memory::kBytesPerMegabyte );
        static constexpr int64 kDefaultTimeoutMs             = 10000;
        static constexpr int32 kStatusOk                     = 200;
        static constexpr int32 kStatusUnauthorized           = 401;
        static constexpr int32 kStatusForbidden              = 403;
        static constexpr int32 kStatusNotFound               = 404;
        static constexpr int32 kStatusGone                   = 410;
        static constexpr int32 kStatusMultipleChoices        = 300; ///< 이 값 앞까지(2xx)가 성공이다
        static constexpr int32 kStatusTooManyRequests        = 429;
        static constexpr int32 kStatusServerError            = 500;          ///< 이 값과 그 위(5xx)
        static constexpr int64 kMaxRetryAfterSeconds         = 24 * 60 * 60; ///< `Retry-After` 를 믿는 상한(하루)
        static constexpr int32 kDefaultMaxConcurrentRequests = 32;           ///< HTTP/1.1 클라이언트 — 요청마다 연결이다
        static constexpr int32 kHTTP2MaxConcurrentRequests   = 256;          ///< HTTP/2 클라이언트 — 연결 하나에 스트림을 겹친다
    };

    /** @brief HTTP 클라이언트 설정입니다(HTTP/1.1 · HTTP/2 클라이언트가 함께 쓴다). */
    struct HTTPClientConfig
    {
        int32 _maxResponseBodyBytes{ HTTPConstant::kDefaultMaxBodyBytes };
        int32 _maxConcurrentRequests{ HTTPConstant::kDefaultMaxConcurrentRequests }; ///< 넘으면 바로 전송 실패(쌓지 않는다)
    };
} // namespace sw

namespace sw
{
    /** @brief 응답의 갈래입니다(`HTTPClientResponse::getKind`). 공급자는 이 위에 자기 뜻만 얹는다 — 상태 코드의 범위를 다시 가르지 않는다. */
    enum class HTTPResponseKind : uint8
    {
        TransportFailed = 0, ///< 응답을 받지 못했다(연결 · TLS · 시한 · 상한)
        Success,             ///< 2xx
        Denied,              ///< 401 · 403 — 우리 자격이 거절됐다
        NotFound,            ///< 404
        Gone,                ///< 410
        RateLimited,         ///< 429
        ServerError,         ///< 5xx
        Refused              ///< 그 밖(1xx · 3xx · 나머지 4xx) — 다시 보내도 같다
    };

    /** @brief 받은 응답 하나입니다. 전송이 실패하면(연결, TLS, 시한, 상한) 갈래가 `TransportFailed` 이고 상태 코드는 0 입니다. */
    struct SW_GF_API HTTPClientResponse
    {
        vector<HTTPHeader> _listHeader{};
        vector<uint8>      _bodyBytes{};
        uint64             _requestID{ 0 };

        /** @brief 상태 줄을 받았습니다(HTTP 클라이언트가 부른다). */
        void setStatusCode( int32 statusCode ) { _statusCode = statusCode; }
        /** @brief 응답 없이 끝났습니다(HTTP 클라이언트가 부른다). */
        void setTransportFailed( string_view failureText )
        {
            _failureText = string( failureText );
            _statusCode  = 0;
        }

        HTTPResponseKind getKind() const;
        bool             isSuccess() const { return getKind() == HTTPResponseKind::Success; }
        /** @brief 나중에 다시 보내면 될 수 있는 실패입니다 — 전송 실패 · 429 · 5xx. 공급자마다 이 셋을 손으로 적지 않는다. */
        bool isTransientFailure() const;
        /**
         * @brief 서버가 기다리라고 한 시간(`Retry-After`, 밀리초)입니다. 없거나 읽지 못하면 0 이고, 지난 날짜도 0 이다.
         * @details 초(`120`)와 HTTP 날짜(`Fri, 31 Dec 1999 23:59:59 GMT`) 두 꼴을 모두 읽는다(RFC 9110 10.2.3) — 초만 읽으면 날짜로 답하는 서버(CDN)를 곧바로 다시 친다.
         */
        int64 getRetryAfterMs( UnixMilliseconds nowMs ) const;
        /** @brief 로그에 적을 상태 코드입니다(0 이면 응답이 없다). 가르는 데는 `getKind` 를 쓴다. */
        int32         getStatusCode() const { return _statusCode; }
        const string& getFailureText() const { return _failureText; }

        const HTTPHeader* findHeader( string_view name ) const;
        string_view       getBodyText() const { return string_view( reinterpret_cast<const utf8*>( _bodyBytes.data() ), _bodyBytes.size() ); }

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
    struct SW_GF_API HTTPServerRequest
    {
        vector<HTTPHeader> _listHeader{};
        vector<HTTPHeader> _listQuery{}; ///< 경로 뒤 `?` 의 이름 = 값(퍼센트 풀림)
        vector<uint8>      _bodyBytes{};
        string             _path{}; ///< `?` 앞(퍼센트 그대로)
        HTTPMethod         _method{ HTTPMethod::Get };

        const HTTPHeader* findHeader( string_view name ) const;
        const HTTPHeader* findQuery( string_view name ) const;
        string_view       getBodyText() const { return string_view( reinterpret_cast<const utf8*>( _bodyBytes.data() ), _bodyBytes.size() ); }
    };
} // namespace sw

namespace sw
{
    /** @brief 서버가 돌려줄 응답입니다. */
    struct SW_GF_API HTTPServerResponse
    {
        vector<HTTPHeader> _listHeader{}; ///< `Content-Length` · `Connection` 은 서버가 붙인다
        vector<uint8>      _bodyBytes{};
        int32              _statusCode{ HTTPConstant::kStatusOk };
        uint8              _bChunked{ SW_FALSE }; ///< 본문을 chunked 로 보낸다(받는 쪽 chunked 해석을 테스트할 때 쓴다)

        static void write( const HTTPServerResponse& response, vector<uint8>& outBytes );

        static const utf8* getReasonPhrase( int32 statusCode );
    };
} // namespace sw

namespace sw
{
    /** @brief 나눈 URL 입니다. */
    struct SW_GF_API HTTPAddress
    {
        static constexpr uint16 kDefaultHTTPPort  = 80;
        static constexpr uint16 kDefaultHTTPSPort = 443;

        string _host{};        ///< 이름 · IPv4 · 대괄호 없는 IPv6(TLS 서버 이름 · 주소 풀이가 그대로 쓴다). 머리에 쓸 때는 `makeAuthority`
        string _target{ "/" }; ///< 경로 + 쿼리(요청 줄에 그대로)
        uint16 _port{ 0 };
        uint8  _bSecure{ SW_FALSE };

        /**
         * @brief `http(s)://호스트[:포트][/경로][?쿼리]` 를 나눕니다. 사용자 정보, 조각(`#`), 빈 호스트, 틀린 포트가 있으면 false 입니다.
         * @details IPv6 호스트는 대괄호로 감싼다(`https://[2001:db8::1]:8443/`, RFC 3986) — 대괄호 없는 쌍점 여럿 · 닫지 않은 대괄호 · IPv6 가 아닌 대괄호 글은 false 다.
         */
        [[nodiscard]] static bool parse( string_view url, HTTPAddress& outAddress );
        /** @brief `Host` · `:authority` 머리의 글입니다 — IPv6 는 대괄호로 감싸고, 그 방식의 기본 포트면 포트를 뺍니다. */
        [[nodiscard]] string makeAuthority() const;
    };

    /**
     * @class SecureURL
     * @brief 외부 제공자(영수증 · 푸시 · 텔레메트리)에 닿는 주소입니다. `parse` 는 `https://` 만 받습니다.
     * @details 비밀(서명 어서션 · 액세스 토큰 · 출판사 키)을 싣는 요청의 주소라, 설정 글 하나가 `http://` 여도 평문으로 나가지 않게 형식으로 막는다.
     *          평문은 개발 빌드가 설정 글을 읽을 때(`parseFromConfig`) 루프백 호스트만 받는다. 그 길은 `SW_DEV_ONLY_FUNCTION` 을 거치므로 배포 빌드에는 없다.
     */
    class SW_GF_API SecureURL
    {
    public:
        /** @brief `https://` 주소면 그 값입니다. `http://` 와 틀린 주소는 오류입니다(대상은 @p url). */
        [[nodiscard]] static expected<SecureURL> parse( string_view url );
        /**
         * @brief 설정 · 서비스 계정 파일의 주소 글을 읽습니다. 배포 빌드는 `parse` 와 같습니다.
         * @details 개발 빌드는 루프백 호스트(`127.0.0.1` · `::1` · `localhost`)의 `http://` 도 받는다(테스트 · 자동화 세션의 평문 가짜 서버). 같은 기계 밖으로 나가지 않는 주소라 길목에서 엿볼 수 없다.
         */
        [[nodiscard]] static expected<SecureURL> parseFromConfig( string_view url );

        /** @brief 빈 주소입니다(요청을 채우기 전). HTTP 클라이언트는 빈 주소의 요청을 보내지 않고 전송 실패로 끝냅니다. */
        SecureURL() = default;

        /**
         * @brief 이 주소와 방식 · 호스트 · 포트가 같은 @p url 을 읽습니다. 기반 주소에 경로 · 쿼리를 붙인 요청 주소가 씁니다.
         * @details 붙인 글(거래 id · 토큰)이 호스트를 바꾸면(`https://a` + `.evil/…`) 오류다. 평문 기반(개발 빌드의 루프백)이면 결과도 그 호스트의 평문이다.
         */
        [[nodiscard]] expected<SecureURL> parseSameOrigin( string_view url ) const;
        /** @brief 설정 글 @p url 이 있으면 이 값을 `parseFromConfig` 로 바꿉니다. 비면 공식 주소(지금 값)를 둡니다. 규칙 밖 글이면 오류이고 값은 그대로입니다. */
        [[nodiscard]] expected<void> overrideFromConfig( string_view url );

        bool               empty() const { return _text.empty(); }
        const string&      str() const { return _text; }
        const HTTPAddress& getAddress() const { return _address; }

    private:
        [[nodiscard]] static expected<SecureURL> parseDevelopmentLoopback( string_view url );

    private:
        string      _text{};
        HTTPAddress _address{};
    };
} // namespace sw

namespace sw
{
    /** @brief 나가는 요청 하나입니다. */
    struct SW_GF_API HTTPClientRequest
    {
        vector<HTTPHeader> _listHeader{}; ///< `Host`, `Content-Length`, `Connection` 은 클라이언트가 붙인다
        vector<uint8>      _bodyBytes{};
        SecureURL          _url{}; ///< `https://` 만(개발 빌드는 루프백의 `http://` 도). 비면 클라이언트가 보내지 않는다
        int64              _timeoutMs{ HTTPConstant::kDefaultTimeoutMs };
        HTTPMethod         _method{ HTTPMethod::Get };

        static void write( const HTTPClientRequest& request, const HTTPAddress& url, vector<uint8>& outBytes );
    };
} // namespace sw

namespace sw
{
    /** @brief 퍼센트 인코딩, 폼, 쿼리, 머리를 다루는 도우미입니다. */
    struct SW_GF_API HTTPUtil
    {
        /** @brief RFC 3986 비예약 글자(`A-Za-z0-9-._~`)만 남기고 나머지는 `%XX` 로 씁니다. */
        static string encodePercent( string_view text );
        /** @brief `%XX` 를 풀고(폼이면 `+` 를 공백으로) 씁니다. 틀린 `%` 는 false 입니다. */
        [[nodiscard]] static bool decodePercent( string_view text, bool bForm, string& outText );
        /** @brief `이름=값&…` 형식(application/x-www-form-urlencoded, 쿼리)으로 씁니다. */
        static string encodeForm( const vector<HTTPHeader>& listPair );
        /** @brief `이름=값&…` 을 풉니다. 틀린 퍼센트 인코딩이 있으면 false 입니다. */
        [[nodiscard]] static bool decodeForm( string_view text, vector<HTTPHeader>& outListPair );
        static bool               isEqualIgnoreCase( string_view left, string_view right );
    };
} // namespace sw

namespace sw
{
    /** @brief 파서가 읽는 메시지의 방향(요청 또는 응답)입니다. */
    enum class HTTPMessageKind : uint8
    {
        Request = 0, ///< 서버가 받는 요청(요청 줄)
        Response     ///< 클라이언트가 받는 응답(상태 줄)
    };

    /** @brief 파서 상태입니다. */
    enum class HTTPParseState : uint8
    {
        NeedMore = 0,
        Complete,
        Failed
    };
} // namespace sw

namespace sw
{
    /**
     * @class HTTPMessageParser
     * @brief 증분 HTTP/1.1 메시지 파서입니다.
     * @details 바이트를 넣으면 머리와 몸을 모은다. 몸은 Content-Length, chunked, 연결이 닫힐 때까지 중 하나로 읽는다.
     */
    class SW_GF_API HTTPMessageParser
    {
    public:
        HTTPMessageParser();

        void reset( HTTPMessageKind kind, int32 maxBodyBytes );
        /** @brief 받은 바이트를 넣습니다. 완료나 실패 뒤의 바이트는 버립니다. */
        HTTPParseState append( const uint8* pData, size_t size );
        /** @brief 연결이 닫혔음을 알립니다. 길이가 없는 응답 몸이면 여기서 끝납니다. */
        HTTPParseState finishOnClose();

        HTTPParseState            getState() const { return _state; }
        const string&             getFailureText() const { return _failureText; }
        int32                     getStatusCode() const { return _statusCode; }
        HTTPMethod                getMethod() const { return _method; }
        const string&             getTarget() const { return _target; }
        const vector<HTTPHeader>& getHeaders() const { return _listHeader; }
        vector<uint8>&            getBody() { return _bodyBytes; }

    private:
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

        HTTPParseState     fail( const utf8* pReason );
        [[nodiscard]] bool parseHead( string_view head );
        /** @brief 버퍼에서 읽을 수 있는 데까지 단계를 넘깁니다. 단계마다 짧은 분기이고, 긴 단계는 아래 함수로 나눴습니다. */
        HTTPParseState advance();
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
        vector<uint8>      _buffer; ///< 아직 해석하지 않은 바이트
        vector<uint8>      _bodyBytes;
        string             _target;
        string             _failureText;
        int64              _remainingBytes;
        int32              _maxBodyBytes;
        int32              _statusCode;
        HTTPMethod         _method;
        HTTPMessageKind    _kind;
        HTTPParseState     _state;
        Phase              _phase;
    };
} // namespace sw
