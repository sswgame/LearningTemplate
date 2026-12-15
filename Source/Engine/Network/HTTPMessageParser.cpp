#include "pch.h"

#include "Engine/Network/HTTPMessageParser.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Container/map.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/Encoding/PercentUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/CalendarDate.h"

#include "Foundation/Network/NetAddress.h"

namespace sw
{
    namespace
    {
        struct HTTPMessageParserInternal
        {
            static constexpr int32 kMaxChunkLine   = 64;
            static constexpr int64 kMaxChunkSize   = static_cast<int64>( 64 * constant::memory::kBytesPerMegabyte );
            static constexpr int32 kMaxTargetBytes = 8192;

            /** @brief @p bytes 에서 "\r\n" 의 위치입니다(없으면 npos). */
            static size_t findLineEnd( const SecretBuffer& bytes, size_t from )
            {
                const uint8* const pBytes = bytes.data();
                for ( size_t index = from; index + 1 < bytes.size(); ++index )
                {
                    if ( pBytes[index] == '\r' && pBytes[index + 1] == '\n' )
                        return index;
                }
                return string::npos;
            }

            static void   appendText( vector<uint8>& outBytes, string_view text ) { outBytes.insert( outBytes.end(), reinterpret_cast<const uint8*>( text.data() ), reinterpret_cast<const uint8*>( text.data() ) + text.size() ); }
            static void   appendText( SecretBuffer& outBytes, string_view text ) { outBytes.append( text ); }
            static string makeHex( size_t value )
            {
                string text;
                HexUtil::appendUint64Minimal( text, value, 1, HexCase::Upper );
                return text;
            }

            template <typename TBytes>
            static void appendHeader( TBytes& outBytes, string_view name, string_view value )
            {
                appendText( outBytes, name );
                appendText( outBytes, ": " );
                appendText( outBytes, value );
                appendText( outBytes, "\r\n" );
            }

            /** @brief 메시지 틀(길이 · 연결)을 정하는 머리입니다. 쓰는 함수가 붙이므로 사용자 머리에서는 뺀다. 남기면 받는 쪽이 본문 경계를 다르게 읽는다(요청 밀반입). */
            static bool isFramingHeader( string_view name )
            {
                return StringUtil::equals( name, "Host", TextCase::IgnoreCase ) || StringUtil::equals( name, "Connection", TextCase::IgnoreCase ) ||
                       StringUtil::equals( name, "Content-Length", TextCase::IgnoreCase ) || StringUtil::equals( name, "Transfer-Encoding", TextCase::IgnoreCase );
            }

            /** @brief 사용자 머리 목록을 쓸 수 있으면 true 입니다. 하나라도 줄 주입 꼴이면 아무 머리도 쓰지 않는다. */
            static bool canWriteHeaders( const vector<HTTPHeader>& listHeader )
            {
                for ( const HTTPHeader& header : listHeader )
                {
                    if ( header.isWritable() == false )
                        return false;
                }
                return true;
            }

