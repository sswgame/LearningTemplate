#include "pch.h"

#include "GameFramework/Runtime/Online/HTTP/HTTPTypes.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/Foundation/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Network/NetAddress.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/CalendarDate.h"

namespace sw
{
    namespace
    {
        struct HTTPTypesInternal
        {
            static constexpr int32 kMaxChunkLine   = 64;
            static constexpr int64 kMaxChunkSize   = static_cast<int64>( 64 * constant::memory::kBytesPerMegabyte );
            static constexpr int32 kMaxTargetBytes = 8192;
            static constexpr uint8 kNibbleBits     = 4;
            static constexpr uint8 kLowNibbleMask  = 0x0Fu;

            static bool isUnreserved( utf8 ch )
            {
                const bool bLetter = ( 'a' <= ch && ch <= 'z' ) || ( 'A' <= ch && ch <= 'Z' );
                const bool bDigit  = '0' <= ch && ch <= '9';
                return bLetter || bDigit || ch == '-' || ch == '.' || ch == '_' || ch == '~';
            }

            /** @brief 16 진 숫자 @p ch 의 값입니다. 16 진 숫자가 아니면 비어 있습니다. */
            static optional<uint32> findHexValue( utf8 ch )
            {
                uint32 value = 0;
                return HexDigitUtil::tryParseDigit( ch, value ) ? optional<uint32>{ value } : nullopt;
            }

            /** @brief @p base(10 · 16) 진 숫자 @p ch 의 값입니다. 숫자가 아니면 비어 있습니다. */
            static optional<uint32> findDigitValue( utf8 ch, int32 base )
            {
                if ( base == 16 )
                    return findHexValue( ch );
                return '0' <= ch && ch <= '9' ? optional<uint32>{ static_cast<uint32>( ch - '0' ) } : nullopt;
            }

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

            [[nodiscard]] static bool parseUnsigned( string_view text, int32 base, int64& outValue )
            {
                if ( text.empty() || text.size() > 18 )
                    return false;
                int64 value = 0;
                for ( const utf8 ch : text )
                {
                    const optional<uint32> digit = findDigitValue( ch, base );
                    if ( digit.has_value() == false )
                        return false;
                    value = value * base + static_cast<int64>( *digit );
                }
                outValue = value;
                return true;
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
            default:
                return HTTPResponseKind::Refused;
        }
    }

    bool HTTPClientResponse::isTransientFailure() const
    {
        const HTTPResponseKind kind = getKind();
        return kind == HTTPResponseKind::TransportFailed || kind == HTTPResponseKind::RateLimited || kind == HTTPResponseKind::ServerError;
    }

