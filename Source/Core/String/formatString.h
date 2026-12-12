/**
 * @file formatString.h
 * @brief printf 스타일 포맷 도우미입니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Math/BitUtil.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"

namespace sw
{

    // ------------------------------------------------------------------------------
    // 1) Format. 정밀도, 너비, 기수, 정렬을 정한다. Fmt(value, Format) 으로 인자마다 지정한다.
    // ------------------------------------------------------------------------------
    /** @brief %# 플레이스홀더에 붙는 출력 옵션입니다. */
    class Format
    {
        friend class FormatString;

    public:
        /** @brief 너비 안에서의 정렬 방식입니다. */
        enum class Alignment : uint8
        {
            Right,
            Left
        };

        /** @brief 정수의 기수입니다. HexUpper 는 대문자 A-F 입니다. */
        enum class Base : uint8
        {
            Binary   = 2,
            Octal    = 8,
            Decimal  = 10,
            Hex      = 16,
            HexUpper = 17
        };

        /** @brief 너비를 채울 문자입니다. */
        enum class Padding : uint8
        {
            Space,
            Zero
        };

    private:
        /** @brief 정밀도·너비·플래그·기수를 한곳에 둡니다. */
        struct FormatData
        {
            /** @brief 지정된 옵션 비트입니다. */
            enum class Flags : uint8
            {
                None             = 0,
                Precision        = BitUtil::bit( 0 ),
                Width            = BitUtil::bit( 1 ),
                ShowSign         = BitUtil::bit( 2 ),
                LeftAlign        = BitUtil::bit( 3 ),
                ZeroPad          = BitUtil::bit( 4 ),
                ShowBoolAsString = BitUtil::bit( 5 ),
                FloatGeneral     = BitUtil::bit( 6 ), ///< `%g`: 고정 · 지수 중 짧은 쪽, 자릿수는 유효 숫자
                FloatScientific  = BitUtil::bit( 7 ), ///< `%e`: 지수 표기
            };

            uint8 _precision = 6;
            uint8 _width{ 0 };
            Flags _flags = Flags::None;
            Base  _base  = Base::Decimal;

            /** @brief 플래그가 켜져 있는지 반환합니다. */
            constexpr bool hasFlag( Flags flag ) const noexcept { return ( static_cast<uint8>( _flags ) & static_cast<uint8>( flag ) ) != 0; }
            /** @brief 플래그를 켭니다. */
            constexpr void setFlag( Flags flag ) noexcept { _flags = static_cast<Flags>( static_cast<uint8>( _flags ) | static_cast<uint8>( flag ) ); }
            /** @brief 플래그를 끕니다. */
            constexpr void clearFlag( Flags flag ) noexcept { _flags = static_cast<Flags>( static_cast<uint8>( _flags ) & ~static_cast<uint8>( flag ) ); }
        };

    public:
        /** @brief 기본값은 정밀도 6, 10진수, 오른쪽 정렬입니다. */
        constexpr Format() noexcept = default;

        /** @brief 소수점 아래 자릿수를 지정합니다. */
        constexpr explicit Format( const int32 precision ) noexcept
        {
            _data._precision = static_cast<uint8>( MathUtil::clamp( precision, 0, 255 ) );
            _data.setFlag( FormatData::Flags::Precision );
        }

        /** @brief 정수 기수를 지정합니다. */
        constexpr explicit Format( const Base base ) noexcept { _data._base = base; }

        /** @brief 너비와 정렬을 지정합니다. */
        constexpr Format( const int32 width, const Alignment align ) noexcept
        {
            _data._width = static_cast<uint8>( MathUtil::clamp( width, 0, 255 ) );
            _data.setFlag( FormatData::Flags::Width );
            if ( align == Alignment::Left )
                _data.setFlag( FormatData::Flags::LeftAlign );
        }

        /** @brief 너비와 채움 문자를 지정합니다. */
        constexpr Format( const int32 width, const Padding pad ) noexcept
        {
            _data._width = static_cast<uint8>( MathUtil::clamp( width, 0, 255 ) );
            _data.setFlag( FormatData::Flags::Width );
            if ( pad == Padding::Zero )
                _data.setFlag( FormatData::Flags::ZeroPad );
        }

        /** @brief 정밀도를 정합니다. */
        constexpr Format& precision( const int32 precision ) noexcept
        {
            _data._precision = static_cast<uint8>( MathUtil::clamp( precision, 0, 255 ) );
            _data.setFlag( FormatData::Flags::Precision );
            return *this;
        }

        /** @brief 너비를 정합니다. */
        constexpr Format& width( const int32 width ) noexcept
        {
            _data._width = static_cast<uint8>( MathUtil::clamp( width, 0, 255 ) );
            _data.setFlag( FormatData::Flags::Width );
            return *this;
        }

        /** @brief 왼쪽 정렬로 정합니다. */
        constexpr Format& leftAlign() noexcept
        {
            _data.setFlag( FormatData::Flags::LeftAlign );
            return *this;
        }

        /** @brief 오른쪽 정렬로 정합니다. */
        constexpr Format& rightAlign() noexcept
        {
            _data.clearFlag( FormatData::Flags::LeftAlign );
            return *this;
        }

        /** @brief 0 으로 채우도록 정합니다. */
        constexpr Format& zeroPad() noexcept
        {
            _data.setFlag( FormatData::Flags::ZeroPad );
            return *this;
        }

        /** @brief 공백으로 채우도록 정합니다. */
        constexpr Format& spacePad() noexcept
        {
            _data.clearFlag( FormatData::Flags::ZeroPad );
            return *this;
        }

        /** @brief 부호를 표시하도록 정합니다. */
        constexpr Format& showSign() noexcept
        {
            _data.setFlag( FormatData::Flags::ShowSign );
            return *this;
        }

        /** @brief 부호를 숨기도록 정합니다. */
        constexpr Format& hideSign() noexcept
        {
            _data.clearFlag( FormatData::Flags::ShowSign );
            return *this;
        }

        /** @brief bool 값을 문자열(true/false)로 표시하도록 정합니다. */
        constexpr Format& showBoolAsString() noexcept
        {
            _data.setFlag( FormatData::Flags::ShowBoolAsString );
            return *this;
        }

        /** @brief 실수를 `%g` 처럼(고정 · 지수 중 짧은 쪽, 자릿수는 유효 숫자) 씁니다. */
        constexpr Format& floatGeneral() noexcept
        {
            _data.setFlag( FormatData::Flags::FloatGeneral );
            return *this;
        }

        /** @brief 실수를 `%e` 처럼 지수 표기로 씁니다. */
        constexpr Format& floatScientific() noexcept
        {
            _data.setFlag( FormatData::Flags::FloatScientific );
            return *this;
        }

        /** @brief bool 값을 숫자(1/0)로 표시하도록 정합니다. */
        constexpr Format& showBoolAsNumber() noexcept
        {
            _data.clearFlag( FormatData::Flags::ShowBoolAsString );
            return *this;
        }

        /** @brief 16진수 소문자로 표시합니다. */
        constexpr Format& hex() noexcept
        {
            _data._base = Base::Hex;
            return *this;
        }

        /** @brief 16진수 대문자로 표시합니다. */
        constexpr Format& hexUpper() noexcept
        {
            _data._base = Base::HexUpper;
            return *this;
        }

        /** @brief 2진수로 표시합니다. */
        constexpr Format& binary() noexcept
        {
            _data._base = Base::Binary;
            return *this;
        }

        /** @brief 8진수로 표시합니다. */
        constexpr Format& octal() noexcept
        {
            _data._base = Base::Octal;
            return *this;
        }

        /** @brief 10진수로 표시합니다. */
        constexpr Format& decimal() noexcept
        {
            _data._base = Base::Decimal;
            return *this;
        }

        /** @brief 정밀도를 지정했는지 반환합니다. */
        constexpr bool hasPrecision() const noexcept { return _data.hasFlag( FormatData::Flags::Precision ); }
        /** @brief 너비를 지정했는지 반환합니다. */
        constexpr bool hasWidth() const noexcept { return _data.hasFlag( FormatData::Flags::Width ); }
        /** @brief 부호를 표시하는지 반환합니다. */
        constexpr bool isShowSign() const noexcept { return _data.hasFlag( FormatData::Flags::ShowSign ); }
        /** @brief 왼쪽 정렬인지 반환합니다. */
        constexpr bool isLeftAlign() const noexcept { return _data.hasFlag( FormatData::Flags::LeftAlign ); }
        /** @brief 0 으로 채우는지 반환합니다. */
        constexpr bool isZeroPad() const noexcept { return _data.hasFlag( FormatData::Flags::ZeroPad ); }
        /** @brief 실수를 `%g` 로 쓰는지 반환합니다. */
        constexpr bool isFloatGeneral() const noexcept { return _data.hasFlag( FormatData::Flags::FloatGeneral ); }
        /** @brief 실수를 `%e` 로 쓰는지 반환합니다. */
        constexpr bool isFloatScientific() const noexcept { return _data.hasFlag( FormatData::Flags::FloatScientific ); }
        /** @brief bool 을 문자열로 표시하는지 반환합니다. */
        constexpr bool isShowBoolAsString() const noexcept { return _data.hasFlag( FormatData::Flags::ShowBoolAsString ); }
        /** @brief 정밀도를 반환합니다. */
        constexpr int32 getPrecision() const noexcept { return _data._precision; }
        /** @brief 너비를 반환합니다. */
        constexpr int32 getWidth() const noexcept { return _data._width; }
        /** @brief 기수를 반환합니다. */
        constexpr Base getBase() const noexcept { return _data._base; }

    private:
        FormatData _data;
    };
} // namespace sw