            /** @brief HTTP 상태 코드 @p status 의 이유 글(RFC 9110 15 절)입니다. 표에 없으면 "Unknown" 이다(받는 쪽은 이유 글을 보지 않는다, RFC 9112 4 절). */
            static const utf8* getReasonPhrase( int32 status )
            {
                // 같은 코드 두 줄은 첫 호출에 단언한다(맵 초기화 리스트의 겹침 검사).
                static const map<int32, const utf8*> s_mapReasonPhrase{
                    {200,                              "OK"},
                    {302,                           "Found"},
                    {400,                     "Bad Request"},
                    {401,                    "Unauthorized"},
                    {403,                       "Forbidden"},
                    {404,                       "Not Found"},
                    {405,              "Method Not Allowed"},
                    {408,                 "Request Timeout"},
                    {410,                            "Gone"},
                    {413,               "Content Too Large"},
                    {421,             "Misdirected Request"},
                    {429,               "Too Many Requests"},
                    {431, "Request Header Fields Too Large"},
                    {500,           "Internal Server Error"},
                    {503,             "Service Unavailable"},
                };
                const auto iter = s_mapReasonPhrase.find( status );
                return iter != s_mapReasonPhrase.end() ? iter->second : "Unknown";
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    const utf8* toString( HTTPMethod method )
    {
        switch ( method )
        {
            case HTTPMethod::Get:
                return "GET";
            case HTTPMethod::Post:
                return "POST";
        }
        return "GET";
    }

    HTTPResponseKind HTTPClientResponse::getKind() const
    {
        if ( _statusCode == 0 )
            return HTTPResponseKind::TransportFailed;
        if ( HTTPConstant::kStatusOk <= _statusCode && _statusCode < HTTPConstant::kStatusMultipleChoices )
            return HTTPResponseKind::Success;
        if ( _statusCode >= HTTPConstant::kStatusServerError )
            return HTTPResponseKind::ServerError;
        if ( _statusCode < HTTPConstant::kStatusBadRequest )
            return HTTPResponseKind::Unexpected; // 1xx · 3xx 를 거절로 읽으면 영수증 같은 요청 대상이 영구 거절로 남는다
        switch ( _statusCode )
        {
            case HTTPConstant::kStatusUnauthorized:
            case HTTPConstant::kStatusForbidden:
                return HTTPResponseKind::Denied;
            case HTTPConstant::kStatusNotFound:
                return HTTPResponseKind::NotFound;
            case HTTPConstant::kStatusGone:
                return HTTPResponseKind::Gone;
            case HTTPConstant::kStatusTooManyRequests:
                return HTTPResponseKind::RateLimited;
            case HTTPConstant::kStatusRequestTimeout:
            case HTTPConstant::kStatusTooEarly:
                return HTTPResponseKind::RetryLater;
            default:
                return HTTPResponseKind::Refused;
        }
    }

    bool HTTPClientResponse::isTransientFailure() const
    {
        const HTTPResponseKind kind = getKind();
        return kind == HTTPResponseKind::TransportFailed || kind == HTTPResponseKind::RateLimited || kind == HTTPResponseKind::RetryLater || kind == HTTPResponseKind::ServerError;
    }

    Duration HTTPClientResponse::getRetryAfter( UnixMilliseconds now ) const
    {
        const HTTPHeader* pHeader = findHeader( "Retry-After" );
        if ( pHeader == nullptr )
            return Duration::zero();
        const string_view text    = StringUtil::trim( pHeader->_value );
        int64             seconds = 0;
        if ( StringUtil::parseInt64( text, seconds ) ) // 머리 값은 정수 초다. 넘치는 곱만 막고, 횟수 상한은 부르는 쪽이 둔다
            return Duration::fromSeconds( MathUtil::clamp( seconds, int64{ 0 }, HTTPConstant::kMaxRetryAfterSeconds ) );
        const optional<int64> dateMs = parseDate( text );
        if ( dateMs.has_value() == false )
            return Duration::zero();
        const Duration wait = UnixMilliseconds{ *dateMs } - now;
        if ( wait <= Duration::zero() )
            return Duration::zero();
        const Duration maxWait = Duration::fromSeconds( HTTPConstant::kMaxRetryAfterSeconds );
        return wait < maxWait ? wait : maxWait;
    }

    optional<int64> HTTPClientResponse::parseDate( string_view text )
    {
        // 자리가 정해진 29 글자다. 옛 꼴 둘(RFC 850 · asctime)은 보내는 서버가 없어 읽지 않는다.
        constexpr string_view kShape         = "___, dd ___ dddd dd:dd:dd GMT";
        constexpr string_view kMonthNames    = "JanFebMarAprMayJunJulAugSepOctNovDec";
        constexpr size_t      kMonthNameSize = 3;
        constexpr size_t      kTwoDigit      = 2;
        constexpr size_t      kYearDigit     = 4;
        constexpr size_t      kDayOffset     = 5;
        constexpr size_t      kMonthOffset   = 8;
        constexpr size_t      kYearOffset    = 12;
        constexpr size_t      kHourOffset    = 17;
        constexpr size_t      kMinuteOffset  = 20;
        constexpr size_t      kSecondOffset  = 23;
        constexpr int64       kHourCount     = constant::time::kSecondsPerDay / constant::time::kSecondsPerHour;
        constexpr int64       kMinuteCount   = constant::time::kSecondsPerHour / constant::time::kSecondsPerMinute;
        constexpr int64       kMaxSecond     = constant::time::kSecondsPerMinute; // 윤초(60)까지 허용한다
        if ( text.size() != kShape.size() )
            return nullopt;
        for ( size_t index = 0; index < kShape.size(); ++index )
        {
            const bool bDigit   = '0' <= text[index] && text[index] <= '9';
            const bool bMatched = kShape[index] == '_' || ( kShape[index] == 'd' ? bDigit : text[index] == kShape[index] );
            if ( bMatched == false )
                return nullopt;
        }
        const size_t month = kMonthNames.find( text.substr( kMonthOffset, kMonthNameSize ) );
        if ( month == string_view::npos || month % kMonthNameSize != 0 )
            return nullopt;
        const auto readDigits = [text]( size_t start, size_t count ) -> int64
        {
            int64 value = 0;
            (void)StringUtil::parseInt64( text.substr( start, count ), value ); // 위에서 숫자임을 봤다
            return value;
        };
        const CalendarDate date{ readDigits( kYearOffset, kYearDigit ), static_cast<int32>( month / kMonthNameSize ) + 1, static_cast<int32>( readDigits( kDayOffset, kTwoDigit ) ) };
        const int64        hour         = readDigits( kHourOffset, kTwoDigit );
        const int64        minute       = readDigits( kMinuteOffset, kTwoDigit );
        const int64        second       = readDigits( kSecondOffset, kTwoDigit );
        const bool         bTimeInRange = hour < kHourCount && minute < kMinuteCount && second <= kMaxSecond;
        if ( date.isValid() == false || bTimeInRange == false )
            return nullopt;
        const int64 seconds = date.toUnixDays() * constant::time::kSecondsPerDay + hour * constant::time::kSecondsPerHour + minute * constant::time::kSecondsPerMinute + second;
        return seconds * constant::time::kMillisecondsPerSecond;
    }

    const HTTPHeader* HTTPClientResponse::findHeader( string_view name ) const
    {
        return HTTPHeader::find( _listHeader, name );
    }

    const HTTPHeader* HTTPServerRequest::findHeader( string_view name ) const
    {
        return HTTPHeader::find( _listHeader, name );
    }

    const HTTPHeader* HTTPServerRequest::findQuery( string_view name ) const
    {
        return VectorUtil::findBy<&HTTPHeader::_name>( _listQuery, name );
    }

    void HTTPHeader::encodeForm( const vector<HTTPHeader>& listPair, SecretBuffer& outBytes )
    {
        outBytes.secureZero();
        for ( const HTTPHeader& pair : listPair )
        {
            if ( outBytes.empty() == false )
                outBytes.appendByte( '&' );
            PercentUtil::appendEncoded( outBytes, pair._name );
            outBytes.appendByte( '=' );
            PercentUtil::appendEncoded( outBytes, pair._value );
        }
    }

    bool HTTPHeader::decodeForm( string_view text, vector<HTTPHeader>& outListPair )
    {
        outListPair.clear();
        while ( text.empty() == false )
        {
            const size_t      amp  = text.find( '&' );
            const string_view part = text.substr( 0, amp );
            text                   = amp == string_view::npos ? string_view{} : text.substr( amp + 1 );
            if ( part.empty() )
                continue;
            const size_t equal = part.find( '=' );
            HTTPHeader&  pair  = outListPair.emplace_back();
            if ( PercentUtil::decode( part.substr( 0, equal ), pair._name, PercentPlus::Space ) == false )
                return false;
            if ( equal != string_view::npos && PercentUtil::decode( part.substr( equal + 1 ), pair._value, PercentPlus::Space ) == false )
                return false;
        }
        return true;
    }

    HTTPHeader& HTTPHeader::operator=( const HTTPHeader& other )
    {
        if ( this != &other )
        {
            StringUtil::wipeSecret( _name ); // 짧은 글로 덮으면 앞 글의 꼬리가 버퍼에 남는다
            StringUtil::wipeSecret( _value );
            _name  = other._name;
            _value = other._value;
        }
        return *this;
    }

    HTTPHeader& HTTPHeader::operator=( HTTPHeader&& other ) noexcept
    {
        if ( this != &other )
        {
            StringUtil::wipeSecret( _name );
            StringUtil::wipeSecret( _value );
            _name  = std::move( other._name );
            _value = std::move( other._value );
        }
        return *this;
    }

    HTTPHeader::~HTTPHeader()
    {
        StringUtil::wipeSecret( _name );
        StringUtil::wipeSecret( _value );
    }

    HTTPHeader HTTPHeader::makeBearerAuthorization( string_view token )
    {
        constexpr string_view kScheme = "Bearer ";
        HTTPHeader            header;
        header._name = "Authorization";
        header._value.reserve( kScheme.size() + token.size() ); // 한 번에 잡는다 — 늘리며 옮기면 옛 블록에 토큰이 남는다
        header._value.append( kScheme.data(), kScheme.size() ).append( token.data(), token.size() );
        return header;
    }

    bool HTTPHeader::isWritable() const
    {
        if ( _name.empty() )
            return false;
        for ( const utf8 ch : _name )
        {
            if ( CharUtil::isHTTPTokenChar( ch ) == false )
                return false;
        }
        for ( const utf8 ch : _value )
        {
            const bool bLineBreakOrNul = ch == '\r' || ch == '\n' || ch == '\0';
            if ( bLineBreakOrNul )
                return false;
        }
        return true;
    }

    const HTTPHeader* HTTPHeader::find( const vector<HTTPHeader>& listHeader, string_view name )
    {
        return VectorUtil::findIf( listHeader, [&]( const HTTPHeader& header )
        { return StringUtil::equals( header._name, name, TextCase::IgnoreCase ); } );
    }

    HTTPMessageParser::HTTPMessageParser()
        : _listHeader{}
        , _buffer{}
        , _bodyBytes{}
        , _target{}
        , _failureText{}
        , _remainingBytes{ 0 }
        , _maxBodyBytes{ HTTPConstant::kDefaultMaxBodyBytes }
        , _maxHeadBytes{ HTTPConstant::kMaxHeaderBytes }
        , _rawBytes{ 0 }
        , _trailerBytes{ 0 }
        , _statusCode{ 0 }
        , _failureStatus{ 0 }
        , _method{ HTTPMethod::Get }
        , _kind{ HTTPMessageKind::Response }
        , _state{ StreamParseResult::NeedMore }
        , _phase{ Phase::Head }
    {
    }

    void HTTPMessageParser::reset( HTTPMessageKind kind, int64 maxBodyBytes, int64 maxHeadBytes )
    {
        _listHeader.clear();
        _buffer.secureZero();
        _bodyBytes.secureZero();
        _target.clear();
        _failureText.clear();
        _remainingBytes = 0;
        _maxBodyBytes   = MathUtil::max( maxBodyBytes, int64{ 0 } );
        _maxHeadBytes   = MathUtil::max( maxHeadBytes, int64{ 0 } );
        _rawBytes       = 0;
        _trailerBytes   = 0;
        _statusCode     = 0;
        _failureStatus  = 0;
        _method         = HTTPMethod::Get;
        _kind           = kind;
        _state          = StreamParseResult::NeedMore;
        _phase          = Phase::Head;
    }

    StreamParseResult HTTPMessageParser::append( const uint8* pData, size_t size )
    {
        if ( _state != StreamParseResult::NeedMore )
            return _state;
        _rawBytes += static_cast<int64>( size );
        _buffer.append( pData, size );
        const StreamParseResult state = advance();
        // 머리 상한(431)을 먼저 보고, 끝난 메시지도 원시 상한을 넘었으면 거절한다 — 청크 틀 · 확장으로 몸보다 훨씬 많이 보내 메모리를 채우지 못하게.
        if ( state != StreamParseResult::Failed && _rawBytes > _maxHeadBytes + _maxBodyBytes * 2 )
            return fail( "message exceeds the raw size limit", HTTPConstant::kStatusContentTooLarge );
        return state;
    }

    bool HTTPMessageParser::takeRequest( HTTPServerRequest& outRequest )
    {
        SW_ASSERT( _kind == HTTPMessageKind::Request && _state == StreamParseResult::Complete );
        const size_t question  = _target.find( '?' );
        outRequest._method     = _method;
        outRequest._path       = _target.substr( 0, question );
        outRequest._listHeader = _listHeader;
        outRequest._bodyBytes  = std::move( _bodyBytes );
        return question == string::npos || HTTPHeader::decodeForm( string_view( _target ).substr( question + 1 ), outRequest._listQuery );
    }

    StreamParseResult HTTPMessageParser::finishOnClose()
    {
        if ( _state != StreamParseResult::NeedMore )
            return _state;
        if ( _phase == Phase::UntilClose )
        {
            _phase = Phase::Done;
            _state = StreamParseResult::Complete;
            return _state;
        }
        return fail( "connection closed before the message ended" );
    }

    StreamParseResult HTTPMessageParser::fail( const utf8* pReason, int32 failureStatus )
    {
        _failureText   = pReason;
        _failureStatus = failureStatus;
        _state         = StreamParseResult::Failed;
        _buffer.secureZero();
        return _state;
    }

    bool HTTPMessageParser::takeHead( const HTTP1MessageHead& head )
    {
        if ( _kind == HTTPMessageKind::Response )
        {
            if ( head._statusCode < HTTPConstant::kStatusOk ) // 요청에 `Expect` 를 싣지 않으니 서버가 1xx 를 보낼 까닭이 없다
            {
                fail( "interim (1xx) responses are not supported" );
                return false;
            }
            _statusCode = head._statusCode;
        }
        else
        {
            if ( head._method == "GET" )
            {
                _method = HTTPMethod::Get;
            }
            else if ( head._method == "POST" )
            {
                _method = HTTPMethod::Post;
            }
            else
            {
                fail( "unsupported method", HTTPConstant::kStatusMethodNotAllowed );
                return false;
            }
            if ( static_cast<int32>( head._target.size() ) > HTTPMessageParserInternal::kMaxTargetBytes )
            {
                fail( "request target is too long" );
                return false;
            }
            _target = string( head._target );
        }
        for ( const HTTP1Field& field : head._listField )
        {
            HTTPHeader& header = _listHeader.emplace_back();
            header._name       = string( field._name );
            header._value      = string( field._value );
        }
        switch ( head._framing )
        {
            case HTTPBodyFraming::None:
            {
                _phase = Phase::Done;
                break;
            }
            case HTTPBodyFraming::Chunked:
            {
                _phase = Phase::ChunkSize;
                break;
            }
            case HTTPBodyFraming::UntilClose:
            {
                _phase = Phase::UntilClose;
                break;
            }
            case HTTPBodyFraming::ContentLength:
            {
                if ( head._contentLength > static_cast<uint64>( _maxBodyBytes ) )
                {
                    fail( "body is too large", HTTPConstant::kStatusContentTooLarge );
                    return false;
                }
                _remainingBytes = static_cast<int64>( head._contentLength );
                _phase          = Phase::FixedBody;
                break;
            }
        }
        return true;
    }

    bool HTTPMessageParser::advanceHead()
    {
        size_t             headEnd = 0;
        const string_view  bytes   = _buffer.view();
        const HTTPHeadScan scan    = HTTP1MessageHead::findEnd( bytes, static_cast<size_t>( _maxHeadBytes ), headEnd );
        if ( scan == HTTPHeadScan::TooLarge )
        {
            fail( "header is too large", HTTPConstant::kStatusHeaderTooLarge );
            return false;
        }
        if ( scan == HTTPHeadScan::NeedMore )
            return false;
        // 머리 줄 글은 _buffer 를 가리킨다. 칸으로 옮긴 뒤에 앞을 던다.
        HTTP1MessageHead head;
        if ( HTTP1MessageHead::parse( bytes.substr( 0, headEnd ), _kind, head ) == false )
        {
            fail( head._pError );
            return false;
        }
        if ( takeHead( head ) == false )
            return false;
        _buffer.consumeFront( headEnd + HTTP1MessageHead::kHeadEnd.size() );
        return true;
    }

    bool HTTPMessageParser::takeBodyBytes( Phase nextPhase )
    {
        const size_t take = MathUtil::min( _buffer.size(), static_cast<size_t>( _remainingBytes ) );
        _bodyBytes.append( _buffer.data(), take );
        _buffer.consumeFront( take );
        _remainingBytes -= static_cast<int64>( take );
        if ( _remainingBytes > 0 )
            return false;
        _phase = nextPhase;
        return true;
    }

    bool HTTPMessageParser::advanceChunkSize()
    {
        using Internal       = HTTPMessageParserInternal;
        const size_t lineEnd = Internal::findLineEnd( _buffer, 0 );
        if ( lineEnd == string::npos )
        {
            if ( static_cast<int32>( _buffer.size() ) > Internal::kMaxChunkLine )
                fail( "malformed chunk size" );
            return false;
        }
        uint64     chunkSize    = 0;
        const bool bLineTooLong = static_cast<int32>( lineEnd ) > Internal::kMaxChunkLine; // 확장(`;이름=값`)을 길게 붙여도 줄 상한은 같다
        const bool bSizeParsed  = bLineTooLong == false && HTTP1MessageHead::parseChunkSize( _buffer.view().substr( 0, lineEnd ), chunkSize );
        if ( bSizeParsed == false || chunkSize > static_cast<uint64>( Internal::kMaxChunkSize ) )
        {
            fail( "malformed chunk size" );
            return false;
        }
        _remainingBytes = static_cast<int64>( chunkSize );
        _buffer.consumeFront( lineEnd + 2 );
        if ( static_cast<int64>( _bodyBytes.size() ) + _remainingBytes > _maxBodyBytes )
        {
            fail( "body is too large", HTTPConstant::kStatusContentTooLarge );
            return false;
        }
        _phase = _remainingBytes == 0 ? Phase::Trailer : Phase::ChunkData;
        return true;
    }

    StreamParseResult HTTPMessageParser::advance()
    {
        bool bProgress = true;
        while ( _state == StreamParseResult::NeedMore && bProgress )
        {
            switch ( _phase )
            {
                case Phase::Head:
                {
                    bProgress = advanceHead();
                    break;
                }
                case Phase::FixedBody:
                {
                    bProgress = takeBodyBytes( Phase::Done );
                    break;
                }
                case Phase::ChunkSize:
                {
                    bProgress = advanceChunkSize();
                    break;
                }
                case Phase::ChunkData:
                {
                    bProgress = takeBodyBytes( Phase::ChunkDataEnd );
                    break;
                }
                case Phase::ChunkDataEnd:
                {
                    if ( _buffer.size() < 2 )
                    {
                        bProgress = false;
                        break;
                    }
                    if ( _buffer.data()[0] != '\r' || _buffer.data()[1] != '\n' )
                        return fail( "chunk is not terminated" );
                    _buffer.consumeFront( 2 );
                    _phase = Phase::ChunkSize;
                    break;
                }
                case Phase::Trailer:
                {
                    // 트레일러는 줄마다가 아니라 합으로 머리 상한을 본다 — 줄마다만 보면 짧은 줄을 끝없이 보내도 지나간다.
                    const size_t lineEnd = HTTPMessageParserInternal::findLineEnd( _buffer, 0 );
                    const int64  seen    = _trailerBytes + static_cast<int64>( lineEnd == string::npos ? _buffer.size() : lineEnd + 2 );
                    if ( seen > _maxHeadBytes )
                        return fail( "trailer is too large", HTTPConstant::kStatusHeaderTooLarge );
                    if ( lineEnd == string::npos )
                    {
                        bProgress = false;
                        break;
                    }
                    _trailerBytes = seen;
                    _buffer.consumeFront( lineEnd + 2 );
                    if ( lineEnd == 0 )
                        _phase = Phase::Done;
                    break;
                }
                case Phase::UntilClose:
                {
                    if ( static_cast<int64>( _bodyBytes.size() + _buffer.size() ) > _maxBodyBytes )
                        return fail( "body is too large", HTTPConstant::kStatusContentTooLarge );
                    _bodyBytes.append( _buffer.data(), _buffer.size() );
                    _buffer.secureZero();
                    bProgress = false;
                    break;
                }
                case Phase::Done:
                {
                    _buffer.secureZero();
                    _state = StreamParseResult::Complete;
                    break;
                }
            }
        }
        return _state;
    }

    bool HTTPClientRequest::isWritable( const HTTPClientRequest& request, const HTTPAddress& url )
    {
        return url.isWritable() && HTTPMessageParserInternal::canWriteHeaders( request._listHeader );
    }

    bool HTTPClientRequest::write( const HTTPClientRequest& request, const HTTPAddress& url, SecretBuffer& outBytes )
    {
        using Internal = HTTPMessageParserInternal;
        outBytes.secureZero();
        if ( isWritable( request, url ) == false )
            return false;
        Internal::appendText( outBytes, toString( request._method ) );
        Internal::appendText( outBytes, " " );
        Internal::appendText( outBytes, url._target );
        Internal::appendText( outBytes, " HTTP/1.1\r\n" );
        Internal::appendHeader( outBytes, "Host", url.makeAuthority() );
        Internal::appendHeader( outBytes, "Connection", "close" );
        if ( request._method == HTTPMethod::Post || request._bodyBytes.empty() == false )
            Internal::appendHeader( outBytes, "Content-Length", to_string( static_cast<int64>( request._bodyBytes.size() ) ) );
        for ( const HTTPHeader& header : request._listHeader )
        {
            if ( Internal::isFramingHeader( header._name ) == false )
                Internal::appendHeader( outBytes, header._name, header._value );
        }
        Internal::appendText( outBytes, "\r\n" );
        outBytes.append( request._bodyBytes.data(), request._bodyBytes.size() );
        return true;
    }

    bool HTTPServerResponse::write( const HTTPServerResponse& response, vector<uint8>& outBytes )
    {
        using Internal = HTTPMessageParserInternal;
        outBytes.clear();
        if ( Internal::canWriteHeaders( response._listHeader ) == false )
            return false;
        Internal::appendText( outBytes, "HTTP/1.1 " );
        Internal::appendText( outBytes, to_string( response._statusCode ) );
        Internal::appendText( outBytes, " " );
        Internal::appendText( outBytes, Internal::getReasonPhrase( response._statusCode ) );
        Internal::appendText( outBytes, "\r\n" );
        Internal::appendHeader( outBytes, "Connection", "close" );
        if ( response._bChunked == SW_TRUE )
            Internal::appendHeader( outBytes, "Transfer-Encoding", "chunked" );
        else
            Internal::appendHeader( outBytes, "Content-Length", to_string( static_cast<int64>( response._bodyBytes.size() ) ) );
        for ( const HTTPHeader& header : response._listHeader )
        {
            if ( Internal::isFramingHeader( header._name ) == false )
                Internal::appendHeader( outBytes, header._name, header._value );
        }
        Internal::appendText( outBytes, "\r\n" );
        if ( response._bChunked == SW_FALSE )
        {
            outBytes.insert( outBytes.end(), response._bodyBytes.begin(), response._bodyBytes.end() );
            return true;
        }
        // 몸을 7 바이트 조각으로 — 받는 쪽이 조각 경계를 여러 번 지나게.
        static constexpr size_t kChunkBytes = 7;
        for ( size_t offset = 0; offset < response._bodyBytes.size(); offset += kChunkBytes )
        {
            const size_t take = MathUtil::min( kChunkBytes, response._bodyBytes.size() - offset );
            Internal::appendText( outBytes, Internal::makeHex( take ) );
            Internal::appendText( outBytes, "\r\n" );
            outBytes.insert( outBytes.end(), response._bodyBytes.begin() + static_cast<ptrdiff_t>( offset ), response._bodyBytes.begin() + static_cast<ptrdiff_t>( offset + take ) );
            Internal::appendText( outBytes, "\r\n" );
        }
        Internal::appendText( outBytes, "0\r\n\r\n" );
        return true;
    }
} // namespace sw
