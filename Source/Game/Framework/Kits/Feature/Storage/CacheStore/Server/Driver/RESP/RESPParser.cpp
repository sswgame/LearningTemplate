#include "pch.h"

#include "Game/Framework/Kits/Feature/Storage/CacheStore/Server/Driver/RESP/RESPParser.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include <algorithm>
#include <charconv>
#include <cmath>

namespace sw
{
    namespace
    {
        struct RESPCodecInternal
        {
            static constexpr int64   kMaxExactScore      = 1ll << 53;
            static constexpr float64 kMaxExactScoreFloat = static_cast<float64>( kMaxExactScore ); // 2^53 은 배정밀도로 정확하다
            static constexpr size_t  kMinValueBytes      = 3;                                      ///< 가장 짧은 값(`+\r\n`) — 표시 한 바이트 + CRLF

            /** @brief @p value 를 10 진 글로 @p arrBuffer 에 쓰고 그 뷰를 돌려줍니다(길이 줄 · 정수 인자가 함께 쓴다). */
            static string_view formatDecimal( int64 value, utf8 ( &arrBuffer )[constant::buffer::kMax32] )
            {
                const std::to_chars_result result = std::to_chars( arrBuffer, arrBuffer + constant::buffer::kMax32, value );
                return string_view{ arrBuffer, static_cast<size_t>( result.ptr - arrBuffer ) };
            }

            static void appendDecimal( SecretBuffer& outBytes, int64 value )
            {
                utf8              arrBuffer[constant::buffer::kMax32];
                const string_view text = formatDecimal( value, arrBuffer );
                outBytes.append( text.data(), text.size() );
            }

            static void appendCrlf( SecretBuffer& outBytes ) { outBytes.append( "\r\n" ); }

            /**
             * @brief RESP 의 길이 줄과 정수 줄을 읽습니다. `-` 와 숫자만 허용합니다.
             * @details `StringUtil::parseInt64` 는 앞뒤 공백과 `+` 를 받으므로, 줄의 첫 글자(`-` 또는 숫자)와 끝 글자(숫자)를 먼저 확인해 프로토콜 모양을 지킵니다.
             */
            [[nodiscard]] static bool parseLineInteger( const uint8* pBegin, const uint8* pEnd, int64& outValue )
            {
                const string_view text{ reinterpret_cast<const utf8*>( pBegin ), static_cast<size_t>( pEnd - pBegin ) };
                const bool        bRESPShape = text.empty() == false && ( text.front() == '-' || CharUtil::isDigit( text.front() ) ) && CharUtil::isDigit( text.back() );
                return bRESPShape && StringUtil::parseInt64( text, outValue );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    string_view RESPValue::getText() const
    {
        return string_view{ reinterpret_cast<const utf8*>( _bytes.data() ), _bytes.size() };
    }

    bool RESPValue::isText( string_view text ) const
    {
        const bool bTextual = _type == ResponseType::SimpleString || _type == ResponseType::BulkString;
        return bTextual && getText() == text;
    }

    bool RESPValue::tryReadIntegerText( int64& outValue ) const
    {
        if ( _type == ResponseType::Integer )
        {
            outValue = _integer;
            return true;
        }
        if ( _type != ResponseType::BulkString && _type != ResponseType::SimpleString )
            return false;
        const string_view text         = getText();
        int64             integerValue = 0;
        if ( StringUtil::parseInt64( text, integerValue ) )
        {
            if ( integerValue < -RESPCodecInternal::kMaxExactScore || RESPCodecInternal::kMaxExactScore < integerValue )
                return false;
            outValue = integerValue;
            return true;
        }
        // 서버는 점수를 배정밀도 문자열로 준다("1e+16", "2.5"). 정수이고 정확히 표현되는 범위 안일 때만 받는다.
        float64 floatValue = 0.0;
        if ( StringUtil::parseDouble( text, floatValue ) == false || std::isfinite( floatValue ) == false )
            return false;
        const bool bInRange = -RESPCodecInternal::kMaxExactScoreFloat <= floatValue && floatValue <= RESPCodecInternal::kMaxExactScoreFloat;
        if ( bInRange == false || std::floor( floatValue ) != floatValue )
            return false;
        outValue = static_cast<int64>( floatValue );
        return true;
    }
} // namespace sw

namespace sw
{
    RESPCommand::RESPCommand( string_view name )
        : _argumentBytes{}
        , _argumentCount{ 0 }
    {
        addText( name );
    }

