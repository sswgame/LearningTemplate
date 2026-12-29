#include "pch.h"

#include "Engine/Rendering/Graphics/Shader/Compile/ShaderMessageText.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/File/PathUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/BitUtil.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringUtil.h"
#include "Core/String/TextCursor.h"

#include "shared/gpu/gpu_message_ids.hlsli"

namespace sw
{
    namespace
    {
        struct ShaderMessageTextInternal
        {
            /// gpu_message.hlsli 의 매크로가 글을 이 이름의 호출로 펼친다. 셰이더에는 선언이 없어 바꾸지 않고 컴파일하면 오류다.
            static constexpr string_view kMarker = "SW_GPU_TEXT_ID";
            /// 서식이 인자 하나를 글로 바꿀 때 쓰는 임시 칸입니다(float 의 가장 긴 표기도 들어간다).
            static constexpr uint32 kArgumentTextCapacity = 48;

            static uint32 makeID( uint32 severity, string_view source, string_view format )
            {
                string text{ source };
                text.append( "\n" ).append( format );
                const uint64     hash      = Hash::compute( string_view{ text }, TextCase::Exact );
                constexpr uint32 kHashMask = ( 1u << SW_GPU_MESSAGE_SEVERITY_SHIFT ) - 1u;
                return ( severity << SW_GPU_MESSAGE_SEVERITY_SHIFT ) | ( static_cast<uint32>( hash ^ ( hash >> 32 ) ) & kHashMask );
            }

            /** @brief 따옴표로 시작하는 글 하나를 읽어 따옴표 안을 돌려줍니다. 닫히지 않으면 빈 값입니다. */
            static optional<string_view> readString( TextCursor& cursor )
            {
                cursor.advance(); // 여는 따옴표
                const size_t start = cursor.getPosition();
                while ( cursor.isAtEnd() == false && cursor.peek() != '"' )
                {
                    cursor.advance( cursor.peek() == '\\' ? 2 : 1 );
                }
                const string_view content = cursor.sliceFrom( start );
                if ( cursor.consume( '"' ) == false )
                    return nullopt;
                return content;
            }

            /** @brief `#` 로 시작하는 줄을 넘기고, 파일 이름이 든 줄(`#line N "경로"`)이면 @p inoutSource 를 그 파일 이름으로 바꿉니다. */
            static void skipDirective( TextCursor& cursor, string_view& inoutSource )
            {
                const string_view line  = cursor.readWhile( []( utf8 ch )
                { return ch != '\n'; } );
                const size_t      first = line.find( '"' );
                const size_t      last  = line.rfind( '"' );
                const bool        bPath = line.substr( 0, 5 ) == "#line" && first != string_view::npos && last > first;
                if ( bPath )
                    inoutSource = PathUtil::getFileNamePart( line.substr( first + 1, last - first - 1 ) );
            }

            /** @brief 서식이 틀린 까닭입니다. 맞으면 nullptr 입니다. */
            static const utf8* findFormatProblem( string_view format )
            {
                uint32 placeholderCount = 0;
                for ( size_t index = 0; index < format.size(); ++index )
                {
                    if ( format[index] == '\\' )
                        return "셰이더 메시지 글에는 역슬래시를 쓰지 않는다";
                    if ( format[index] != '%' )
                        continue;
                    ++index;
                    const utf8 type = index < format.size() ? format[index] : '\0';
                    if ( type == '%' )
                        continue;
                    if ( type == '\0' || CharUtil::isAnyOf( type, "fdiux" ) == false )
                        return "셰이더 메시지 글의 서식은 %f %d %i %u %x %% 뿐이다";
                    ++placeholderCount;
                }
                return placeholderCount > SW_GPU_MESSAGE_ARGUMENT_COUNT ? "셰이더 메시지 글의 서식 자리가 인자 칸 수를 넘는다" : nullptr;
            }

            /** @brief 표지 이름 뒤의 `( 심각도, "글" )` 을 읽습니다. */
            static expected<ShaderMessageText> readMarker( TextCursor& cursor, string_view source )
            {
                constexpr const utf8* kMalformed = "셰이더 메시지의 글은 따옴표로 적은 글 하나여야 한다";
                cursor.skipSpace();
                const bool bOpened = cursor.consume( '(' );
                cursor.skipSpace();
                const uint32 severity  = static_cast<uint32>( cursor.peek() - '0' );
                const bool   bSeverity = SW_GPU_MESSAGE_SEVERITY_INFO <= severity && severity <= SW_GPU_MESSAGE_SEVERITY_ERROR;
                if ( bOpened == false || bSeverity == false )
                    return unexpected( Error{ Error::Type::InvalidArgument, kMalformed, source } );
                cursor.advance();
                cursor.skipSpace();
                const bool bSeparated = cursor.consume( ',' );
                cursor.skipSpace();
                if ( bSeparated == false || cursor.peek() != '"' )
                    return unexpected( Error{ Error::Type::InvalidArgument, kMalformed, source } );
                const optional<string_view> format = readString( cursor );
                cursor.skipSpace();
                if ( format.has_value() == false || cursor.consume( ')' ) == false )
                    return unexpected( Error{ Error::Type::InvalidArgument, kMalformed, source } );
                const utf8* const pProblem = findFormatProblem( *format );
                if ( pProblem != nullptr )
                {
                    string where{ source };
                    where.append( ": " ).append( *format );
                    return unexpected( Error{ Error::Type::InvalidArgument, pProblem, where } );
                }
                return ShaderMessageText{ makeID( severity, source, *format ), string{ source }, string{ *format } };
            }