namespace sw
{
    // ------------------------------------------------------------------------------
    // 2) FormattedValue / Fmt. 값과 Format 을 인자 하나로 묶는다.
    // ------------------------------------------------------------------------------
    template <typename T>
    /** @brief 값과 Format 을 같이 넘길 때 씁니다. */
    class FormattedValue
    {
    public:
        /** @brief 값을 옮겨 받아 만듭니다. */
        constexpr FormattedValue( T&& value, const Format& format ) noexcept
            : _value{ std::forward<T>( value ) }
            , _format{ format } {}

        /** @brief 포맷할 값입니다. */
        constexpr T getValue() const noexcept { return _value; }
        /** @brief 이 값에 적용할 Format 입니다. */
        constexpr const Format& getFormat() const noexcept { return _format; }

    private:
        T      _value;
        Format _format;
    };
} // namespace sw

namespace sw
{
    /** @brief 값과 포맷 설정을 묶어 FormattedValue 를 만드는 도우미 함수입니다. */
    template <typename T>
    constexpr FormattedValue<T> Fmt( T&& value, const Format& format ) noexcept
    {
        return FormattedValue<T>( std::forward<T>( value ), format );
    }

    /**
     * @brief `formatInto` 가 버퍼에 쓴 결과입니다. 길이는 모두 종료 문자를 뺀 바이트입니다.
     * @details 버퍼가 모자라도 끝까지 세므로 `getRequiredLength() + 1` 칸이면 한 번에 다 들어간다(`std::format_to_n` 의 `size`,
     *          `snprintf` 의 반환과 같다). 잘린 글은 UTF-8 글자 경계에서 끝난다. 형식에 `[[nodiscard]]` 를 붙여 잘림을 버리는 호출이 경고로 드러난다.
     */
    class [[nodiscard]] FormatResult
    {
    public:
        constexpr FormatResult( const uint32 length, const uint32 requiredLength ) noexcept
            : _length{ length }
            , _requiredLength{ requiredLength } {}

        /** @brief 버퍼에 실제로 쓴 바이트입니다. */
        [[nodiscard]] constexpr uint32 getLength() const noexcept { return _length; }
        /** @brief 자르지 않고 다 쓰려면 드는 바이트입니다. */
        [[nodiscard]] constexpr uint32 getRequiredLength() const noexcept { return _requiredLength; }
        /** @brief 버퍼가 모자라 뒤를 버렸으면 true 입니다. */
        [[nodiscard]] constexpr bool isTruncated() const noexcept { return _requiredLength > _length; }

    private:
        uint32 _length;
        uint32 _requiredLength;
    };

