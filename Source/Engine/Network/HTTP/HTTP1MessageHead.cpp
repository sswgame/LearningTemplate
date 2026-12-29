#include "pch.h"

#include "Engine/Network/HTTP/HTTP1MessageHead.h"

#include "Core/Base/CharUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Network/HTTP/SecureURL.h"

namespace sw
{
    namespace
    {
        struct HTTP1MessageHeadInternal
        {
            static constexpr string_view kVersion10      = "HTTP/1.0";
            static constexpr string_view kVersion11      = "HTTP/1.1";
            static constexpr size_t      kStatusDigits   = 3;
            static constexpr int32       kHexBase        = 16;
            static constexpr int32       kFirstStatus    = 100;
            static constexpr int32       kFirstFinal     = 200;
            static constexpr int32       kLastStatus     = 599;
            static constexpr int32       kNoContent      = 204;
            static constexpr int32       kNotModified    = 304;
            static constexpr size_t      kMaxChunkDigits = 15; ///< 구간 크기 16 진 자리 상한(넘침 없이 상한 비교)
            static constexpr utf8        kFirstVisible   = 0x21;
            static constexpr utf8        kLastVisible    = 0x7E;

            static bool reject( HTTP1MessageHead& outValue, const utf8* pReason )
            {
                outValue._pError = pReason;
                return false;
            }

            /** @brief 값 앞뒤에서 떼는 OWS 글자(공백 · 탭, RFC 9110 5.6.3)입니다. `StringUtil::trim` 의 공백은 `\f` · `\v` 까지라 쓰지 않는다. */
            static constexpr string_view kOptionalWhitespace = " \t";

            static bool isVersion( string_view text ) { return text == kVersion10 || text == kVersion11; }

            /** @brief `방법 SP 대상 SP HTTP/1.x` 입니다. 대상은 origin-form(`/` 로 시작, 출력 가능한 ASCII)만 받는다. */
            static bool parseRequestLine( string_view line, HTTP1MessageHead& outValue )
            {
                const size_t firstSpace  = line.find( ' ' );
                const size_t secondSpace = firstSpace == string_view::npos ? string_view::npos : line.find( ' ', firstSpace + 1 );
                if ( secondSpace == string_view::npos )
                    return reject( outValue, "malformed request line" );
                const string_view method          = line.substr( 0, firstSpace );
                const string_view target          = line.substr( firstSpace + 1, secondSpace - firstSpace - 1 );
                const bool        bLineShapeValid = HTTP1MessageHead::isToken( method ) && isVersion( line.substr( secondSpace + 1 ) );
                const bool        bOriginTarget   = target.empty() == false && target.front() == '/';
                if ( bLineShapeValid == false || bOriginTarget == false )
                    return reject( outValue, "malformed request line" );
                for ( const utf8 ch : target )
                {
                    if ( ch < kFirstVisible || ch > kLastVisible )
                        return reject( outValue, "malformed request target" );
                }
                outValue._method = method;
                outValue._target = target;
                return true;
            }

            /** @brief `HTTP/1.x SP 3DIGIT[ SP 이유]` 입니다. */
            static bool parseStatusLine( string_view line, HTTP1MessageHead& outValue )
            {
                const size_t codeAt        = kVersion11.size() + 1;
                const bool   bVersionFirst = line.size() >= codeAt + kStatusDigits && isVersion( line.substr( 0, kVersion11.size() ) ) && line[kVersion11.size()] == ' ';
                const bool   bReasonJoined = bVersionFirst && line.size() > codeAt + kStatusDigits && line[codeAt + kStatusDigits] != ' ';
                if ( bVersionFirst == false || bReasonJoined )
                    return reject( outValue, "malformed status line" );
                if ( HTTP1MessageHead::parseStatusCode( line.substr( codeAt, kStatusDigits ), outValue._statusCode ) == false )
                    return reject( outValue, "malformed status code" );
                return true;
            }