    RESPCommand& RESPCommand::addText( string_view text )
    {
        return addBytes( reinterpret_cast<const uint8*>( text.data() ), text.size() );
    }

    RESPCommand& RESPCommand::addBytes( const uint8* pData, size_t size )
    {
        _argumentBytes.appendByte( '$' );
        RESPCodecInternal::appendDecimal( _argumentBytes, static_cast<int64>( size ) );
        RESPCodecInternal::appendCrlf( _argumentBytes );
        _argumentBytes.append( pData, size );
        RESPCodecInternal::appendCrlf( _argumentBytes );
        ++_argumentCount;
        return *this;
    }

    RESPCommand& RESPCommand::addInteger( int64 value )
    {
        utf8 arrBuffer[constant::buffer::kMax32];
        return addText( RESPCodecInternal::formatDecimal( value, arrBuffer ) );
    }

    void RESPCommand::appendTo( SecretBuffer& outBytes ) const
    {
        outBytes.appendByte( '*' );
        RESPCodecInternal::appendDecimal( outBytes, _argumentCount );
        RESPCodecInternal::appendCrlf( outBytes );
        outBytes.append( _argumentBytes.data(), _argumentBytes.size() );
    }
} // namespace sw

namespace sw
{
    RESPParser::RESPParser()
        : _buffer{}
        , _pFailureText{ "" }
        , _readOffset{ 0 }
        , _bFailed{ SW_FALSE }
    {
    }

    void RESPParser::append( const uint8* pData, size_t size )
    {
        if ( _bFailed == SW_TRUE || size == 0 )
            return;
        const size_t pendingBytes = _buffer.size() - _readOffset;
        if ( pendingBytes > kMaxPendingBytes || size > kMaxPendingBytes - pendingBytes )
        {
            (void)fail( "RESP reply exceeds the buffered size limit" ); // 다음 `next` 가 Failed 를 돌려주고 연결이 끊긴다
            return;
        }
        // 앞쪽에 다 읽은 바이트가 쌓이면 뒤의 바이트를 앞으로 당겨 온다. 버퍼가 끝없이 커지지 않게 하려는 것이다.
        const bool bShouldCompact = _readOffset > 4096 && _readOffset * 2 > _buffer.size();
        if ( bShouldCompact )
        {
            _buffer.consumeFront( _readOffset );
            _readOffset = 0;
        }
        _buffer.append( pData, size );
    }

    StreamParseResult RESPParser::next( RESPValue& outValue )
    {
        if ( _bFailed == SW_TRUE )
            return StreamParseResult::Failed;
        size_t                  offset = _readOffset;
        const StreamParseResult result = parseValue( offset, 0, outValue );
        if ( result == StreamParseResult::Complete )
            _readOffset = offset;
        if ( _readOffset == _buffer.size() )
        {
            _buffer.secureZero();
            _readOffset = 0;
        }
        return result;
    }

    void RESPParser::reset()
    {
        _buffer.secureZero();
        _pFailureText = "";
        _readOffset   = 0;
        _bFailed      = SW_FALSE;
    }

