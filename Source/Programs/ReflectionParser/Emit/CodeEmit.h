/**
 * @file CodeEmit.h
 * @brief 들여쓰기를 유지하며 .gen.cpp 를 출력하는 ReflectionParser 도우미입니다.
 */
#pragma once
#include "Core/CoreMinimal.h"

namespace sw
{
    using CodeEmitBuffer = StringBuilder<constant::buffer::kMax8192>;

    // ------------------------------------------------------------------------------
    // 1) emit — 들여쓰기·한 줄 서식 (.gen.cpp)
    // ------------------------------------------------------------------------------
    /**
     * @class CodeEmit
     * @brief CodeEmitBuffer 위에 들여쓰기·서식을 얇게 감쌉니다. 제어 흐름은 C++에 둡니다.
     */
    class CodeEmit
    {
    public:
        /** @brief 출력 버퍼를 받아 이미터를 구성합니다. */
        explicit CodeEmit( CodeEmitBuffer& outBuffer ) noexcept
            : _out{ outBuffer }
            , _indent{ 0 }
        {
        }

        /** @brief 내부 출력 버퍼를 반환합니다. */
        CodeEmitBuffer& buffer() noexcept { return _out; }

        /** @brief 들여쓰기 단계를 올립니다. */
        CodeEmit& push( int32 levels = 1 )
        {
            _indent = static_cast<uint8>( _indent + static_cast<uint8>( levels ) );
            return *this;
        }
        /** @brief 들여쓰기 단계를 내립니다. */
        CodeEmit& pop( int32 levels = 1 )
        {
            _indent = static_cast<uint8>( ( _indent > levels ) ? ( _indent - levels ) : 0 );
            return *this;
        }
        // ------------------------------------------------------------------------------
        // 2) emit — 줄
        // ------------------------------------------------------------------------------
        /** @brief 빈 줄을 출력합니다. */
        CodeEmit& blank()
        {
            _out.append( '\n' );
            return *this;
        }

        /** @brief 들여쓰기 후 한 줄을 출력합니다. */
        CodeEmit& line( const string_view text )
        {
            writeIndent();
            _out.append( text );
            _out.append( '\n' );
            return *this;
        }

        /** @brief 들여쓰기 후 서식 문자열을 한 줄로 출력합니다. */
        template <typename... Args>
        CodeEmit& linef( const string_view format, const Args&... args )
        {
            writeIndent();
            _out.appendFormat( format, args... );
            _out.append( '\n' );
            return *this;
        }

        // ------------------------------------------------------------------------------
        // 3) emit — 따옴표 / 이스케이프
        // ------------------------------------------------------------------------------
        /** @brief 이스케이프된 C++ 문자열 리터럴 `"..."` 을 만듭니다. */
        static string quoted( const string_view value )
        {
            StringBuilder<constant::buffer::kMax1024> b;
            b.appendFormat( "\"%#\"", escapeCppString( value ) );
            return b.toString();
        }

        /** @brief 빈 글이면 `nullptr`, 아니면 `quoted` 입니다(적지 않은 선택 글 칸을 서술자에 넣는 꼴). */
        static string quotedOrNull( const string_view value ) { return value.empty() ? string( "nullptr" ) : quoted( value ); }

        /** @brief C++ 문자열 리터럴에 넣을 수 있도록 특수문자를 이스케이프합니다. */
        static string escapeCppString( const string_view value )
        {
            StringBuilder<constant::buffer::kMax1024> escaped;
            for ( utf8 c : value )
            {
                switch ( c )
                {
                    case '\\':
                    {
                        escaped.append( "\\\\" );
                        break;
                    }
                    case '"':
                    {
                        escaped.append( "\\\"" );
                        break;
                    }
                    case '\n':
                    {
                        escaped.append( "\\n" );
                        break;
                    }
                    case '\r':
                    {
                        escaped.append( "\\r" );
                        break;
                    }
                    case '\t':
                    {
                        escaped.append( "\\t" );
                        break;
                    }
                    default:
                    {
                        escaped.append( c );
                        break;
                    }
                }
            }
            return escaped.toString();
        }

        // ------------------------------------------------------------------------------
        // 4) emit — C++ 식 조각(실수 리터럴 · 플래그 OR 식 · 집합체 칸 · 글 표)
        // ------------------------------------------------------------------------------
        /**
         * @brief 범위 경계 하나를 float32 글(`1.5f`)로 냅니다. 등록 단위의 허용 범위와 개발 전용 단위의 슬라이더 범위가 함께 쓴다.
         * @details 접미사 f 가 없으면 `0.100000` 은 double 이라, float32 멤버에 넣을 때 정밀도 손실 경고가 생성된 파일마다 난다.
         *          경계는 float32 가 되돌아오는 자릿수(9)로 낸다. 6 자리로 자르면 `Max = 6.2831853` 이 6.283185f 가 되어 2π 를 담은 값이 범위 밖이 된다.
         */
        static string floatLiteral( const float32 value )
        {
            StringBuilder<constant::buffer::kMax64> literal;
            literal.append( floatText( static_cast<float64>( value ) ) );
            if ( literal.view().find_first_of( ".eE" ) == string_view::npos )
                literal.append( ".0" );
            literal.append( 'f' );
            return literal.toString();
        }

