/**
 * @file FormatString.h
 * @brief 서식 글을 버퍼에 쓰는 함수 `formatstring` 입니다. 서식 함수는 이 이름 하나이고 대상은 버퍼와 고정 문자열 둘입니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Math/Math.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    template <typename T, uint32 N>
    class basic_fixed_string;

    /**
     * @brief `formatstring` 이 버퍼에 쓴 결과입니다. 길이는 모두 종료 문자를 뺀 바이트입니다.
     * @details 버퍼가 모자라도 끝까지 세므로 `getRequiredLength() + 1` 칸이면 한 번에 다 들어간다(`std::format_to_n` 의 `size`,
     *          `snprintf` 의 반환과 같다). 표시 · 로그 · 보고 글은 결과를 버려도 잘린 자리가 글에 보인다(표지). 잘린 글이 틀린 값이 되는
     *          자리(경로 · 키 · 식별자 · 와이어 글)는 `isTruncated()` 를 보고 실패로 다룬다.
     */
    class FormatResult
    {
    public:
        constexpr FormatResult( const uint32 length, const uint32 requiredLength ) noexcept
            : _length{ length }
            , _requiredLength{ requiredLength } {}

        /** @brief 버퍼에 실제로 쓴 바이트입니다(잘렸으면 표지까지). */
        [[nodiscard]] constexpr uint32 getLength() const noexcept { return _length; }
        /** @brief 자르지 않고 다 쓰려면 드는 바이트입니다. */
        [[nodiscard]] constexpr uint32 getRequiredLength() const noexcept { return _requiredLength; }
        /** @brief 버퍼가 모자라 뒤를 버렸으면 true 입니다. */
        [[nodiscard]] constexpr bool isTruncated() const noexcept { return _requiredLength > _length; }

    private:
        uint32 _length;
        uint32 _requiredLength;
    };

    /**
     * @brief `formatstring` 의 문법과 몸통입니다. 플레이스홀더는 두 종류입니다.
     * @details - `%#`: 옵션이 없는 순수 플레이스홀더다. 두 글자만 소비하고 뒤의 글자는 리터럴이다(`%#dB`, `%#x%#`, `%#.txt`).
     *          - printf 형식: 서식이 필요하면 이쪽을 쓴다. `%3d`, `%-20s`, `%08x`, `%.2f`, `%+d` 가 해당한다.
     *            플래그, 너비, 정밀도, 길이 수식어, 변환 문자를 printf 와 같이 읽지만 타입은 인자가 정한다(`%d` 에 문자열을 주면 문자열로 쓴다).
     *            공백 플래그(`% d`)는 없다.
     *          - `%%` 는 퍼센트 문자다. 알아볼 수 없는 `%…` 는 리터럴로 두고 인자를 소비하지 않는다.
     *          인자는 형식을 지운 배열(`Argument`)로 바꿔 몸통(FormatString.cpp) 하나가 쓴다. 헤더에는 정적 검사가 쓰는 문법 읽기(상수식)와 인자 바꾸기만 있다.
     * @note 인자 수는 Debug 빌드에서 실행 시점에 대조한다. 플레이스홀더를 소비하는 그 위치에서 확인하므로 따로 세는 단계가 없다.
     *       로그 매크로는 글자 상수 서식을 컴파일에서 대조한다(`Logger::Format`). 함수 형태의 컴파일 시점 검사는 C++17 에서 불가능하다(C++20 `consteval` 포맷 타입으로 옮길 때 추가한다). 실행 시점
     *       검사는 데이터에서 오는 포맷(지역화)까지 확인한다. Release 와 Shipping 에서는 아무것도 하지 않는다.
     */
    class FormatString
    {
        template <typename T, uint32 N>
        friend class basic_fixed_string;
        template <typename... Args>
        friend FormatResult formatstring( utf8* pBuffer, uint32 capacity, string_view format, const Args&... args ) noexcept;
        template <uint32 N, typename... Args>
        friend FormatResult formatstring( basic_fixed_string<utf8, N>& outValue, string_view format, const Args&... args ) noexcept;

    public:
        /** @brief 포맷이 소비할 인자 수입니다. `%#` 과 유효한 printf 서식은 각각 1개, `%%` 와 알 수 없는 `%…` 는 0개입니다. 실행 경로에서는 쓰지 않고 정적 검사가 씁니다. */
        static constexpr uint32 countPlaceholders( string_view format ) noexcept
        {
            uint32 count{ 0 };
            while ( true )
            {
                const PlaceholderMatch match = findNextPlaceholder( format );
                if ( match._position == string_view::npos )
                    return count;
                ++count;
                format = format.substr( match._position + match._length );
            }
        }

        /**
         * @brief 서식 옵션 없는 printf 변환(`%d` · `%i` · `%u` · `%s`, 길이 수식어 포함)이 있으면 true 입니다. 뜻이 `%#` 와 같고 타입은 인자가 정하므로 로그는 `%#` 하나만 쓴다(`SW_LOG_WRITE` 의 static_assert).
         */
        static constexpr bool hasBareConversion( string_view format ) noexcept
        {
            while ( true )
            {
                const PlaceholderMatch match = findNextPlaceholder( format );
                if ( match._position == string_view::npos )
                    return false;
                const string_view text = format.substr( match._position, match._length );
                const utf8        last = text[text.size() - 1];
                size_t            cursor{ 1 };
                skipFormatLengthModifier( text, cursor );
                const bool bPlainConversion = last == 'd' || last == 'i' || last == 'u' || last == 's';
                if ( cursor + 1 == text.size() && bPlainConversion )
                    return true;
                format = format.substr( match._position + match._length );
            }
        }

    private:
        /** @brief 실수의 표기입니다. */
        enum class FloatStyle : uint8
        {
            Fixed,
            Scientific, ///< `%e`: 지수 표기
            General,    ///< `%g`: 고정 · 지수 중 짧은 쪽, 자릿수는 유효 숫자
        };

        /** @brief 플레이스홀더 하나의 출력 옵션입니다. 기본값은 10 진수 · 오른쪽 정렬 · 가장 짧은 실수 표기입니다. */
        struct Specifier
        {
            static constexpr uint32 kMaxFieldValue        = 255; ///< 폭 · 정밀도 칸은 uint8 이다
            static constexpr uint8  kPrintfFloatPrecision = 6;   ///< 자릿수를 안 적은 `%f` 의 자릿수
            static constexpr uint8  kOctalBase            = 8;

            uint8      _width{ 0 }; ///< 0 이면 너비를 맞추지 않는다
            uint8      _precision{ 0 };
            uint8      _numberBase{ static_cast<uint8>( StringUtil::kDecimalBase ) };
            FloatStyle _floatStyle{ FloatStyle::Fixed };
            bool       _bHasPrecision{ false };
            bool       _bUpper{ false }; ///< 16 진수를 대문자로 쓴다
            bool       _bShowSign{ false };
            bool       _bLeftAlign{ false };
            bool       _bZeroPad{ false };
        };

        /** @brief 다음 플레이스홀더의 위치 · 길이와 그 위치에 쓸 옵션입니다. */
        struct PlaceholderMatch
        {
            size_t    _position = string_view::npos;
            size_t    _length{ 0 };
            Specifier _specifier{};
        };

        /** @brief 형식을 지운 서식 인자 하나입니다. 수는 복사하고 글 · 오류는 부르는 식이 끝날 때까지 사는 원본을 가리킵니다. */
        struct Argument
        {
            enum class Type : uint8
            {
                Signed, ///< `_integer` 를 int64 로 읽는다
                Unsigned,
                Character, ///< `utf8` 하나. 옵션이 없으면 글자, 있으면 수로 쓴다
                Float32,
                Float64,
                Pointer, ///< 글이 아닌 포인터의 주소(널은 `(null)`)
                Text,
                WideText,
                Error, ///< `문장: 대상` 한 꼴(대상이 비면 문장만)
            };

            union
            {
                uint64       _integer;
                float32      _float32;
                float64      _float64;
                const utf8*  _pText;
                const utf16* _pWideText;
                const Error* _pError;
            };
            size_t _textSize{ 0 };
            uint32 _arrayTextLength{ 0 }; ///< 글자 배열 인자가 담을 수 있는 최대 바이트. 배열이 아니면 0
            Type   _type{ Type::Signed };
            uint8  _bKnownLength : 1; ///< 쓰는 글의 길이 상한을 형식만으로 아는가(정수 · 열거 · bool · 글자 하나 · 글이 아닌 포인터 · 글자 배열). 실수는 고정소수점이 309 자리까지 늘어 아니다

            constexpr Argument() noexcept
                : _integer{ 0 }
                , _bKnownLength{ SW_TRUE }
            {
            }
        };

        /** @brief 표시 글을 `string_view toString() const` 로 내는 형식(`hashed_string` — 빈 이름은 "None")이 아니면 false 입니다. */
        template <typename T, typename = void>
        struct HasDisplayText : std::false_type
        {
        };
        template <typename T>
        struct HasDisplayText<T, std::enable_if_t<std::is_same_v<decltype( std::declval<const T&>().toString() ), string_view>>> : std::true_type
        {
        };

        /** @brief 쓰는 중인 버퍼입니다. 몸통은 FormatString.cpp 에만 있습니다. */
        class Writer;

        static Argument makeText( const string_view text ) noexcept
        {
            Argument argument{};
            argument._type         = Argument::Type::Text;
            argument._pText        = text.data();
            argument._textSize     = text.size();
            argument._bKnownLength = SW_FALSE;
            return argument;
        }

        static Argument makeWideText( const wstring_view text ) noexcept
        {
            Argument argument{};
            argument._type         = Argument::Type::WideText;
            argument._pWideText    = text.data();
            argument._textSize     = text.size();
            argument._bKnownLength = SW_FALSE;
            return argument;
        }

        /** @brief 정수 @p value 의 인자입니다. 부호 있는 형식은 부호를 넓혀 담습니다. */
        template <typename TInteger>
        static Argument makeInteger( const TInteger value ) noexcept
        {
            Argument argument{};
            argument._type = std::is_signed_v<TInteger> ? Argument::Type::Signed : Argument::Type::Unsigned;
            // NOLINTNEXTLINE(bugprone-signed-char-misuse): 부호를 넓혀 담는 것이 뜻이다(`Signed` 는 int64 로 되읽어 -1 이 -1 로 찍힌다)
            argument._integer = static_cast<uint64>( value );
            return argument;
        }

        /** @brief @p value 를 형식을 지운 인자로 바꿉니다. 널 글 포인터는 `(null)` 이고, 글로 바꿀 수 없는 형식은 컴파일 오류입니다. */
        template <typename T>
        static Argument makeArgument( const T& value ) noexcept
        {
            using TValue = std::decay_t<T>;
            Argument argument{};
            if constexpr ( std::is_same_v<TValue, utf8> )
            {
                argument       = makeInteger( static_cast<int64>( value ) );
                argument._type = Argument::Type::Character;
            }
            else if constexpr ( std::is_enum_v<TValue> )
            {
                // 열거형은 바탕 타입으로 바꿔 부호를 살린다. 열거형 그대로면 `is_signed_v<Enum>` 이 늘 거짓이라 -1 인 값이 18446744073709551615 로 찍힌다.
                argument = makeInteger( static_cast<std::underlying_type_t<TValue>>( value ) );
            }
            else if constexpr ( std::is_integral_v<TValue> )
            {
                argument = makeInteger( value );
            }
            else if constexpr ( std::is_same_v<TValue, float32> )
            {
                argument._type         = Argument::Type::Float32;
                argument._float32      = value;
                argument._bKnownLength = SW_FALSE;
            }
            else if constexpr ( std::is_same_v<TValue, float64> )
            {
                argument._type         = Argument::Type::Float64;
                argument._float64      = value;
                argument._bKnownLength = SW_FALSE;
            }
            else if constexpr ( std::is_null_pointer_v<TValue> )
            {
                argument._type = Argument::Type::Pointer;
            }
            else if constexpr ( std::is_same_v<TValue, Error> )
            {
                argument._type         = Argument::Type::Error;
                argument._pError       = &value;
                argument._bKnownLength = SW_FALSE;
            }
            else if constexpr ( std::is_pointer_v<TValue> )
            {
                using TPointee      = std::remove_cv_t<std::remove_pointer_t<TValue>>;
                const auto pPointer = value; // 배열은 첫 원소의 포인터가 된다
                if constexpr ( std::is_same_v<TPointee, utf8> )
                {
                    argument = makeText( pPointer == nullptr ? string_view{ "(null)" } : string_view{ pPointer } );
                    if constexpr ( std::is_array_v<T> )
                    {
                        argument._arrayTextLength = static_cast<uint32>( std::extent_v<T> ) - kTerminatorLength;
                        argument._bKnownLength    = SW_TRUE;
                    }
                }
                else if constexpr ( std::is_same_v<TPointee, utf16> )
                {
                    argument = pPointer == nullptr ? makeText( "(null)" ) : makeWideText( pPointer );
                }
                else
                {
                    argument._type    = Argument::Type::Pointer;
                    argument._integer = static_cast<uint64>( reinterpret_cast<uintptr_t>( pPointer ) );
                }
            }
            else if constexpr ( HasDisplayText<TValue>::value )
            {
                argument = makeText( value.toString() ); // 이름은 표시 글로 쓴다 — 빈 이름은 "None"(FName 의 ToString). `c_str()` 을 넘기면 빈 글이다
            }
            else if constexpr ( std::is_constructible_v<string_view, const T&> )
            {
                argument = makeText( string_view( value ) );
            }
            else if constexpr ( std::is_constructible_v<wstring_view, const T&> )
            {
                argument = makeWideText( wstring_view( value ) );
            }
            else
            {
                // 문자열로 바꿀 수 없는 타입은 컴파일 오류다. 호출하는 쪽에서 toString() 을 거친다. sizeof(T)==0 은 T 에 의존하는 항상 거짓인 조건이다.
                static_assert( sizeof( T ) == 0, "formatstring: string 으로 변환할 수 없는 타입입니다 - toString() 을 거치십시오" );
            }
            return argument;
        }

        /**
         * @brief 서식 글을 @p pBuffer 에 쓰고, 넘치면 글자 경계에서 잘라 끝에 잘림 표지(`constant::log::kTruncatedMarker`)를 붙입니다.
         * @details 글 인자가 쓰는 칸 안을 가리키면 멈춘다(쓰는 동안 그 인자를 읽으면 앞에 쓴 글이 섞인다).
         */
        SW_API static FormatResult write( utf8* pBuffer, uint32 capacity, string_view format, const Argument* pArgument, uint32 argumentCount ) noexcept;
        /**
         * @brief 고정 문자열의 배열 @p pBuffer 에 `write` 하고 꼬리를 0 으로 채웁니다(`size()` 의 계약).
         * @details 인자마다 길이 상한을 형식만으로 알고 글자 배열 인자를 다 담아도 용량 안인데 넘치면, 서식 글과 수의 자릿수에 견줘 용량을 작게 잡은 코드라 멈춘다(`SW_LOW_LEVEL_FATAL`).
         *          멈추기 전에 로그로도 한 줄을 남기므로 로그 백엔드 안에서 부르면 재귀한다. 서식 글을 함께 적는다(배포 빌드의 크래시 스택은 인라인된 호출처를 잃는다).
         */
        SW_API static FormatResult writeFixed( utf8* pBuffer, uint32 capacity, string_view format, const Argument* pArgument, uint32 argumentCount ) noexcept;
        /**
         * @brief 잘린 글(@p pBuffer 의 앞 @p length 바이트, @p capacity 는 종료 문자를 넣은 칸 수)의 끝을 잘림 표지로 바꾸고 새 길이를 돌려줍니다.
         * @details 표지 자리는 글자 경계까지 물려 비운다(`floorToUTF8Boundary`). 칸이 표지보다 작으면 자른 글 그대로 둔다.
         */
        SW_API static uint32 writeTruncatedMarker( utf8* pBuffer, uint32 capacity, uint32 length ) noexcept;

        /** @brief 폭 · 정밀도 숫자 열을 @p inoutCursor 부터 읽습니다. 칸(uint8)을 넘으면 끝 값입니다. */
        static constexpr uint8 parseFieldValue( string_view format, size_t& inoutCursor ) noexcept
        {
            uint32 value{ 0 };
            while ( inoutCursor < format.size() && CharUtil::isDigit( format[inoutCursor] ) )
            {
                value = MathUtil::min( value * static_cast<uint32>( StringUtil::kDecimalBase ) + static_cast<uint32>( format[inoutCursor] - '0' ), Specifier::kMaxFieldValue );
                ++inoutCursor;
            }
            return static_cast<uint8>( value );
        }

        /** @brief 길이 수식어(`ll` `l` `z` `h` `j` `t`)를 읽고 버립니다. 값의 타입은 인자가 정합니다. */
        static constexpr void skipFormatLengthModifier( string_view format, size_t& inoutCursor ) noexcept
        {
            if ( inoutCursor + 1 < format.size() && format.substr( inoutCursor, 2 ) == "ll" )
            {
                inoutCursor += 2;
                return;
            }
            if ( inoutCursor >= format.size() )
                return;
            const utf8 modifier        = format[inoutCursor];
            const bool bLengthModifier = modifier == 'l' || modifier == 'z' || modifier == 'h' || modifier == 'j' || modifier == 't';
            if ( bLengthModifier )
                ++inoutCursor;
        }

        /**
         * @brief 변환 문자 하나를 읽습니다. 진법 · 실수 표기 지정자는 @p outSpecifier 로 옮기고, 나머지 변환 문자는 타입이 인자에서 오므로 읽고 버립니다.
         * @return 변환 문자가 아니면 false 입니다.
         */
        [[nodiscard]] static constexpr bool applyFormatConversion( utf8 conversion, Specifier& outSpecifier ) noexcept
        {
            switch ( conversion )
            {
                case 'x':
                case 'X':
                case 'p':
                {
                    outSpecifier._numberBase = static_cast<uint8>( StringUtil::kHexBase );
                    outSpecifier._bUpper     = conversion == 'X';
                    return true;
                }
                case 'o':
                {
                    outSpecifier._numberBase = Specifier::kOctalBase;
                    return true;
                }
                case 'f':
                case 'F':
                case 'g':
                case 'G':
                case 'e':
                case 'E':
                {
                    if ( conversion == 'g' || conversion == 'G' )
                        outSpecifier._floatStyle = FloatStyle::General;
                    else if ( conversion == 'e' || conversion == 'E' )
                        outSpecifier._floatStyle = FloatStyle::Scientific;
                    // printf 실수 서식은 자릿수를 안 적으면 여섯 자리다. 자릿수 없는 `%#` 는 가장 짧은 왕복 표기다(`to_string` 과 같다).
                    if ( outSpecifier._bHasPrecision == false )
                    {
                        outSpecifier._precision     = Specifier::kPrintfFloatPrecision;
                        outSpecifier._bHasPrecision = true;
                    }
                    return true;
                }
                case 'd':
                case 'i':
                case 'u':
                case 's':
                case 'c':
                {
                    return true;
                }
                default:
                {
                    return false; // 서식이 아니다
                }
            }
        }

        /**
         * @brief `%` 뒤의 printf 서식 `[flags] [width] [.precision] [length] conversion` 을 읽어 @p outSpecifier 로 옮깁니다.
         * @details `#` 과 공백은 플래그가 아니다. `%#` 은 `findNextPlaceholder` 가 두 글자만 소비하는 순수 플레이스홀더라 여기로 오지 않고, 공백을 받으면 `% Failed` 의 'F' 가 변환 문자로 읽힌다.
         * @param format `%` 바로 다음부터 남은 문자열
         * @return 소비한 길이(`%` 포함). 서식이 아니면 0
         */
        static constexpr size_t parseFormatSpecifier( string_view format, Specifier& outSpecifier ) noexcept
        {
            size_t cursor{ 0 };
            for ( ; cursor < format.size(); ++cursor )
            {
                const utf8 flag = format[cursor];
                if ( flag == '-' )
                    outSpecifier._bLeftAlign = true;
                else if ( flag == '+' )
                    outSpecifier._bShowSign = true;
                else if ( flag == '0' )
                    outSpecifier._bZeroPad = true;
                else
                    break;
            }
            outSpecifier._width = parseFieldValue( format, cursor );
            if ( cursor < format.size() && format[cursor] == '.' )
            {
                ++cursor; // 정밀도는 printf 규약 그대로다(`%.f` 는 정밀도 0)
                outSpecifier._precision     = parseFieldValue( format, cursor );
                outSpecifier._bHasPrecision = true;
            }
            skipFormatLengthModifier( format, cursor );
            if ( cursor >= format.size() || applyFormatConversion( format[cursor], outSpecifier ) == false )
                return 0;
            return cursor + 2; // `%` + 여기까지
        }

        /** @brief 다음 플레이스홀더를 찾습니다. */
        static constexpr PlaceholderMatch findNextPlaceholder( string_view format ) noexcept
        {
            size_t charIndex{ 0 };
            // 한 글자씩 훑지 않고 '%' 를 바로 찾는다. find 는 memchr 로 처리된다. 포맷 문자열은 대개 리터럴이 길고 플레이스홀더가
            // 드물어서, 한 글자씩 훑으면 그것이 이 함수 시간의 대부분이 된다.
            while ( ( charIndex = format.find( '%', charIndex ) ) != string_view::npos && charIndex + 1 < format.size() )
            {
                // `%%` 는 리터럴 퍼센트다.
                if ( format[charIndex + 1] == '%' )
                {
                    charIndex += 2;
                    continue;
                }

                // `%#` 은 순수 플레이스홀더다. 두 글자만 소비하고 뒤는 리터럴이다. 서식이 필요하면 printf 형식을 쓴다.
                PlaceholderMatch match{};
                match._position = charIndex;
                match._length   = format[charIndex + 1] == '#' ? 2 : parseFormatSpecifier( format.substr( charIndex + 1 ), match._specifier );
                if ( match._length > 0 )
                    return match;

                // 알아볼 수 없는 `%…` 는 서식이 아니다. `%` 를 리터럴로 두고 인자를 소비하지 않는다(소비하면 뒤의 인자가 밀린다).
                ++charIndex;
            }
            return PlaceholderMatch{};
        }

    private:
        /** @brief 종료 문자 `\0` 한 칸입니다. 버퍼 칸 수와 글 길이를 오갈 때 씁니다. */
        static constexpr uint32 kTerminatorLength = 1;
    };

    /**
     * @brief 서식에 맞춘 글을 @p pBuffer 에 쓰고 결과(쓴 길이 · 다 쓰는 데 드는 길이)를 돌려줍니다. 문법은 `FormatString` 입니다.
     * @details 넘치면 글자 경계에서 잘라 끝에 잘림 표지(`constant::log::kTruncatedMarker`)를 붙인다. 표시 · 로그 · 보고 글은 결과를 버려도 된다.
     *          잘린 글이 틀린 값이 되는 자리(경로 · 키 · 식별자 · 와이어 글)는 `isTruncated()` 를 보거나 `StringBuilder` 로 쓴다.
     * @param pBuffer 결과를 담을 버퍼. @p capacity 가 0 이면 nullptr 이어도 된다(길이만 잰다)
     * @param capacity 종료 문자를 넣은 버퍼 칸 수
     * @param format 서식 문자열(예: "Value = %#")
     * @param args 가변 인자
     */
    template <typename... Args>
    FormatResult formatstring( utf8* pBuffer, uint32 capacity, string_view format, const Args&... args ) noexcept
    {
        // 인자가 없어도 배열은 있어야 하므로 빈 칸 하나를 뒤에 둔다
        const FormatString::Argument arrArgument[] = { FormatString::makeArgument( args )..., FormatString::Argument{} };
        return FormatString::write( pBuffer, capacity, format, arrArgument, sizeof...( args ) );
    }

    /**
     * @brief 서식 글을 고정 문자열 @p outValue 에 대입하고 결과를 돌려줍니다. 용량은 형식에서 얻습니다. 부르는 쪽이 `fixed_string.h` 를 include 합니다.
     * @details 넘치면 글자 경계에서 잘라 끝에 잘림 표지를 붙인다. 표시 · 로그 · 보고 글은 결과를 버려도 되고, 잘린 글이 틀린 값이 되는 자리(키 · 경로 · 와이어 글)는
     *          `isTruncated()` 를 보거나 `StringBuilder` 로 쓴다(언리얼 `TStringBuilder` 처럼 힙으로 늘어난다).
     *          길이 상한을 형식으로 아는 인자(정수 · 열거 · 글자 배열)만 넘겼는데 넘치면 용량을 작게 잡은 코드라 멈춘다(`FormatString::writeFixed`).
     *          서식 멤버로 감싸지 않고 자유 함수로 둔다(사용자 결정 2026-12-05 · 12-22 · 12-29).
     */
    template <uint32 N, typename... Args>
    FormatResult formatstring( basic_fixed_string<utf8, N>& outValue, string_view format, const Args&... args ) noexcept
    {
        const FormatString::Argument arrArgument[] = { FormatString::makeArgument( args )..., FormatString::Argument{} };
        return FormatString::writeFixed( outValue.data(), N + 1, format, arrArgument, sizeof...( args ) );
    }
} // namespace sw