    StreamParseResult RESPParser::parseValue( size_t& inoutOffset, uint32 depth, RESPValue& outValue )
    {
        if ( kValueLimits.allowsDepth( depth ) == false )
            return fail( "RESP value nests too deep" );
        size_t                  lineBegin  = 0;
        size_t                  lineEnd    = 0;
        const StreamParseResult lineResult = findLine( inoutOffset, lineBegin, lineEnd );
        if ( lineResult != StreamParseResult::Complete )
            return lineResult;
        const uint8* pBuffer   = _buffer.data();
        const uint8  marker    = pBuffer[lineBegin];
        const uint8* pLineBody = pBuffer + lineBegin + 1;
        const uint8* pLineEnd  = pBuffer + lineEnd;
        const size_t afterLine = lineEnd + 2;
        outValue._bytes.secureZero();
        outValue._listElement.clear();
        outValue._integer = 0;
        switch ( marker )
        {
            case '+':
            case '-':
            {
                outValue._type = marker == '+' ? ResponseType::SimpleString : ResponseType::Error;
                outValue._bytes.assign( pLineBody, static_cast<size_t>( pLineEnd - pLineBody ) );
                inoutOffset = afterLine;
                return StreamParseResult::Complete;
            }
            case ':':
            {
                if ( RESPCodecInternal::parseLineInteger( pLineBody, pLineEnd, outValue._integer ) == false )
                    return fail( "RESP integer is not a number" );
                outValue._type = ResponseType::Integer;
                inoutOffset    = afterLine;
                return StreamParseResult::Complete;
            }
            case '$':
            {
                int64 size = 0;
                if ( RESPCodecInternal::parseLineInteger( pLineBody, pLineEnd, size ) == false || size < -1 )
                    return fail( "RESP bulk length is malformed" );
                if ( size == -1 )
                {
                    outValue._type = ResponseType::Null;
                    inoutOffset    = afterLine;
                    return StreamParseResult::Complete;
                }
                if ( kValueLimits.allowsByteCount( static_cast<uint64>( size ) ) == false ) // 여기서 size 는 0 이상이다
                    return fail( "RESP bulk string exceeds the size limit" );
                const size_t bodyEnd = afterLine + static_cast<size_t>( size );
                if ( _buffer.size() < bodyEnd + 2 )
                    return StreamParseResult::NeedMore;
                if ( pBuffer[bodyEnd] != '\r' || pBuffer[bodyEnd + 1] != '\n' )
                    return fail( "RESP bulk string is not terminated by CRLF" );
                outValue._type = ResponseType::BulkString;
                outValue._bytes.assign( pBuffer + afterLine, static_cast<size_t>( size ) );
                inoutOffset = bodyEnd + 2;
                return StreamParseResult::Complete;
            }
            case '*':
            {
                int64 count = 0;
                if ( RESPCodecInternal::parseLineInteger( pLineBody, pLineEnd, count ) == false || count < -1 )
                    return fail( "RESP array length is malformed" );
                if ( count == -1 )
                {
                    outValue._type = ResponseType::Null;
                    inoutOffset    = afterLine;
                    return StreamParseResult::Complete;
                }
                if ( kValueLimits.allowsCounted( static_cast<uint64>( count ) ) == false ) // 여기서 count 는 0 이상이다
                    return fail( "RESP array exceeds the element limit" );
                // 원소 하나는 적어도 표시 + CRLF 3 바이트다. 미리 잡는 수는 받은 바이트가 담을 수 있는 원소 수까지다 — 머리 한 줄 `*1048576` 이
                // 바이트가 오기 전에 원소 2^20 개를 잡지 않는다. 원소는 읽은 만큼만 늘린다(깨진 원소 · 너무 깊은 중첩은 바이트를 기다리지 않고 오류다).
                const size_t      availableBytes = _buffer.size() - afterLine;
                const size_t      reserveCount   = MathUtil::min( static_cast<size_t>( count ), availableBytes / RESPCodecInternal::kMinValueBytes );
                vector<RESPValue> listElement;
                listElement.reserve( reserveCount );
                size_t elementOffset = afterLine;
                for ( int64 elementIndex = 0; elementIndex < count; ++elementIndex )
                {
                    RESPValue               element;
                    const StreamParseResult elementResult = parseValue( elementOffset, depth + 1, element );
                    if ( elementResult != StreamParseResult::Complete )
                        return elementResult;
                    listElement.push_back( std::move( element ) );
                }
                outValue._type        = ResponseType::Array;
                outValue._listElement = std::move( listElement );
                inoutOffset           = elementOffset;
                return StreamParseResult::Complete;
            }
            default:
            {
                return fail( "RESP value has an unknown type marker" );
            }
        }
    }

    StreamParseResult RESPParser::findLine( size_t offset, size_t& outLineBegin, size_t& outLineEnd )
    {
        const size_t       limit   = _buffer.size();
        const uint8* const pBuffer = _buffer.data();
        for ( size_t index = offset; index + 1 < limit; ++index )
        {
            if ( pBuffer[index] != '\r' )
                continue;
            if ( pBuffer[index + 1] != '\n' )
                return fail( "RESP line has a CR without LF" );
            if ( index == offset )
                return fail( "RESP line is empty" );
            // 아래 검사는 줄 끝을 못 봤을 때뿐이다 - 줄이 한 번에 와도 같은 상한을 지킨다.
            if ( static_cast<int64>( index - offset ) > kMaxLineSize )
                return fail( "RESP line exceeds the size limit" );
            outLineBegin = offset;
            outLineEnd   = index;
            return StreamParseResult::Complete;
        }
        if ( static_cast<int64>( limit - offset ) > kMaxLineSize )
            return fail( "RESP line exceeds the size limit" );
        return StreamParseResult::NeedMore;
    }

    StreamParseResult RESPParser::fail( const utf8* pFailureText )
    {
        _bFailed      = SW_TRUE;
        _pFailureText = pFailureText;
        return StreamParseResult::Failed;
    }
} // namespace sw