            /** @brief Content-Length 값 하나를 읽고 앞서 본 값과 맞춥니다(같은 값의 반복만 받는다 — RFC 9110 8.6). 목록(`1, 1`)은 숫자가 아니라 거절된다. */
            static bool readContentLength( string_view value, optional<uint64>& inoutLength, HTTP1MessageHead& outValue )
            {
                uint64 length = 0;
                if ( StringUtil::parseDecimalDigits( value, length ) == false ) // RFC 9110 `1*DIGIT` — 부호 · 공백 · 넘침은 거절
                    return reject( outValue, "malformed Content-Length" );
                if ( inoutLength.has_value() && *inoutLength != length )
                    return reject( outValue, "conflicting Content-Length" );
                inoutLength = length;
                return true;
            }

            /** @brief Transfer-Encoding 은 `chunked` 하나만 받는다. 겹친 코딩은 풀 수 없고, chunked 가 마지막이 아니면 길이를 정할 수 없다(RFC 9112 6.3). */
            static bool readTransferEncoding( string_view value, HTTP1MessageHead& outValue )
            {
                if ( StringUtil::equals( value, "chunked", TextCase::IgnoreCase ) )
                    return true;
                const size_t      lastComma = value.rfind( ',' );
                const string_view last      = StringUtil::trim( lastComma == string_view::npos ? value : value.substr( lastComma + 1 ), kOptionalWhitespace );
                return reject( outValue, StringUtil::equals( last, "chunked", TextCase::IgnoreCase ) ? "unsupported transfer coding before chunked" : "chunked is not the final transfer coding" );
            }
        };
    } // namespace

    StreamParseResult HTTP1MessageHead::findEnd( string_view bytes, size_t maxHeadBytes, size_t& outHeadBytes )
    {
        // 빈 줄을 찾기 전에도 상한을 본다 — 끝을 못 찾은 경우만 보면 큰 머리 하나를 통째로 보낸 상대가 지나간다.
        const size_t headEnd = bytes.find( kHeadEnd );
        if ( headEnd == string_view::npos )
            return bytes.size() > maxHeadBytes ? StreamParseResult::Failed : StreamParseResult::NeedMore;
        if ( headEnd + kHeadEnd.size() > maxHeadBytes )
            return StreamParseResult::Failed;
        outHeadBytes = headEnd;
        return StreamParseResult::Complete;
    }