    // ------------------------------------------------------------------------------
    // 3) FormatString. %# 를 인자로 바꿔 버퍼에 쓴다.
    //    자유 함수 formatInto 가 이 static 함수를 부른다.
    // ------------------------------------------------------------------------------
    /**
     * @brief 포맷 문자열을 버퍼에 씁니다. 플레이스홀더는 두 종류입니다.
     * @details - `%#`: 옵션이 없는 순수 플레이스홀더다. 두 글자만 소비하고 뒤의 글자는 리터럴이다(`%#dB`, `%#x%#`, `%#.txt`).
     *          - printf 형식: 서식이 필요하면 이쪽을 쓴다. `%3d`, `%-20s`, `%08x`, `%.2f`, `%+d` 가 해당한다.
     *            플래그, 너비, 정밀도, 길이 수식어, 변환 문자를 printf 와 같이 읽지만 타입은 인자가 정한다(`%d` 에 문자열을 주면 문자열로 쓴다).
     *            공백 플래그(`% d`)는 없다.
     *          - `%%` 는 퍼센트 문자다. 알아볼 수 없는 `%…` 는 리터럴로 두고 인자를 소비하지 않는다.
     *          - 값 쪽 서식은 `Fmt( value, Format()... )` 로도 줄 수 있다.
     * @note 인자 수는 Debug 빌드에서 실행 시점에 대조한다. 플레이스홀더를 소비하는 그 위치에서 확인하므로 따로 세는 단계가 없다.
     *       로그 매크로는 글자 상수 서식을 컴파일에서 대조한다(`LogFormatCheck`). 함수 형태의 컴파일 시점 검사는 C++17 에서 불가능하다(C++20 `consteval` 포맷 타입으로 옮길 때 추가한다). 실행 시점
     *       검사는 데이터에서 오는 포맷(지역화)까지 확인한다. Release 와 Shipping 에서는 아무것도 하지 않는다.
     */
    class FormatString
    {
    public:
        /**
         * @brief 포맷 문자열을 @p pBuffer 에 쓰고 쓴 길이 · 다 쓰는 데 드는 길이를 돌려줍니다.
         * @details @p capacity 는 종료 문자를 넣은 칸 수다. 0 이면 아무것도 쓰지 않고 길이만 잰다(`snprintf( nullptr, 0, … )` 와 같다).
         *          칸이 있는데 버퍼가 없으면 호출하는 쪽의 결함이라 멈춘다.
         */
        template <typename... Args>
        static FormatResult formatInto( utf8* SW_RESTRICT pBuffer, uint32 capacity, string_view format, Args&&... args ) noexcept
        {
            if ( pBuffer == nullptr && capacity > 0 )
                SW_LOW_LEVEL_FATAL( "formatInto: null buffer with capacity %u", capacity );

            Sink sink{ pBuffer, capacity };
            if constexpr ( sizeof...( args ) > 0 )
            {
                formatInternal( sink, format, std::forward<Args>( args )... );
            }
            else
            {
                // 인자가 없으니 플레이스홀더도 없어야 한다. 있으면 호출하는 쪽이 인자를 빠뜨린 것이다.
#if defined( SW_DO_CHECKS )
                if ( findNextPlaceholder( format )._position != string_view::npos )
                    reportArgumentMismatch( format, "placeholders but no arguments" );
#endif
                write( sink, format );
            }

            if ( capacity > 0 )
                pBuffer[sink._length] = '\0';
            return FormatResult{ sink._length, sink._requiredLength };
        }

        /** @brief 플레이스홀더 수와 인자 수가 어긋난 호출을 Debug 에서 멈춥니다. 어느 포맷인지 stderr 에 출력하고(로거는 재귀가 되므로 쓸 수 없습니다) 디버그 브레이크를 겁니다. */
        static void reportArgumentMismatch( string_view format, const utf8* pReason ) noexcept
        {
            (void)std::fputs( "[formatInto] argument/placeholder mismatch (", stderr );
            (void)std::fputs( pReason, stderr );
            (void)std::fputs( "): \"", stderr );
            (void)std::fwrite( format.data(), 1, format.size(), stderr );
            (void)std::fputs( "\"\n", stderr );
            (void)std::fflush( stderr );
            SW_ASSERT( false && "formatInto: argument/placeholder mismatch" );
        }

        /** @brief 포맷이 소비할 인자 수입니다. `%#` 과 유효한 printf 서식은 각각 1개, `%%` 와 알 수 없는 `%…` 는 0개입니다. 실행 경로에서는 쓰지 않고 테스트의 static_assert 용입니다. */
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

        /**
         * @brief 인자 @p T 가 쓰는 글의 길이 상한을 형식만으로 아는가입니다. 수 · 열거 · bool · 글자 하나 · 글이 아닌 포인터 · UTF-8 글자 배열(글자 상수)과 그것을 감싼 `Fmt` 입니다.
         * @details 글 포인터 · `string_view` · `string` · `fixed_string` · 이름(`toString()`)은 실행 때 길이가 정해지므로 아니다. `fixed_string::assignFormat` 이 이것으로 인자를 거른다.
         */
        template <typename T>
        static constexpr bool isKnownLengthArgument() noexcept
        {
            using TValue = std::remove_cv_t<std::remove_reference_t<T>>;
            if constexpr ( is_formatted_value_v<TValue> )
                return isKnownLengthArgument<decltype( std::declval<const TValue&>().getValue() )>();
            else if constexpr ( std::is_array_v<TValue> )
                return std::is_same_v<std::remove_cv_t<std::remove_extent_t<TValue>>, utf8>;
            else if constexpr ( std::is_pointer_v<TValue> )
                return std::is_same_v<std::remove_cv_t<std::remove_pointer_t<TValue>>, utf8> == false && std::is_same_v<std::remove_cv_t<std::remove_pointer_t<TValue>>, utf16> == false;
            else
                return std::is_arithmetic_v<TValue> || std::is_enum_v<TValue> || std::is_null_pointer_v<TValue>;
        }

        /** @brief 글자 배열 인자(@p T, `Fmt` 로 감싼 것 포함)가 담을 수 있는 최대 바이트입니다. 배열이 아니면 0 입니다. */
        template <typename T>
        static constexpr uint32 getArrayTextLength() noexcept
        {
            using TValue = std::remove_cv_t<std::remove_reference_t<T>>;
            if constexpr ( is_formatted_value_v<TValue> )
                return getArrayTextLength<decltype( std::declval<const TValue&>().getValue() )>();
            else if constexpr ( std::is_array_v<TValue> && std::extent_v<TValue> > 0 )
                return static_cast<uint32>( std::extent_v<TValue> ) - kTerminatorLength;
            else
                return 0;
        }

        /** @brief 표시 · 로그 · 보고 글이 잘렸을 때 끝에 붙는 표지입니다(`constant::log::kTruncatedMarker`). */
        static constexpr string_view kEllipsis = constant::log::kTruncatedMarker;

        /**
         * @brief 잘린 글(@p pBuffer 의 앞 @p length 바이트, @p capacity 는 종료 문자를 넣은 칸 수)의 끝을 `kEllipsis` 로 바꾸고 새 길이를 돌려줍니다.
         * @details 표지 자리는 글자 경계까지 물려 비운다(`floorToUTF8Boundary`). 칸이 표지보다 작으면 자른 글 그대로 둔다.
         */
        static uint32 writeEllipsis( utf8* pBuffer, const uint32 capacity, const uint32 length ) noexcept
        {
            constexpr uint32 kMarkerLength   = static_cast<uint32>( kEllipsis.size() );
            constexpr uint32 kReservedLength = kMarkerLength + kTerminatorLength;
            if ( capacity < kReservedLength )
                return length;
            const uint32 kept = static_cast<uint32>( StringUtil::floorToUTF8Boundary( string_view{ pBuffer, length }, capacity - kReservedLength ) );
            std::memcpy( pBuffer + kept, kEllipsis.data(), kMarkerLength );
            pBuffer[kept + kMarkerLength] = '\0';
            return kept + kMarkerLength;
        }

