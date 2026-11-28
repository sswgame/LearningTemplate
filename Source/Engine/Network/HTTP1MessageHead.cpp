#include "pch.h"

#include "Engine/Network/HTTP1MessageHead.h"

#include "Core/Foundation/CharUtil.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    namespace
    {
        struct HTTP1MessageHeadInternal
        {
            static constexpr string_view kVersion10       = "HTTP/1.0";
            static constexpr string_view kVersion11       = "HTTP/1.1";
            static constexpr size_t      kStatusDigits    = 3;
            static constexpr int32       kDecimalBase     = 10;
            static constexpr int32       kHexBase         = 16;
            static constexpr int32       kFirstStatus     = 100;
            static constexpr int32       kFirstFinal      = 200;
            static constexpr int32       kLastStatus      = 599;
            static constexpr int32       kNoContent       = 204;
            static constexpr int32       kNotModified     = 304;
            static constexpr size_t      kMaxLengthDigits = 19; ///< Content-Length 십진 자리 상한(uint64 안)
            static constexpr size_t      kMaxChunkDigits  = 15; ///< 구간 크기 16 진 자리 상한(넘침 없이 상한 비교)
            static constexpr utf8        kFirstVisible    = 0x21;
            static constexpr utf8        kLastVisible     = 0x7E;

            static bool reject( HTTP1MessageHead& out, const utf8* pReason )
            {
                out._pError = pReason;
                return false;
            }

            static bool hasLineBreakOrNul( string_view text ) { return text.find_first_of( string_view{ "\r\n\0", 3 } ) != string_view::npos; }

            static bool isToken( string_view text )
            {
                if ( text.empty() )
                    return false;
                for ( const utf8 ch : text )
                {
                    if ( CharUtil::isHTTPTokenChar( ch ) == false )
                        return false;
                }
                return true;
            }

            /** @brief 값 앞뒤의 OWS(공백 · 탭)를 뺍니다. */
            static string_view trimSpaces( string_view text )
            {
                while ( text.empty() == false && ( text.front() == ' ' || text.front() == '\t' ) )
                {
                    text.remove_prefix( 1 );
                }
                while ( text.empty() == false && ( text.back() == ' ' || text.back() == '\t' ) )
                {
                    text.remove_suffix( 1 );
                }
                return text;
            }

            static bool isVersion( string_view text ) { return text == kVersion10 || text == kVersion11; }

            /** @brief `방법 SP 대상 SP HTTP/1.x` 입니다. 대상은 origin-form(`/` 로 시작, 출력 가능한 ASCII)만 받는다. */
            static bool parseRequestLine( string_view line, HTTP1MessageHead& out )
            {
                const size_t firstSpace  = line.find( ' ' );
                const size_t secondSpace = firstSpace == string_view::npos ? string_view::npos : line.find( ' ', firstSpace + 1 );
                if ( secondSpace == string_view::npos )
                    return reject( out, "malformed request line" );
                const string_view method = line.substr( 0, firstSpace );
                const string_view target = line.substr( firstSpace + 1, secondSpace - firstSpace - 1 );
                if ( isToken( method ) == false || isVersion( line.substr( secondSpace + 1 ) ) == false || target.empty() || target.front() != '/' )
                    return reject( out, "malformed request line" );
                for ( const utf8 ch : target )
                {
                    if ( ch < kFirstVisible || ch > kLastVisible )
                        return reject( out, "malformed request target" );
                }
                out._method = method;
                out._target = target;
                return true;
            }

            /** @brief `HTTP/1.x SP 3DIGIT[ SP 이유]` 입니다. */
            static bool parseStatusLine( string_view line, HTTP1MessageHead& out )
            {
                const size_t codeAt = kVersion11.size() + 1;
                if ( line.size() < codeAt + kStatusDigits || isVersion( line.substr( 0, kVersion11.size() ) ) == false || line[kVersion11.size()] != ' ' ||
                     ( line.size() > codeAt + kStatusDigits && line[codeAt + kStatusDigits] != ' ' ) )
                    return reject( out, "malformed status line" );
                int32 status = 0;
                for ( size_t index = 0; index < kStatusDigits; ++index )
                {
                    const utf8 digit = line[codeAt + index];
                    if ( CharUtil::isDigit( digit ) == false )
                        return reject( out, "malformed status code" );
                    status = status * kDecimalBase + ( digit - '0' );
                }
                if ( status < kFirstStatus || status > kLastStatus )
                    return reject( out, "status code out of range" );
                out._statusCode = status;
                return true;
            }

            /** @brief Content-Length 값 하나를 읽고 앞서 본 값과 맞춥니다(같은 값의 반복만 받는다 — RFC 9110 8.6). 목록(`1, 1`)은 숫자가 아니라 거절된다. */
            static bool readContentLength( string_view value, optional<uint64>& inOutLength, HTTP1MessageHead& out )
            {
                if ( value.empty() || value.size() > kMaxLengthDigits )
                    return reject( out, "malformed Content-Length" );
                for ( const utf8 ch : value )
                {
                    if ( CharUtil::isDigit( ch ) == false )
                        return reject( out, "malformed Content-Length" );
                }
                uint64 length = 0;
                if ( StringUtil::parseUint64( value, length ) == false )
                    return reject( out, "malformed Content-Length" );
                if ( inOutLength.has_value() && *inOutLength != length )
                    return reject( out, "conflicting Content-Length" );
                inOutLength = length;
                return true;
            }

            /** @brief Transfer-Encoding 은 `chunked` 하나만 받는다. 겹친 코딩은 풀 수 없고, chunked 가 마지막이 아니면 길이를 정할 수 없다(RFC 9112 6.3). */
            static bool readTransferEncoding( string_view value, HTTP1MessageHead& out )
            {
                if ( StringUtil::equals( value, "chunked", true ) )
                    return true;
                const size_t      lastComma = value.rfind( ',' );
                const string_view last      = trimSpaces( lastComma == string_view::npos ? value : value.substr( lastComma + 1 ) );
                return reject( out, StringUtil::equals( last, "chunked", true ) ? "unsupported transfer coding before chunked" : "chunked is not the final transfer coding" );
            }
        };
    } // namespace

    HTTPHeadScan HTTP1MessageHead::findEnd( string_view bytes, size_t maxHeadBytes, size_t& outHeadBytes )
    {
        // 빈 줄을 찾기 전에도 상한을 본다 — 끝을 못 찾은 경우만 보면 큰 머리 하나를 통째로 보낸 상대가 지나간다.
        const size_t headEnd = bytes.find( kHeadEnd );
        if ( headEnd == string_view::npos )
            return bytes.size() > maxHeadBytes ? HTTPHeadScan::TooLarge : HTTPHeadScan::NeedMore;
        if ( headEnd + kHeadEnd.size() > maxHeadBytes )
            return HTTPHeadScan::TooLarge;
        outHeadBytes = headEnd;
        return HTTPHeadScan::Found;
    }

    bool HTTP1MessageHead::parse( string_view head, HTTPMessageKind kind, HTTP1MessageHead& out )
    {
        using Internal = HTTP1MessageHeadInternal;
        out._listField.clear();
        out._method        = {};
        out._target        = {};
        out._contentLength = 0;
        out._pError        = nullptr;
        out._statusCode    = 0;
        out._framing       = HTTPBodyFraming::None;

        const size_t      startEnd  = head.find( kLineEnd );
        const string_view startLine = head.substr( 0, startEnd );
        if ( Internal::hasLineBreakOrNul( startLine ) )
            return Internal::reject( out, "malformed start line" );
        const bool bStartLine = kind == HTTPMessageKind::Request ? Internal::parseRequestLine( startLine, out ) : Internal::parseStatusLine( startLine, out );
        if ( bStartLine == false )
            return false;

        optional<uint64> contentLength;
        bool             bChunked = false;
        string_view      lines    = startEnd == string_view::npos ? string_view{} : head.substr( startEnd + kLineEnd.size() );
        while ( lines.empty() == false )
        {
            const size_t      lineEnd = lines.find( kLineEnd );
            const string_view line    = lines.substr( 0, lineEnd );
            lines                     = lineEnd == string_view::npos ? string_view{} : lines.substr( lineEnd + kLineEnd.size() );
            const size_t colon        = line.find( ':' );
            if ( colon == string_view::npos || Internal::hasLineBreakOrNul( line ) )
                return Internal::reject( out, "malformed header line" );
            const string_view name = line.substr( 0, colon );
            if ( Internal::isToken( name ) == false ) // 앞 공백(obs-fold) · 이름 뒤 공백 · 빈 이름이 여기서 걸린다
                return Internal::reject( out, "malformed header name" );
            const string_view value = Internal::trimSpaces( line.substr( colon + 1 ) );
            if ( StringUtil::equals( name, "Content-Length", true ) )
            {
                if ( Internal::readContentLength( value, contentLength, out ) == false )
                    return false;
            }
            else if ( StringUtil::equals( name, "Transfer-Encoding", true ) )
            {
                if ( bChunked )
                    return Internal::reject( out, "repeated Transfer-Encoding" ); // 두 줄은 한 목록(`chunked, chunked`)이다
                if ( Internal::readTransferEncoding( value, out ) == false )
                    return false;
                bChunked = true;
            }
            out._listField.push_back( HTTP1Field{ name, value } );
        }
        if ( bChunked && contentLength.has_value() )
            return Internal::reject( out, "both Content-Length and Transfer-Encoding" ); // 앞단이 다른 쪽을 고르면 뒤 요청이 몸에 숨는다

        const bool bNoBodyStatus = kind == HTTPMessageKind::Response &&
                                   ( out._statusCode < Internal::kFirstFinal || out._statusCode == Internal::kNoContent || out._statusCode == Internal::kNotModified );
        if ( bNoBodyStatus )
            out._framing = HTTPBodyFraming::None;
        else if ( bChunked )
            out._framing = HTTPBodyFraming::Chunked;
        else if ( contentLength.has_value() )
        {
            out._framing       = HTTPBodyFraming::ContentLength;
            out._contentLength = *contentLength;
        }
        else
            out._framing = kind == HTTPMessageKind::Request ? HTTPBodyFraming::None : HTTPBodyFraming::UntilClose;
        return true;
    }

    bool HTTP1MessageHead::parseChunkSize( string_view line, uint64& outSize )
    {
        using Internal = HTTP1MessageHeadInternal;
        size_t digits  = 0;
        while ( digits < line.size() && CharUtil::isHexDigit( line[digits] ) )
        {
            ++digits;
        }
        if ( digits == 0 || digits > Internal::kMaxChunkDigits || ( digits < line.size() && line[digits] != ';' ) || Internal::hasLineBreakOrNul( line ) )
            return false;
        return StringUtil::parseUint64( line.substr( 0, digits ), outSize, Internal::kHexBase );
    }

    const HTTP1Field* HTTP1MessageHead::findField( string_view name ) const
    {
        for ( const HTTP1Field& field : _listField )
        {
            if ( StringUtil::equals( field._name, name, true ) )
                return &field;
        }
        return nullptr;
    }
} // namespace sw