        /** @brief float32 가 되돌아오는 자릿수(9)의 수 글(`1.5`)입니다. 레이아웃 스키마의 정규 문자열과 `floatLiteral` 이 같은 글을 쓴다. */
        static string floatText( const float64 value )
        {
            utf8 arrBuffer[constant::buffer::kMax64]{};
            if ( formatInto( arrBuffer, sizeof( arrBuffer ), "%.9g", value ).isTruncated() ) // 잘린 수는 다른 상수를 만든다
                SW_LOW_LEVEL_FATAL( "float literal does not fit %u bytes", static_cast<uint32>( sizeof( arrBuffer ) ) );
            return string( arrBuffer );
        }

        /** @brief 이름들로 문자열 리터럴 표 `static constexpr const ::utf8* <이름>[]` 을 씁니다(옛 이름 · 지운 이름). */
        void textTable( const string_view tableName, const vector<string>& listText )
        {
            StringBuilder<constant::buffer::kMax256> texts;
            for ( const string& text : listText )
            {
                texts.append( texts.size() > 0 ? ", " : "" );
                texts.append( quoted( text ) );
            }
            linef( "static constexpr const ::utf8* %#[] = { %# };", tableName, texts.view() );
        }

        /** @brief 플래그 이름들을 엔진 상수의 OR 식(`PropertyMetadataFlag::kReadOnly | …`)으로 만듭니다. 없으면 `0u` 입니다. */
        static string flagExpr( const vector<string>& listFlag, const utf8* pFlagStruct )
        {
            if ( listFlag.empty() )
                return string( "0u" );
            StringBuilder<constant::buffer::kMax256> b;
            for ( const string& flag : listFlag )
            {
                b.appendFormat( "%#%#::k%#", b.size() > 0 ? " | " : "", pFlagStruct, flag );
            }
            return b.toString();
        }

        /** @brief 열거자를 생성 코드의 식(`sw::ContainerKind::Map`)으로 씁니다. 열거자 글은 그 열거의 `toString` 이 준다(런타임 헤더에 식 변환을 따로 두지 않는다). */
        static string enumeratorExpr( const string_view qualifiedEnumName, const string_view enumeratorName )
        {
            StringBuilder<constant::buffer::kMax128> b;
            b.appendFormat( "%#::%#", qualifiedEnumName, enumeratorName );
            return string( b.view() );
        }

        /** @brief 집합체 칸(식, 엔진 쪽 기본값) 목록을 초기화 목록 글로 잇습니다. 뒤에서부터 기본값과 같은 칸은 뺀다 — 모두 기본값이면 빈 글입니다. */
        static string cellList( std::initializer_list<pair<string, string_view>> listCell )
        {
            size_t count = listCell.size();
            while ( count > 0 && string_view( ( listCell.begin() + ( count - 1 ) )->first ) == ( listCell.begin() + ( count - 1 ) )->second )
            {
                --count;
            }
            StringBuilder<constant::buffer::kMax512> b;
            for ( size_t index = 0; index < count; ++index )
            {
                b.append( index > 0 ? ", " : "" );
                b.append( ( listCell.begin() + index )->first );
            }
            return b.toString();
        }

    private:
        /** @brief 현재 들여쓰기만큼 탭을 출력합니다. */
        void writeIndent()
        {
            for ( uint8 indentIndex = 0; indentIndex < _indent; ++indentIndex )
            {
                _out.append( '\t' );
            }
        }

    private:
        CodeEmitBuffer& _out;
        uint8           _indent;
    };

    // ------------------------------------------------------------------------------
    // emit — 코드 생성 지시문 및 주석
    // ------------------------------------------------------------------------------
    namespace emitdirective
    {
        inline constexpr const utf8* kPragmaOnce    = "#pragma once";
        inline constexpr const utf8* kIfndefParser  = "#if !defined(__REFLECT_PARSER__)";
        inline constexpr const utf8* kEndif         = "#endif";
        inline constexpr const utf8* kIfNotShipping = "#if !defined( SW_SHIPPING )"; ///< 개발 구성에만 드는 생성 글(에디터 메타데이터 · 개발 구성 칸)
        inline constexpr const utf8* kNoEnumFlags   = "// no ENUM(Flags) in this target";
        /** @brief 생성 등록기를 담는 이름 공간 — C++ 만 아는 계약이라 설정에 두지 않는다. */
        inline constexpr const utf8* kGeneratedNsOpen  = "namespace sw::generated\n{\n";
        inline constexpr const utf8* kGeneratedNsClose = "} // namespace sw::generated\n\n";
    } // namespace emitdirective
} // namespace sw