        /** @brief 힙 글 판 `writeEllipsis` 입니다. @p text 가 @p maxBytes 를 넘으면 글자 경계에서 잘라 끝에 `kEllipsis` 를 붙이고, @p maxBytes 가 표지보다 작으면 자르기만 한다. */
        [[nodiscard]] static string truncateWithEllipsis( const string_view text, const size_t maxBytes )
        {
            if ( text.size() <= maxBytes )
                return string{ text };
            const bool bMarker = maxBytes >= kEllipsis.size();
            string     result{ text.substr( 0, StringUtil::floorToUTF8Boundary( text, bMarker ? maxBytes - kEllipsis.size() : maxBytes ) ) };
            if ( bMarker )
                result.append( kEllipsis.data(), kEllipsis.size() );
            return result;
        }

    private:
        /** @brief 종료 문자 `\0` 한 칸입니다. 버퍼 칸 수와 글 길이를 오갈 때 씁니다. */
        static constexpr uint32      kTerminatorLength  = 1;
        static constexpr string_view kDigitLower        = "0123456789abcdefghijklmnopqrstuvwxyz";
        static constexpr string_view kDigitUpper        = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
        static constexpr size_t      kIntegerBufferSize = 64;
        /** @brief 실수 고정소수점 표현의 최대 길이입니다. 부호 1 + 정수부 309(DBL_MAX) + '.' + 최대 정밀도 255 + NUL = 567 이라 to_chars 가 실패할 수 없습니다. */
        static constexpr size_t kFloatBufferSize = 640;
        static constexpr size_t kTempBufferSize  = kFloatBufferSize;

        template <typename T>
        /** @brief FormattedValue 가 아니면 false 입니다. */
        struct is_formatted_value : std::false_type
        {
        };

        template <typename T>
        /** @brief FormattedValue<T> 특수화는 true 입니다. */
        struct is_formatted_value<FormattedValue<T>> : std::true_type
        {
        };

        template <typename T>
        static constexpr bool is_formatted_value_v = is_formatted_value<std::decay_t<T>>::value;

        template <typename T, typename = void>
        /** @brief 표시 글을 `string_view toString() const` 로 내는 형식(`hashed_string` — 빈 이름은 "None")이 아니면 false 입니다. */
        struct has_display_text : std::false_type
        {
        };

        template <typename T>
        /** @brief `toString()` 이 `string_view` 를 돌려주면 true 입니다. */
        struct has_display_text<T, std::enable_if_t<std::is_same_v<decltype( std::declval<const T&>().toString() ), string_view>>> : std::true_type
        {
        };

        template <typename T>
        static constexpr bool has_display_text_v = has_display_text<std::decay_t<T>>::value;

        /**
         * @brief 쓰는 중인 버퍼와 길이입니다. `_length` 는 실제로 쓴 바이트, `_requiredLength` 는 다 쓰면 될 바이트입니다.
         * @details 한 번 잘리면(`_requiredLength > _length`) 그 뒤로는 세기만 한다. 잘린 자리 뒤에 다음 인자를 이어 쓰면
         *          가운데가 빠진 글이 남는다(UTF-8 경계로 물러난 몇 바이트에 짧은 값이 들어가는 경우).
         */
        struct Sink
        {
            utf8*  _pBuffer;
            uint32 _capacity;
            uint32 _length{ 0 };
            uint32 _requiredLength{ 0 };

            /** @brief 종료 문자 칸을 뺀 남은 바이트입니다. 잘렸거나 칸이 없으면 0 입니다. */
            uint32 getRoom() const noexcept { return ( _capacity == 0 || _requiredLength > _length ) ? 0 : _capacity - 1 - _length; }
        };

        /** @brief %# 위치와 그 위치에 쓸 Format 입니다. */
        struct PlaceholderMatch
        {
            size_t _position = string_view::npos;
            size_t _length{ 0 };
            Format _overrideFormat{};
            bool   _bHasOverrideFormat{ false };
        };

        /** @brief printf 서식의 플래그(`-` `+` `0`)를 @p cursor 부터 읽어 Format 에 켭니다. 순서는 상관없고 여러 개가 올 수 있습니다. */
        static constexpr void parseFormatFlags( string_view format, size_t& inoutCursor, Format& outFormat, bool& outHasSpecifier ) noexcept
        {
            bool bDone{ false };
            while ( inoutCursor < format.size() && bDone == false )
            {
                switch ( format[inoutCursor] )
                {
                    case '-':
                    {
                        outFormat.leftAlign();
                        outHasSpecifier = true;
                        ++inoutCursor;
                        break;
                    }
                    case '+':
                    {
                        outFormat.showSign();
                        outHasSpecifier = true;
                        ++inoutCursor;
                        break;
                    }
                    case '0':
                    {
                        outFormat.zeroPad();
                        outHasSpecifier = true;
                        ++inoutCursor;
                        break;
                    }
                    // `#` 은 플래그가 아니다. `%#` 은 findNextPlaceholder 가 두 글자만 소비하는 순수 플레이스홀더라 여기로 오지 않는다.
                    // 공백도 플래그로 받지 않는다. 받으면 `%# Failed` 의 'F' 가 변환 문자로 읽힌다. 서식이 아니면 0 을 반환한다.
                    default:
                    {
                        bDone = true;
                        break;
                    }
                }
            }
        }