    int64 HTTPClientResponse::getRetryAfterMs( UnixMilliseconds nowMs ) const
    {
        const HTTPHeader* pHeader = findHeader( "Retry-After" );
        if ( pHeader == nullptr )
            return 0;
        const string_view text    = StringUtil::trim( pHeader->_value );
        int64             seconds = 0;
        if ( StringUtil::parseInt64( text, seconds ) ) // 상한은 두지 않는다 — 부르는 쪽이 시도 횟수로 막는다. 넘치는 곱만 막는다
            return MathUtil::clamp( seconds, int64{ 0 }, HTTPConstant::kMaxRetryAfterSeconds ) * constant::time::kMillisecondsPerSecond;
        const optional<int64> dateMs = parseDate( text );
        if ( dateMs.has_value() == false )
            return 0;
        return MathUtil::clamp( *dateMs - nowMs.count(), int64{ 0 }, HTTPConstant::kMaxRetryAfterSeconds * constant::time::kMillisecondsPerSecond );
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
        const int64        hour   = readDigits( kHourOffset, kTwoDigit );
        const int64        minute = readDigits( kMinuteOffset, kTwoDigit );
        const int64        second = readDigits( kSecondOffset, kTwoDigit );
        if ( date.isValid() == false || hour >= kHourCount || minute >= kMinuteCount || second > kMaxSecond )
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

    string HTTPUtil::encodePercent( string_view text )
    {
        string encoded;
        encoded.reserve( text.size() );
        for ( const utf8 ch : text )
        {
            if ( HTTPTypesInternal::isUnreserved( ch ) )
            {
                encoded.push_back( ch );
                continue;
            }
            encoded.push_back( '%' );
            HexUtil::appendUint64( encoded, static_cast<uint8>( ch ), 2, HexCase::Upper );
        }
        return encoded;
    }

    bool HTTPUtil::decodePercent( string_view text, bool bForm, string& outText )
    {
        outText.clear();
        outText.reserve( text.size() );
        for ( size_t index = 0; index < text.size(); ++index )
        {
            const utf8 ch = text[index];
            if ( ch == '+' && bForm )
            {
                outText.push_back( ' ' );
                continue;
            }
            if ( ch != '%' )
            {
                outText.push_back( ch );
                continue;
            }
            if ( index + 2 >= text.size() )
                return false;
            const optional<uint32> high = HTTPTypesInternal::findHexValue( text[index + 1] );
            const optional<uint32> low  = HTTPTypesInternal::findHexValue( text[index + 2] );
            if ( high.has_value() == false || low.has_value() == false )
                return false;
            outText.push_back( static_cast<utf8>( *high * 16 + *low ) );
            index += 2;
        }
        return true;
    }

    void HTTPUtil::encodeForm( const vector<HTTPHeader>& listPair, SecretBuffer& outBytes )
    {
        constexpr string_view kHexDigits    = "0123456789ABCDEF";
        const auto            appendEncoded = [&outBytes, kHexDigits]( string_view text )
        {
            for ( const utf8 ch : text )
            {
                if ( HTTPTypesInternal::isUnreserved( ch ) )
                {
                    outBytes.appendByte( static_cast<uint8>( ch ) );
                    continue;
                }
                const uint8 byte = static_cast<uint8>( ch );
                outBytes.appendByte( '%' );
                outBytes.appendByte( static_cast<uint8>( kHexDigits[byte >> HTTPTypesInternal::kNibbleBits] ) );
                outBytes.appendByte( static_cast<uint8>( kHexDigits[byte & HTTPTypesInternal::kLowNibbleMask] ) );
            }
        };
        outBytes.wipe();
        for ( const HTTPHeader& pair : listPair )
        {
            if ( outBytes.empty() == false )
                outBytes.appendByte( '&' );
            appendEncoded( pair._name );
            outBytes.appendByte( '=' );
            appendEncoded( pair._value );
        }
    }

    bool HTTPUtil::decodeForm( string_view text, vector<HTTPHeader>& outListPair )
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
            if ( decodePercent( part.substr( 0, equal ), true, pair._name ) == false )
                return false;
            if ( equal != string_view::npos && decodePercent( part.substr( equal + 1 ), true, pair._value ) == false )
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

    const HTTPHeader* HTTPHeader::find( const vector<HTTPHeader>& listHeader, string_view name )
    {
        return VectorUtil::findIf( listHeader, [&]( const HTTPHeader& header )
        { return HTTPUtil::isEqualIgnoreCase( header._name, name ); } );
    }

    bool HTTPUtil::isEqualIgnoreCase( string_view left, string_view right )
    {
        if ( left.size() != right.size() )
            return false;
        for ( size_t index = 0; index < left.size(); ++index )
        {
            if ( StringUtil::toLowerChar( left[index] ) != StringUtil::toLowerChar( right[index] ) )
                return false;
        }
        return true;
    }

    HTTPMessageParser::HTTPMessageParser()
        : _listHeader{}
        , _buffer{}
        , _bodyBytes{}
        , _target{}
        , _failureText{}
        , _remainingBytes{ 0 }
        , _maxBodyBytes{ HTTPConstant::kDefaultMaxBodyBytes }
        , _statusCode{ 0 }
        , _method{ HTTPMethod::Get }
        , _kind{ HTTPMessageKind::Response }
        , _state{ HTTPParseState::NeedMore }
        , _phase{ Phase::Head }
    {
    }

    void HTTPMessageParser::reset( HTTPMessageKind kind, int32 maxBodyBytes )
    {
        _listHeader.clear();
        _buffer.wipe();
        _bodyBytes.wipe();
        _target.clear();
        _failureText.clear();
        _remainingBytes = 0;
        _maxBodyBytes   = maxBodyBytes;
        _statusCode     = 0;
        _method         = HTTPMethod::Get;
        _kind           = kind;
        _state          = HTTPParseState::NeedMore;
        _phase          = Phase::Head;
    }

    HTTPParseState HTTPMessageParser::append( const uint8* pData, size_t size )
    {
        if ( _state != HTTPParseState::NeedMore )
            return _state;
        _buffer.append( pData, size );
        return advance();
    }

    HTTPParseState HTTPMessageParser::finishOnClose()
    {
        if ( _state != HTTPParseState::NeedMore )
            return _state;
        if ( _phase == Phase::UntilClose )
        {
            _phase = Phase::Done;
            _state = HTTPParseState::Complete;
            return _state;
        }
        return fail( "connection closed before the message ended" );
    }

    HTTPParseState HTTPMessageParser::fail( const utf8* pReason )
    {
        _failureText = pReason;
        _state       = HTTPParseState::Failed;
        _buffer.wipe();
        return _state;
    }

    bool HTTPMessageParser::parseHead( string_view head )
    {
        const size_t      firstEnd  = head.find( "\r\n" );
        const string_view firstLine = head.substr( 0, firstEnd );
        string_view       rest      = firstEnd == string_view::npos ? string_view{} : head.substr( firstEnd + 2 );
        const size_t      space     = firstLine.find( ' ' );
        if ( space == string_view::npos )
            return false;
        if ( _kind == HTTPMessageKind::Response )
        {
            if ( firstLine.substr( 0, 7 ) != "HTTP/1." || firstLine.size() < space + 4 )
                return false;
            int64 statusCode = 0;
            if ( HTTPTypesInternal::parseUnsigned( firstLine.substr( space + 1, 3 ), 10, statusCode ) == false )
                return false;
            _statusCode = static_cast<int32>( statusCode );
        }
        else
        {
            const string_view method      = firstLine.substr( 0, space );
            const size_t      secondSpace = firstLine.find( ' ', space + 1 );
            if ( secondSpace == string_view::npos || firstLine.substr( secondSpace + 1, 7 ) != "HTTP/1." )
                return false;
            if ( method == "GET" )
                _method = HTTPMethod::Get;
            else if ( method == "POST" )
                _method = HTTPMethod::Post;
            else
                return false;
            _target                   = string( firstLine.substr( space + 1, secondSpace - space - 1 ) );
            const bool bInvalidTarget = _target.empty() || _target.front() != '/' || static_cast<int32>( _target.size() ) > HTTPTypesInternal::kMaxTargetBytes;
            if ( bInvalidTarget )
                return false;
        }
        while ( rest.empty() == false )
        {
            const size_t      lineEnd = rest.find( "\r\n" );
            const string_view line    = rest.substr( 0, lineEnd );
            rest                      = lineEnd == string_view::npos ? string_view{} : rest.substr( lineEnd + 2 );
            if ( line.empty() )
                continue;
            string_view name;
            string_view value;
            if ( StringUtil::trySplitKeyValue( line, name, value, ':' ) == false )
                return false;
            HTTPHeader& header = _listHeader.emplace_back();
            header._name       = string( name );
            header._value      = string( value );
        }
        return true;
    }

    bool HTTPMessageParser::advanceHead()
    {
        size_t             headEnd = string::npos;
        const uint8* const pBuffer = _buffer.data();
        for ( size_t index = 0; index + 3 < _buffer.size(); ++index )
        {
            const bool bHeaderTerminator = pBuffer[index] == '\r' && pBuffer[index + 1] == '\n' && pBuffer[index + 2] == '\r' && pBuffer[index + 3] == '\n';
            if ( bHeaderTerminator )
            {
                headEnd = index;
                break;
            }
        }
        // 머리 끝이 한 번에 들어와도 상한을 본다 — 끝을 아직 못 찾은 경우만 보면 큰 머리 하나를 통째로 보낸 상대가 지나간다.
        const size_t headSize = headEnd == string::npos ? _buffer.size() : headEnd;
        if ( headSize > static_cast<size_t>( HTTPConstant::kMaxHeaderBytes ) )
        {
            fail( "header is too large" );
            return false;
        }
        if ( headEnd == string::npos )
            return false;
        const string_view head( reinterpret_cast<const utf8*>( _buffer.data() ), headEnd );
        if ( parseHead( head ) == false )
        {
            fail( "malformed head" );
            return false;
        }
        _buffer.consumeFront( headEnd + 4 );
        const HTTPHeader* pEncoding = HTTPHeader::find( _listHeader, "Transfer-Encoding" );
        const HTTPHeader* pLength   = HTTPHeader::find( _listHeader, "Content-Length" );
        if ( pEncoding != nullptr && HTTPUtil::isEqualIgnoreCase( pEncoding->_value, "chunked" ) )
        {
            _phase = Phase::ChunkSize;
        }
        else if ( pEncoding != nullptr )
        {
            fail( "unsupported transfer encoding" );
            return false;
        }
        else if ( pLength != nullptr )
        {
            if ( HTTPTypesInternal::parseUnsigned( pLength->_value, 10, _remainingBytes ) == false )
            {
                fail( "malformed Content-Length" );
                return false;
            }
            // 값이 다른 Content-Length 가 둘이면 앞단과 길이를 다르게 고를 수 있다(요청 밀반입, RFC 9112 6.3) — 같은 값의 반복만 받는다.
            for ( const HTTPHeader& header : _listHeader )
            {
                if ( HTTPUtil::isEqualIgnoreCase( header._name, "Content-Length" ) && header._value != pLength->_value )
                {
                    fail( "conflicting Content-Length" );
                    return false;
                }
            }
            if ( _remainingBytes > _maxBodyBytes )
            {
                fail( "body is too large" );
                return false;
            }
            _phase = Phase::FixedBody;
        }
        else
        {
            // 요청은 길이가 없으면 몸이 없다. 응답은 닫힐 때까지가 몸이다(1xx, 204, 304 는 쓰지 않는다).
            _phase = _kind == HTTPMessageKind::Request ? Phase::Done : Phase::UntilClose;
        }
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
        using Internal       = HTTPTypesInternal;
        const size_t lineEnd = Internal::findLineEnd( _buffer, 0 );
        if ( lineEnd == string::npos )
        {
            if ( static_cast<int32>( _buffer.size() ) > Internal::kMaxChunkLine )
                fail( "malformed chunk size" );
            return false;
        }
        string_view sizeText( reinterpret_cast<const utf8*>( _buffer.data() ), lineEnd );
        sizeText = sizeText.substr( 0, sizeText.find( ';' ) ); // 확장 무시
        if ( Internal::parseUnsigned( StringUtil::trim( sizeText ), 16, _remainingBytes ) == false || _remainingBytes > Internal::kMaxChunkSize )
        {
            fail( "malformed chunk size" );
            return false;
        }
        _buffer.consumeFront( lineEnd + 2 );
        if ( static_cast<int64>( _bodyBytes.size() ) + _remainingBytes > _maxBodyBytes )
        {
            fail( "body is too large" );
            return false;
        }
        _phase = _remainingBytes == 0 ? Phase::Trailer : Phase::ChunkData;
        return true;
    }

    HTTPParseState HTTPMessageParser::advance()
    {
        bool bProgress = true;
        while ( _state == HTTPParseState::NeedMore && bProgress )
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
                    const size_t lineEnd = HTTPTypesInternal::findLineEnd( _buffer, 0 );
                    if ( lineEnd == string::npos )
                    {
                        if ( static_cast<int32>( _buffer.size() ) > HTTPConstant::kMaxHeaderBytes )
                            return fail( "trailer is too large" );
                        bProgress = false;
                        break;
                    }
                    _buffer.consumeFront( lineEnd + 2 );
                    if ( lineEnd == 0 )
                        _phase = Phase::Done;
                    break;
                }
                case Phase::UntilClose:
                {
                    if ( static_cast<int64>( _bodyBytes.size() + _buffer.size() ) > _maxBodyBytes )
                        return fail( "body is too large" );
                    _bodyBytes.append( _buffer.data(), _buffer.size() );
                    _buffer.wipe();
                    bProgress = false;
                    break;
                }
                case Phase::Done:
                {
                    _buffer.wipe();
                    _state = HTTPParseState::Complete;
                    break;
                }
            }
        }
        return _state;
    }

    void HTTPClientRequest::write( const HTTPClientRequest& request, const HTTPAddress& url, SecretBuffer& outBytes )
    {
        using Internal = HTTPTypesInternal;
        outBytes.wipe();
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
            const bool bOwned = HTTPUtil::isEqualIgnoreCase( header._name, "Host" ) || HTTPUtil::isEqualIgnoreCase( header._name, "Connection" ) ||
                                HTTPUtil::isEqualIgnoreCase( header._name, "Content-Length" );
            if ( bOwned == false )
                Internal::appendHeader( outBytes, header._name, header._value );
        }
        Internal::appendText( outBytes, "\r\n" );
        outBytes.append( request._bodyBytes.data(), request._bodyBytes.size() );
    }

    void HTTPServerResponse::write( const HTTPServerResponse& response, vector<uint8>& outBytes )
    {
        using Internal = HTTPTypesInternal;
        outBytes.clear();
        Internal::appendText( outBytes, "HTTP/1.1 " );
        Internal::appendText( outBytes, to_string( response._statusCode ) );
        Internal::appendText( outBytes, " " );
        Internal::appendText( outBytes, getReasonPhrase( response._statusCode ) );
        Internal::appendText( outBytes, "\r\n" );
        Internal::appendHeader( outBytes, "Connection", "close" );
        if ( response._bChunked == SW_TRUE )
            Internal::appendHeader( outBytes, "Transfer-Encoding", "chunked" );
        else
            Internal::appendHeader( outBytes, "Content-Length", to_string( static_cast<int64>( response._bodyBytes.size() ) ) );
        for ( const HTTPHeader& header : response._listHeader )
        {
            Internal::appendHeader( outBytes, header._name, header._value );
        }
        Internal::appendText( outBytes, "\r\n" );
        if ( response._bChunked == SW_FALSE )
        {
            outBytes.insert( outBytes.end(), response._bodyBytes.begin(), response._bodyBytes.end() );
            return;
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
    }

    const utf8* HTTPServerResponse::getReasonPhrase( int32 statusCode )
    {
        switch ( statusCode )
        {
            case 200:
                return "OK";
            case 302:
                return "Found";
            case 400:
                return "Bad Request";
            case 401:
                return "Unauthorized";
            case 403:
                return "Forbidden";
            case 404:
                return "Not Found";
            case 500:
                return "Internal Server Error";
            case 503:
                return "Service Unavailable";
            default:
                return "Status";
        }
    }
} // namespace sw