            /** @brief 인자 칸 하나를 서식 글자 @p type 대로 글로 씁니다. */
            static void formatArgument( utf8 type, uint32 bits, utf8* pOut, uint32 capacity )
            {
                if ( type == 'f' )
                    formatstring( pOut, capacity, "%#", BitUtil::bitsToFloat( bits ) );
                else if ( type == 'x' )
                    formatstring( pOut, capacity, "0x%x", bits );
                else if ( type == 'u' )
                    formatstring( pOut, capacity, "%#", bits );
                else
                    formatstring( pOut, capacity, "%#", static_cast<int32>( bits ) );
            }
        };
    } // namespace

    expected<vector<ShaderMessageText>> ShaderMessageText::resolveAll( string_view text, string& outText )
    {
        using Internal = ShaderMessageTextInternal;
        outText.clear();
        vector<ShaderMessageText> listText;
        string_view               source;
        TextCursor                cursor{ text };
        size_t                    copiedEnd  = 0;
        bool                      bLineStart = true;
        while ( cursor.isAtEnd() == false )
        {
            const utf8 ch = cursor.peek();
            if ( CharUtil::isJSONSpace( ch ) )
            {
                bLineStart = bLineStart || ch == '\n';
                cursor.advance();
                continue;
            }
            if ( bLineStart && ch == '#' )
            {
                Internal::skipDirective( cursor, source );
                continue;
            }
            bLineStart = false;
            if ( ch == '"' )
            {
                (void)Internal::readString( cursor ); // `patchconstantfunc("…")` 같은 셰이더 문법의 글이다. 닫히지 않은 글은 컴파일러가 알린다
                continue;
            }
            const size_t start = cursor.getPosition();
            if ( CharUtil::isIdentifierStart( ch ) == false )
            {
                cursor.advance();
                continue;
            }
            if ( cursor.readIdentifier() != Internal::kMarker )
                continue;

            expected<ShaderMessageText> message = Internal::readMarker( cursor, source );
            if ( message.has_value() == false )
                return unexpected( message.error() );
            outText.append( text.substr( copiedEnd, start - copiedEnd ) ).append( to_string( message->_id ) ).append( "u" );
            copiedEnd                     = cursor.getPosition();
            const ShaderMessageText* pOld = VectorUtil::findBy<&ShaderMessageText::_id>( listText, message->_id );
            if ( pOld == nullptr )
            {
                listText.push_back( std::move( *message ) );
                continue;
            }
            if ( pOld->_source != message->_source || pOld->_format != message->_format )
                return unexpected( Error{ Error::Type::InvalidArgument, "다른 셰이더 메시지 글과 번호가 겹친다. 글을 조금 바꾼다", message->_format } );
        }
        outText.append( text.substr( copiedEnd ) );
        return listText;
    }

    LogLevel ShaderMessageText::getSeverity( uint32 id )
    {
        const uint32 severity = id >> SW_GPU_MESSAGE_SEVERITY_SHIFT;
        if ( severity == SW_GPU_MESSAGE_SEVERITY_ERROR )
            return LogLevel::Error;
        return severity == SW_GPU_MESSAGE_SEVERITY_WARNING ? LogLevel::Warning : LogLevel::Info;
    }

    void ShaderMessageText::format( const uint32* pArgument, utf8* pOut, uint32 capacity ) const
    {
        if ( pOut == nullptr || capacity == 0 )
            return;
        uint32     written = 0;
        uint32     slot    = 0;
        const auto append  = [&written, pOut, capacity]( string_view piece )
        {
            for ( size_t index = 0; index < piece.size() && written + 1 < capacity; ++index )
            {
                pOut[written++] = piece[index];
            }
        };
        const string_view text{ _format };
        for ( size_t index = 0; index < text.size(); ++index )
        {
            const bool bPlaceholder = text[index] == '%' && index + 1 < text.size();
            if ( bPlaceholder == false )
            {
                append( text.substr( index, 1 ) );
                continue;
            }
            ++index;
            if ( text[index] == '%' )
            {
                append( "%" );
                continue;
            }
            if ( slot >= SW_GPU_MESSAGE_ARGUMENT_COUNT ) // `resolveAll` 이 막은 서식이다. DDC 항목이 망가졌을 때만 온다
                continue;
            utf8 arrArgument[ShaderMessageTextInternal::kArgumentTextCapacity];
            ShaderMessageTextInternal::formatArgument( text[index], pArgument[slot], arrArgument, sizeof( arrArgument ) );
            ++slot;
            append( string_view{ arrArgument } );
        }
        pOut[written] = '\0';
    }

    string ShaderMessageText::makeCacheDescription( uint32 id )
    {
        string description{ "Shader message text\nid=" };
        description.append( to_string( id ) ).append( "\n" );
        return description;
    }

    vector<uint8> ShaderMessageText::encode() const
    {
        string text = _source;
        text.append( "\n" ).append( _format );
        const uint8* const pBytes = reinterpret_cast<const uint8*>( text.data() );
        return vector<uint8>( pBytes, pBytes + text.size() );
    }

    optional<ShaderMessageText> ShaderMessageText::decode( uint32 id, const vector<uint8>& bytes )
    {
        const string_view text    = StringUtil::viewBytes( bytes );
        const size_t      lineEnd = text.find( '\n' );
        if ( lineEnd == string_view::npos )
            return nullopt;
        return ShaderMessageText{ id, string{ text.substr( 0, lineEnd ) }, string{ text.substr( lineEnd + 1 ) } };
    }
} // namespace sw