        /** @brief 너비(숫자)와 정밀도(`.` 숫자)를 읽어 Format 에 옮깁니다. 정밀도는 printf 규약 그대로입니다(`%.f` 는 정밀도 0). */
        static constexpr void parseFormatWidthAndPrecision( string_view format, size_t& inoutCursor, Format& outFormat, bool& outHasSpecifier ) noexcept
        {
            uint32 widthValue{ 0 };
            bool   bHasWidth{ false };
            while ( inoutCursor < format.size() && StringUtil::isDigitChar( format[inoutCursor] ) )
            {
                widthValue = widthValue * 10u + static_cast<uint32>( format[inoutCursor] - '0' );
                bHasWidth  = true;
                ++inoutCursor;
            }
            if ( bHasWidth )
            {
                outFormat.width( static_cast<int32>( widthValue ) );
                outHasSpecifier = true;
            }

            if ( inoutCursor < format.size() && format[inoutCursor] == '.' )
            {
                ++inoutCursor;
                uint32 precisionValue{ 0 };
                while ( inoutCursor < format.size() && StringUtil::isDigitChar( format[inoutCursor] ) )
                {
                    precisionValue = precisionValue * 10u + static_cast<uint32>( format[inoutCursor] - '0' );
                    ++inoutCursor;
                }
                outFormat.precision( static_cast<int32>( precisionValue ) );
                outHasSpecifier = true;
            }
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
         * @brief 변환 문자 하나를 읽습니다. 진법 지정자(x/X/o/p)는 Format 으로 옮기고, 나머지 변환 문자는 타입이 인자에서 오므로 읽고 버립니다.
         * @return 변환 문자가 아니면 false 입니다.
         */
        [[nodiscard]] static constexpr bool applyFormatConversion( utf8 conversion, Format& outFormat, bool& outHasSpecifier ) noexcept
        {
            switch ( conversion )
            {
                case 'x':
                {
                    outFormat.hex();
                    outHasSpecifier = true;
                    return true;
                }
                case 'X':
                {
                    outFormat.hexUpper();
                    outHasSpecifier = true;
                    return true;
                }
                case 'p':
                {
                    outFormat.hex();
                    outHasSpecifier = true;
                    return true;
                }
                case 'o':
                {
                    outFormat.octal();
                    outHasSpecifier = true;
                    return true;
                }
                case 'f':
                case 'F':
                case 'g':
                case 'G':
                case 'e':
                case 'E':
                {
                    // `%g` · `%e` 는 표기가 다르다(예전에는 받기만 하고 고정 소수점으로 썼다 — 코드젠의 `%.9g` 가 그래서 snprintf 로 돌았다).
                    if ( conversion == 'g' || conversion == 'G' )
                        outFormat.floatGeneral();
                    else if ( conversion == 'e' || conversion == 'E' )
                        outFormat.floatScientific();
                    // printf 실수 서식은 자릿수를 안 적으면 여섯 자리다. 자릿수 없는 `%#` 는 가장 짧은 왕복 표기다(`to_string` 과 같다 — `floatToString`).
                    if ( outFormat.hasPrecision() == false )
                    {
                        outFormat.precision( 6 );
                        outHasSpecifier = true;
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
         * @brief `%` 뒤의 printf 서식(플래그, 너비, 정밀도, 길이, 변환 문자)을 읽어 Format 으로 옮깁니다.
         * @details 문법은 printf 와 같다. `% [flags] [width] [.precision] [length] conversion` 형식이다. 문자를 읽어 Format 의 스위치를
         *          켜기만 하고, 값을 출력하는 코드는 건드리지 않는다.
         * @param format     `%` 바로 다음부터 남은 문자열
         * @param outFormat  읽어 낸 옵션을 켤 Format
         * @param outHasSpecifier 옵션을 하나라도 읽었으면 true
         * @return 소비한 길이(`%` 포함). 서식이 아니면 0
         */
        static constexpr size_t parseFormatSpecifier( string_view format, Format& outFormat, bool& outHasSpecifier ) noexcept
        {
            size_t cursor{ 0 };
            outHasSpecifier = false;
            parseFormatFlags( format, cursor, outFormat, outHasSpecifier );
            parseFormatWidthAndPrecision( format, cursor, outFormat, outHasSpecifier );
            skipFormatLengthModifier( format, cursor );
            if ( cursor >= format.size() || applyFormatConversion( format[cursor], outFormat, outHasSpecifier ) == false )
                return 0;
            return cursor + 2; // `%` + 여기까지
        }

        /** @brief 다음 플레이스홀더를 찾습니다. */
        static constexpr PlaceholderMatch findNextPlaceholder( string_view format ) noexcept
        {
            PlaceholderMatch match;
            size_t           charIndex{ 0 };
            // 한 글자씩 훑지 않고 '%' 를 바로 찾는다. find 는 memchr 로 처리된다. 포맷 문자열은 대개 리터럴이 길고 플레이스홀더가
            // 드물어서, 한 글자씩 훑으면 그것이 이 함수 시간의 대부분이 된다.
            while ( ( charIndex = format.find( '%', charIndex ) ) != string_view::npos )
            {
                {
                    if ( charIndex + 1 < format.size() )
                    {
                        // `%%` 는 리터럴 퍼센트다.
                        if ( format[charIndex + 1] == '%' )
                        {
                            charIndex += 2;
                            continue;
                        }

                        // `%#` 은 순수 플레이스홀더다. 두 글자만 소비하고 뒤는 리터럴이다. 서식이 필요하면 printf 형식을 쓴다.
                        if ( format[charIndex + 1] == '#' )
                        {
                            match._position = charIndex;
                            match._length   = 2;
                            return match;
                        }

                        Format       specifierFormat{};
                        bool         bHasSpecifier{ false };
                        const size_t consumed = parseFormatSpecifier( format.substr( charIndex + 1 ), specifierFormat, bHasSpecifier );
                        if ( consumed > 0 )
                        {
                            match._position           = charIndex;
                            match._length             = consumed;
                            match._overrideFormat     = specifierFormat;
                            match._bHasOverrideFormat = bHasSpecifier;
                            return match;
                        }

                        // 알아볼 수 없는 `%…` 는 서식이 아니다. `%` 를 리터럴로 두고 인자를 소비하지 않는다(소비하면 뒤의 인자가 밀린다).
                        ++charIndex;
                        continue;
                    }
                }
                ++charIndex; // 문자열 끝의 '%'. 더 볼 것이 없다
            }
            return match;
        }

        /**
         * @brief 플레이스홀더 사이의 리터럴 구간을 씁니다. `%%` 는 `%` 하나로 씁니다.
         * @details '%' 까지의 구간을 find(memchr) 로 찾아 memcpy 한 번으로 옮긴다. 바이트마다 `%%` 인지 보던 루프는 앞 구간이 긴 로그 줄에서
         *          리터럴만 쓰는 길보다 스무 배 느렸다. 알아볼 수 없는 `%…` 의 '%' 는 그대로 남는다(findNextPlaceholder 가 리터럴로 둔 것).
         */
        static void writeFormatPrefix( Sink& sink, string_view prefix ) noexcept
        {
            size_t start{ 0 };
            while ( start < prefix.size() )
            {
                const size_t percentIndex = prefix.find( '%', start );
                const bool   bHasPercent  = percentIndex != string_view::npos;
                const size_t chunkEnd     = bHasPercent ? percentIndex + 1 : prefix.size(); // '%' 하나까지 쓴다
                write( sink, prefix.substr( start, chunkEnd - start ) );
                const bool bEscapedPercent = bHasPercent && percentIndex + 1 < prefix.size() && prefix[percentIndex + 1] == '%';
                start                      = chunkEnd + ( bEscapedPercent ? 1 : 0 ); // `%%` 의 뒤 '%' 를 건너뛴다
            }
        }

        /** @brief 플레이스홀더 하나에 인자 하나를 붙이고 나머지로 재귀합니다. */
        template <typename T, typename... Args>
        static void formatInternal( Sink& sink, string_view format, T&& value, Args&&... args ) noexcept
        {
            PlaceholderMatch match = findNextPlaceholder( format );
            if ( match._position != string_view::npos )
            {
                writeFormatPrefix( sink, format.substr( 0, match._position ) );
                addValue( sink, std::forward<T>( value ), match._bHasOverrideFormat ? &match._overrideFormat : nullptr );

                string_view nextFormat = format.substr( match._position + match._length );
                if constexpr ( sizeof...( args ) > 0 )
                {
                    formatInternal( sink, nextFormat, std::forward<Args>( args )... );
                    return;
                }
                else
                {
                    // 마지막 인자를 썼다. 나머지에 플레이스홀더가 남아 있으면 호출하는 쪽이 인자를 빠뜨린 것이다(리터럴 `%#` 가 남는다).
#if defined( SW_DO_CHECKS )
                    if ( findNextPlaceholder( nextFormat )._position != string_view::npos )
                        reportArgumentMismatch( nextFormat, "more placeholders than arguments" );
#endif
                    writeFormatPrefix( sink, nextFormat );
                    return;
                }
            }

            // 플레이스홀더는 없는데 인자가 남았다. 호출하는 쪽이 인자를 더 넘긴 것이다. Release 는 조용히 버린다.
#if defined( SW_DO_CHECKS )
            reportArgumentMismatch( format, "more arguments than placeholders" );
#endif
            writeFormatPrefix( sink, format );
        }

        /** @brief 글을 남은 칸 안에서 복사합니다. 넘치면 앞부분만 남기고 그 뒤로는 세기만 합니다. */
        SW_INLINE static void write( Sink& sink, string_view str ) noexcept
        {
            const uint32 strLength  = static_cast<uint32>( str.length() );
            uint32       copyLength = strLength;
            const uint32 room       = sink.getRoom();
            // 버퍼 끝에 걸친 UTF-8 글자는 통째로 뺀다. 바이트 단위로 자르면 깨진 바이트가 남는다(로그, 경로 표시).
            if ( copyLength > room )
                copyLength = static_cast<uint32>( StringUtil::floorToUTF8Boundary( str, room ) );
            // 길이는 위에서 봤다. 짧은 글 · 고정 길이 복사가 대부분이라 검사 있는 `Memory::copy` 대신 memcpy 를 바로 부른다(vector 와 같은 까닭).
            if ( copyLength > 0 )
                std::memcpy( sink._pBuffer + sink._length, str.data(), copyLength );
            sink._length += copyLength;
            sink._requiredLength += strLength;
        }

        /** @brief 채움 글자 @p ch 를 @p count 개 씁니다. 넘치면 들어가는 만큼만 씁니다. */
        static void writeFill( Sink& sink, const utf8 ch, const uint32 count ) noexcept
        {
            const uint32 fillLength = MathUtil::min( count, sink.getRoom() );
            std::fill_n( sink._pBuffer + sink._length, fillLength, ch );
            sink._length += fillLength;
            sink._requiredLength += count;
        }

        /**
         * @brief 값 하나를 버퍼에 붙입니다. pSpecifier 은 서식 문자열(`%5d` 등)이 준 서식이고, 없으면 nullptr 입니다.
         * @details 값 변환(기수, 정밀도)에는 Fmt 가 있으면 Fmt 의 서식을, 없으면 pSpecifier 을 쓴다. 너비와 정렬에는 pSpecifier 이 있으면
         *          pSpecifier 을, 없으면 Fmt 를 쓴다. 문자열 종류는 임시 버퍼를 거치지 않는다(거치면 긴 문자열이 거기서 잘린다).
         *          널 포인터는 빠른 경로를 타면 안 된다. `string_view{ nullptr }` 는 strlen(nullptr) 이기 때문이다(`nullptr`
         *          리터럴도 C++17 에서는 string_view 로 변환 "가능"하다).
         */
        template <typename T>
        static void addValue( Sink& sink, T&& value, const Format* pSpecifier ) noexcept
        {
            constexpr bool kIsPlainText = is_formatted_value_v<T> == false && std::is_convertible_v<std::decay_t<T>, string_view> && std::is_null_pointer_v<std::decay_t<T>> == false;
            if constexpr ( kIsPlainText )
            {
                string_view text{};
                if constexpr ( std::is_pointer_v<std::decay_t<T>> )
                    text = ( value == nullptr ) ? string_view{ "(null)" } : string_view{ value };
                else
                    text = string_view{ value };
                if ( pSpecifier != nullptr )
                    addPadding( sink, text, *pSpecifier );
                else
                    write( sink, text );
            }
            else if constexpr ( has_display_text_v<T> )
            {
                // 이름은 표시 글로 쓴다 — 빈 이름은 "None"(FName 의 ToString). `c_str()` 을 넘기면 빈 글이다.
                const string_view text = value.toString();
                if ( pSpecifier != nullptr )
                    addPadding( sink, text, *pSpecifier );
                else
                    write( sink, text );
            }
            else if constexpr ( std::is_same_v<std::decay_t<T>, Error> )
            {
                // 오류는 `문장: 대상` 한 꼴이다(대상이 비면 문장만). 부르는 쪽마다 사이 글을 고르면 빈 대상이 `문장 ()` 로 찍히고 같은 오류가 자리마다 다르게 보인다.
                // 너비 · 정렬 서식은 받지 않는다(오류 글을 칸에 맞춰 찍는 자리가 없다).
                (void)pSpecifier;
                write( sink, value.message() );
                if ( value.detail().empty() == false )
                {
                    write( sink, ": " );
                    write( sink, value.detail() );
                }
            }
            else if constexpr ( is_formatted_value_v<T> )
            {
                const Format& padFormat = pSpecifier != nullptr ? *pSpecifier : value.getFormat();
                appendConverted( sink, value.getValue(), value.getFormat(), padFormat );
            }
            else
            {
                const Format format = pSpecifier != nullptr ? *pSpecifier : Format{};
                appendConverted( sink, std::forward<T>( value ), format, format );
            }
        }

        /**
         * @brief 문자열이 아닌 값을 변환해 붙입니다. 너비 맞춤이 없고 목적지에 공간이 있으면 바로 그 위치에 변환합니다.
         * @details 그 밖의 경우(패딩이 필요하거나 버퍼 끝에 가까울 때)에만 임시 버퍼를 거친다. 잘림 규칙(앞부분만 남는다)은
         *          write 가 지킨다.
         */
        template <typename T>
        static void appendConverted( Sink& sink, T&& value, const Format& convertFormat, const Format& padFormat ) noexcept
        {
            if ( padFormat.hasWidth() == false && sink.getRoom() >= kTempBufferSize )
            {
                const uint32 valueLength = valueToString( sink._pBuffer + sink._length, std::forward<T>( value ), convertFormat );
                sink._length += valueLength;
                sink._requiredLength += valueLength;
                return;
            }

            utf8         arrTemp[kTempBufferSize];
            const uint32 valueLength = valueToString( arrTemp, std::forward<T>( value ), convertFormat );
            addPadding( sink, string_view{ arrTemp, valueLength }, padFormat );
        }

        /** @brief 값을 문자열로 바꿉니다. */
        template <typename T>
        static uint32 valueToString( utf8* pOutput, T&& value, const Format& format ) noexcept
        {
            using DecayT = std::decay_t<T>;

            if constexpr ( std::is_integral_v<DecayT> || std::is_enum_v<DecayT> )
            {
                if constexpr ( std::is_same_v<DecayT, bool> )
                {
                    if ( format.isShowBoolAsString() )
                        return valueToString( pOutput, value ? "True" : "False", format );
                    return integerToString( pOutput, value ? 1 : 0, format );
                }
                else if constexpr ( std::is_same_v<DecayT, utf8> )
                {
                    const bool bNeedsIntegerFormatting = format.getBase() != Format::Base::Decimal || format.hasWidth() || format.isShowSign();
                    if ( bNeedsIntegerFormatting )
                        return integerToString( pOutput, static_cast<int32>( value ), format );
                    pOutput[0] = value;
                    pOutput[1] = '\0';
                    return 1;
                }
                else if constexpr ( std::is_enum_v<DecayT> )
                {
                    // 열거형은 바탕 타입으로 바꿔 부호를 살린다. 열거형 그대로 넘기면 `is_signed_v<Enum>` 이 늘 거짓이라, -1 인 값이
                    // 18446744073709551615 로 찍힌다.
                    return integerToString( pOutput, static_cast<std::underlying_type_t<DecayT>>( value ), format );
                }
                else
                {
                    return integerToString( pOutput, value, format );
                }
            }
            else if constexpr ( std::is_floating_point_v<DecayT> )
            {
                return static_cast<uint32>( floatToString( pOutput, value, format ) );
            }
            else if constexpr ( std::is_pointer_v<DecayT> )
            {
                if constexpr ( std::is_same_v<std::decay_t<std::remove_pointer_t<DecayT>>, utf8> ||
                               std::is_same_v<std::decay_t<std::remove_pointer_t<DecayT>>, utf16> )
                {
                    const string utf8String    = toUTF8String( value );
                    const uint32 writtenLength = MathUtil::min( static_cast<uint32>( utf8String.size() ), static_cast<uint32>( kTempBufferSize - 1 ) );
                    std::memcpy( pOutput, utf8String.data(), writtenLength );
                    pOutput[writtenLength] = '\0';
                    return writtenLength;
                }
                else
                {
                    // 널은 종류와 상관없이 (null) 로 쓴다.
                    if ( value == nullptr )
                    {
                        std::memcpy( pOutput, "(null)", 7 );
                        return 6;
                    }
                    Format hexFormat = format;
                    hexFormat.hexUpper();
                    return integerToString( pOutput, reinterpret_cast<uintptr_t>( value ), hexFormat );
                }
            }
            else if constexpr ( std::is_null_pointer_v<DecayT> )
            {
                std::memcpy( pOutput, "(null)", 6 );
                pOutput[6] = '\0';
                return 6;
            }
            else
            {
                const string utf8String    = toUTF8String( value );
                const uint32 writtenLength = MathUtil::min( static_cast<uint32>( utf8String.size() ), static_cast<uint32>( kTempBufferSize - 1 ) );
                std::memcpy( pOutput, utf8String.data(), writtenLength );
                pOutput[writtenLength] = '\0';
                return writtenLength;
            }
        }

        /** @brief UTF-8 문자열로 바꿉니다. */
        template <typename StringType>
        static string toUTF8String( const StringType& str )
        {
            using T = std::decay_t<StringType>;
            if constexpr ( std::is_pointer_v<T> )
            {
                if ( str == nullptr )
                    return "(null)";
            }

            if constexpr ( std::is_constructible_v<string_view, T> )
            {
                return string{ string_view{ str } };
            }
            else if constexpr ( std::is_constructible_v<std::wstring_view, T> )
            {
                const wstring wideTemp{ std::wstring_view{ str } };
                return StringUtil::utf16ToUTF8( wideTemp.c_str() );
            }
            else
            {
                // 문자열로 바꿀 수 없는 타입은 컴파일 오류다. 호출하는 쪽에서 toString() 을 거친다. sizeof(T)==0 은 T 에 의존하는 항상 거짓인 조건이다.
                static_assert( sizeof( T ) == 0, "formatInto: string 으로 변환할 수 없는 타입입니다 - toString() 을 거치십시오" );
                return {};
            }
        }

        /** @brief 정수를 문자열로 바꿉니다. */
        template <typename IntType>
        static uint32 integerToString( utf8* pOutput, IntType value, const Format& format ) noexcept
        {
            utf8*  pPointer = pOutput;
            uint64 absoluteValue{ 0 };

            if constexpr ( std::is_signed_v<IntType> )
            {
                if ( value < 0 )
                {
                    *pPointer++   = '-';
                    absoluteValue = 0 - static_cast<uint64>( value );
                }
                else
                {
                    if ( format.isShowSign() )
                        *pPointer++ = '+';
                    absoluteValue = static_cast<uint64>( value );
                }
            }
            else
            {
                if ( format.isShowSign() )
                    *pPointer++ = '+';
                absoluteValue = static_cast<uint64>( value );
            }

            const optional<uint32> writtenLength = tryFastIntConversion( pPointer, absoluteValue, format.getBase() );
            if ( writtenLength.has_value() )
                return static_cast<uint32>( pPointer - pOutput ) + *writtenLength;

            return static_cast<uint32>( pPointer - pOutput ) + fallbackIntegerToString( pPointer, absoluteValue, format.getBase() );
        }

        /** @brief 2진수 문자열을 만듭니다. tryFastIntConversion 이 맡지 않는 기수입니다. */
        static uint32 fallbackIntegerToString( utf8* pOutput, uint64 value, Format::Base base ) noexcept
        {
            if ( value == 0 )
            {
                pOutput[0] = '0';
                pOutput[1] = '\0';
                return 1;
            }

            const auto&  digits    = ( base == Format::Base::HexUpper ) ? kDigitUpper : kDigitLower;
            const uint64 baseValue = ( base == Format::Base::HexUpper ) ? 16ULL : static_cast<uint64>( base );

            utf8* pStart = pOutput;
            while ( value > 0 )
            {
                *pOutput++ = digits[value % baseValue];
                value /= baseValue;
            }

            *pOutput = '\0';
            std::reverse( pStart, pOutput );
            return static_cast<uint32>( pOutput - pStart );
        }

        /** @brief to_chars 로 변환합니다(2진수 제외). 2진수이거나 실패하면 비어 있습니다. */
        template <typename IntType>
        [[nodiscard]] static optional<uint32> tryFastIntConversion( utf8* pOutput, IntType value, Format::Base base )
        {
            if ( base == Format::Base::Binary )
                return nullopt;

            int32 baseValue     = ( base == Format::Base::HexUpper ) ? 16 : static_cast<int32>( base );
            auto [pPointer, ec] = std::to_chars( pOutput, pOutput + kIntegerBufferSize, value, baseValue );

            if ( ec == std::errc{} )
            {
                if ( base == Format::Base::HexUpper )
                {
                    for ( utf8* p = pOutput; p != pPointer; ++p )
                    {
                        if ( 'a' <= *p && *p <= 'f' )
                            *p = static_cast<utf8>( *p - 'a' + 'A' );
                    }
                }
                *pPointer = '\0';
                return static_cast<uint32>( pPointer - pOutput );
            }
            return nullopt;
        }

        /** @brief 실수를 문자열로 바꿉니다. */
        template <typename T>
        static size_t floatToString( utf8* pOutput, T value, const Format& format ) noexcept
        {
            if ( MathUtil::isNan( value ) )
            {
                std::memcpy( pOutput, "nan", 4 );
                return 3;
            }
            if ( MathUtil::isInfinite( value ) )
            {
                if ( value > 0 )
                {
                    std::memcpy( pOutput, "inf", 4 );
                    return 3;
                }
                std::memcpy( pOutput, "-inf", 5 );
                return 4;
            }

            utf8* pCurrent = pOutput;
            if ( value < 0 )
            {
                *pCurrent++ = '-';
                value       = -value;
            }
            else if ( format.isShowSign() )
            {
                *pCurrent++ = '+';
            }

            // 자릿수를 정했으면 고정 소수점, 아니면(`%#`) 그 타입의 가장 짧은 왕복 표기다 — `to_string` 과 같은 글이 나온다(실수를 글로 바꾸는 규칙은 하나).
            const std::chars_format style = format.isFloatGeneral() ? std::chars_format::general : format.isFloatScientific() ? std::chars_format::scientific
                                                                                                                              : std::chars_format::fixed;
            auto [pPointer, ec]           = format.hasPrecision() ? std::to_chars( pCurrent, pOutput + kFloatBufferSize, value, style, format.getPrecision() )
                                                                  : std::to_chars( pCurrent, pOutput + kFloatBufferSize, value );

            // kFloatBufferSize 가 고정소수점 최대 길이를 담으므로 실패할 수 없다. 그래도 실패하면 조용한 쓰레기 값 대신 표시를 남긴다.
            if ( static_cast<int32>( ec ) != 0 )
            {
                SW_ASSERT( false && "floatToString: to_chars failed" );
                std::memcpy( pCurrent, "?", 2 );
                return static_cast<size_t>( pCurrent - pOutput ) + 1;
            }
            *pPointer = '\0';
            return static_cast<size_t>( pPointer - pOutput );
        }

        /** @brief 너비 · 정렬 · 0 채움을 적용해 씁니다. 너비가 없으면 write 와 같습니다. */
        static void addPadding( Sink& sink, string_view str, const Format& formatting ) noexcept
        {
            const int32 padding = formatting.hasWidth() ? ( formatting.getWidth() - static_cast<int32>( str.size() ) ) : 0;
            if ( padding <= 0 )
            {
                write( sink, str );
                return;
            }

            if ( formatting.isLeftAlign() )
            {
                write( sink, str );
                writeFill( sink, ' ', static_cast<uint32>( padding ) );
                return;
            }

            // 0 으로 채울 때 부호는 채움 앞에 온다(printf 의 "%05d" 로 -42 는 "-0042", "00-42" 가 아니다).
            const bool bSignFirst = formatting.isZeroPad() && str.empty() == false && ( str[0] == '-' || str[0] == '+' );
            if ( bSignFirst )
            {
                write( sink, str.substr( 0, 1 ) );
                str = str.substr( 1 );
            }
            writeFill( sink, formatting.isZeroPad() ? '0' : ' ', static_cast<uint32>( padding ) );
            write( sink, str );
        }
    };

    // ------------------------------------------------------------------------------
    // 4) 자유 함수 진입점.
    // ------------------------------------------------------------------------------
    /**
     * @brief 서식에 맞춘 글을 @p pBuffer 에 쓰고 결과(쓴 길이 · 잘림)를 돌려줍니다.
     * @param pBuffer 결과를 담을 버퍼. @p capacity 가 0 이면 nullptr 이어도 된다(길이만 잰다)
     * @param capacity 종료 문자를 넣은 버퍼 칸 수
     * @param format 서식 문자열(예: "Value = %d")
     * @param args 가변 인자
     */
    template <typename... Args>
    FormatResult formatInto( utf8* pBuffer, uint32 capacity, string_view format, Args&&... args ) noexcept
    {
        return FormatString::formatInto( pBuffer, capacity, format, std::forward<Args>( args )... );
    }

    /**
     * @brief 서식 글을 @p pBuffer 에 쓰고, 넘치면 글자 경계에서 잘라 끝에 잘림 표지(`FormatString::kEllipsis`)를 붙입니다. 쓴 길이를 돌려줍니다.
     * @details 표시 · 로그 · 보고 글(진단 출력 · 오류 문장 · UI 글)을 맨 버퍼에 쓸 때 씁니다. 잘린 글이 틀린 값이 되는 곳(경로 · 키 · 식별자 · 와이어 글)은
     *          `formatInto` 결과를 보고 실패로 다룹니다. `fixed_string` 의 `*Truncated` 와 같은 정책입니다.
     */
    template <typename... Args>
    uint32 formatTruncated( utf8* pBuffer, uint32 capacity, string_view format, Args&&... args ) noexcept
    {
        const FormatResult result = FormatString::formatInto( pBuffer, capacity, format, std::forward<Args>( args )... );
        return result.isTruncated() ? FormatString::writeEllipsis( pBuffer, capacity, result.getLength() ) : result.getLength();
    }

    /**
     * @brief 오류 글을 `string` 으로 줍니다. 꼴은 `%#` 와 같다(`문장: 대상`, 대상이 비면 문장만). 글을 들고 가야 하는 자리(보고 줄 · 개발 명령 실패 · UI 오류 줄)가 쓴다.
     * @details 주인 `Error` 의 머리(`expected.h`)는 `string` 보다 아래 층이라 멤버로 두지 못한다.
     */
    [[nodiscard]] inline string toString( const Error& error )
    {
        string text( error.message() );
        if ( error.detail().empty() == false )
            text.append( ": " ).append( error.detail() );
        return text;
    }
} // namespace sw