    bool HTTP1MessageHead::parse( string_view head, HTTPMessageType type, HTTP1MessageHead& outValue )
    {
        using Internal = HTTP1MessageHeadInternal;
        outValue._listHeader.clear();
        outValue._method        = {};
        outValue._target        = {};
        outValue._contentLength = 0;
        outValue._pError        = nullptr;
        outValue._statusCode    = 0;
        outValue._framing       = HTTPBodyFraming::None;

        const size_t      startEnd  = head.find( kLineEnd );
        const string_view startLine = head.substr( 0, startEnd );
        if ( hasLineBreakOrNul( startLine ) )
            return Internal::reject( outValue, "malformed start line" );
        const bool bStartLine = type == HTTPMessageType::Request ? Internal::parseRequestLine( startLine, outValue ) : Internal::parseStatusLine( startLine, outValue );
        if ( bStartLine == false )
            return false;

        optional<uint64> contentLength;
        bool             bChunked = false;
        bool             bHost    = false;
        string_view      lines    = startEnd == string_view::npos ? string_view{} : head.substr( startEnd + kLineEnd.size() );
        while ( lines.empty() == false )
        {
            const size_t      lineEnd = lines.find( kLineEnd );
            const string_view line    = lines.substr( 0, lineEnd );
            lines                     = lineEnd == string_view::npos ? string_view{} : lines.substr( lineEnd + kLineEnd.size() );
            const size_t colon        = line.find( ':' );
            if ( colon == string_view::npos || hasLineBreakOrNul( line ) )
                return Internal::reject( outValue, "malformed header line" );
            const string_view name = line.substr( 0, colon );
            if ( isToken( name ) == false ) // 앞 공백(obs-fold) · 이름 뒤 공백 · 빈 이름이 여기서 걸린다
                return Internal::reject( outValue, "malformed header name" );
            const string_view value = StringUtil::trim( line.substr( colon + 1 ), Internal::kOptionalWhitespace );
            if ( StringUtil::equals( name, "Content-Length", TextCase::IgnoreCase ) )
            {
                if ( Internal::readContentLength( value, contentLength, outValue ) == false )
                    return false;
            }
            else if ( StringUtil::equals( name, "Transfer-Encoding", TextCase::IgnoreCase ) )
            {
                if ( bChunked )
                    return Internal::reject( outValue, "repeated Transfer-Encoding" ); // 두 줄은 한 목록(`chunked, chunked`)이다
                if ( Internal::readTransferEncoding( value, outValue ) == false )
                    return false;
                bChunked = true;
            }
            else if ( type == HTTPMessageType::Request && StringUtil::equals( name, "Host", TextCase::IgnoreCase ) )
            {
                // 둘이면 앞단과 이 서버가 다른 Host 를 고를 수 있다. 값은 `호스트[:포트]` 여야 한다(RFC 9112 3.2 — 어기면 400).
                if ( bHost )
                    return Internal::reject( outValue, "repeated Host" );
                HTTPAddress authority;
                if ( HTTPAddress::parseAuthority( value, authority ) == false )
                    return Internal::reject( outValue, "malformed Host" );
                bHost = true;
            }
            outValue._listHeader.push_back( HTTP1Field{ name, value } );
        }
        if ( bChunked && contentLength.has_value() )
            return Internal::reject( outValue, "both Content-Length and Transfer-Encoding" ); // 앞단이 다른 쪽을 고르면 뒤 요청이 몸에 숨는다
        // HTTP/1.0 은 Host 가 없어도 된다(RFC 9112 3.2 는 HTTP/1.1 요청에만 요구한다).
        const bool bHostMissing = type == HTTPMessageType::Request && bHost == false && StringUtil::endsWith( startLine, Internal::kVersion11 );
        if ( bHostMissing )
            return Internal::reject( outValue, "missing Host" );

        const bool bNoBodyStatus = type == HTTPMessageType::Response &&
                                   ( outValue._statusCode < Internal::kFirstFinal || outValue._statusCode == Internal::kNoContent || outValue._statusCode == Internal::kNotModified );
        if ( bNoBodyStatus )
        {
            outValue._framing = HTTPBodyFraming::None;
        }
        else if ( bChunked )
        {
            outValue._framing = HTTPBodyFraming::Chunked;
        }
        else if ( contentLength.has_value() )
        {
            outValue._framing       = HTTPBodyFraming::ContentLength;
            outValue._contentLength = *contentLength;
        }
        else
        {
            outValue._framing = type == HTTPMessageType::Request ? HTTPBodyFraming::None : HTTPBodyFraming::UntilClose;
        }
        return true;
    }

    bool HTTP1MessageHead::parseStatusCode( string_view text, int32& outStatus )
    {
        using Internal     = HTTP1MessageHeadInternal;
        uint64 statusValue = 0;
        if ( text.size() != Internal::kStatusDigits || StringUtil::parseDecimalDigits( text, statusValue ) == false )
            return false;
        const int32 status = static_cast<int32>( statusValue ); // 세 자리라 int32 안이다
        if ( status < Internal::kFirstStatus || status > Internal::kLastStatus )
            return false;
        outStatus = status;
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
        const bool bDigitCountValid = 0 < digits && digits <= Internal::kMaxChunkDigits;
        const bool bExtensionValid  = digits >= line.size() || line[digits] == ';';
        const bool bShapeValid      = bDigitCountValid && bExtensionValid;
        if ( bShapeValid == false || hasLineBreakOrNul( line ) )
            return false;
        return StringUtil::parseUint64( line.substr( 0, digits ), outSize, Internal::kHexBase );
    }

    bool HTTP1MessageHead::isToken( string_view text )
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

    bool HTTP1MessageHead::hasLineBreakOrNul( string_view text )
    {
        return text.find_first_of( string_view{ "\r\n\0", 3 } ) != string_view::npos;
    }

    const HTTP1Field* HTTP1MessageHead::findField( string_view name ) const
    {
        for ( const HTTP1Field& field : _listHeader )
        {
            if ( StringUtil::equals( field._name, name, TextCase::IgnoreCase ) )
                return &field;
        }
        return nullptr;
    }
} // namespace sw
