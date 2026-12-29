#include "pch.h"

#include "Core/String/FormatString.h"

#include "Core/Container/string.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

namespace sw
{
    namespace
    {
        struct FormatStringInternal
        {
            /** @brief 플레이스홀더 수와 인자 수가 어긋난 호출을 Debug 에서 멈춥니다. 어느 포맷인지 stderr 에 출력하고(로거는 재귀가 되므로 쓸 수 없습니다) 디버그 브레이크를 겁니다. */
            static void reportArgumentMismatch( [[maybe_unused]] const string_view format, [[maybe_unused]] const utf8* pReason ) noexcept
            {
#if defined( SW_DO_CHECKS )
                internal::LowLevelReportUtil::writeStandardError( "[formatstring] argument/placeholder mismatch (%s): \"%.*s\"\n", pReason, static_cast<int32>( format.size() ), format.data() );
                SW_ASSERT( false && "formatstring: argument/placeholder mismatch" );
#endif
            }
        };
    } // namespace

    /**
     * @brief 쓰는 중인 버퍼와 길이입니다. `_length` 는 실제로 쓴 바이트, `_requiredLength` 는 다 쓰면 될 바이트입니다.
     * @details 한 번 잘리면(`_requiredLength > _length`) 그 뒤로는 세기만 한다. 잘린 자리 뒤에 다음 인자를 이어 쓰면
     *          가운데가 빠진 글이 남는다(UTF-8 경계로 물러난 몇 바이트에 짧은 값이 들어가는 경우).
     */
    class FormatString::Writer
    {
    public:
        Writer( utf8* pBuffer, const uint32 capacity ) noexcept
            : _pBuffer{ pBuffer }
            , _capacity{ capacity }
            , _length{ 0 }
            , _requiredLength{ 0 }
        {
        }

        FormatResult getResult() const noexcept { return FormatResult{ _length, _requiredLength }; }

        /**
         * @brief 플레이스홀더 사이의 리터럴 구간을 씁니다. `%%` 는 `%` 하나로 씁니다.
         * @details '%' 까지의 구간을 find(memchr) 로 찾아 memcpy 한 번으로 옮긴다. 바이트마다 `%%` 인지 보던 루프는 앞 구간이 긴 로그 줄에서
         *          리터럴만 쓰는 길보다 스무 배 느렸다. 알아볼 수 없는 `%…` 의 '%' 는 그대로 남는다(`findNextPlaceholder` 가 리터럴로 둔 것).
         */
        void writeLiteral( const string_view literal ) noexcept
        {
            size_t start{ 0 };
            while ( start < literal.size() )
            {
                const size_t percentIndex = literal.find( '%', start );
                const bool   bHasPercent  = percentIndex != string_view::npos;
                const size_t chunkEnd     = bHasPercent ? percentIndex + 1 : literal.size(); // '%' 하나까지 쓴다
                write( literal.substr( start, chunkEnd - start ) );
                const bool bEscapedPercent = bHasPercent && percentIndex + 1 < literal.size() && literal[percentIndex + 1] == '%';
                start                      = chunkEnd + ( bEscapedPercent ? 1 : 0 ); // `%%` 의 뒤 '%' 를 건너뛴다
            }
        }

        /** @brief 인자 하나를 @p specifier 옵션으로 씁니다. */
        void writeArgument( const Argument& argument, const Specifier& specifier ) noexcept
        {
            switch ( argument._type )
            {
                case Argument::Type::Signed:
                {
                    writeSigned( static_cast<int64>( argument._integer ), specifier );
                    return;
                }
                case Argument::Type::Unsigned:
                {
                    writeInteger( false, argument._integer, specifier );
                    return;
                }
                case Argument::Type::Character:
                {
                    const bool bAsNumber = specifier._numberBase != static_cast<uint8>( StringUtil::kDecimalBase ) || specifier._width > 0 || specifier._bShowSign;
                    if ( bAsNumber )
                    {
                        writeSigned( static_cast<int64>( argument._integer ), specifier );
                        return;
                    }
                    const utf8 character = static_cast<utf8>( argument._integer );
                    write( string_view{ &character, 1 } );
                    return;
                }
                case Argument::Type::Float32:
                {
                    writeFloat( argument._float32, specifier );
                    return;
                }
                case Argument::Type::Float64:
                {
                    writeFloat( argument._float64, specifier );
                    return;
                }
                case Argument::Type::Pointer:
                {
                    if ( argument._integer == 0 )
                    {
                        writePadded( "(null)", specifier );
                        return;
                    }
                    Specifier addressSpecifier   = specifier;
                    addressSpecifier._numberBase = static_cast<uint8>( StringUtil::kHexBase );
                    addressSpecifier._bUpper     = true;
                    writeInteger( false, argument._integer, addressSpecifier );
                    return;
                }
                case Argument::Type::Text:
                {
                    writePadded( string_view{ argument._pText, argument._textSize }, specifier );
                    return;
                }
                case Argument::Type::WideText:
                {
                    const wstring wideText( argument._pWideText, argument._textSize ); // 뷰는 널로 끝나지 않을 수 있다
                    writePadded( StringUtil::utf16ToUTF8( wideText.c_str() ), specifier );
                    return;
                }
                case Argument::Type::Error:
                {
                    // 오류는 `문장: 대상` 한 꼴이다. 부르는 쪽마다 사이 글을 고르면 빈 대상이 `문장 ()` 로 찍히고 같은 오류가 자리마다 다르게 보인다.
                    // 너비 · 정렬 서식은 받지 않는다(오류 글을 칸에 맞춰 찍는 자리가 없다).
                    write( argument._pError->message() );
                    if ( argument._pError->detail().empty() == false )
                    {
                        write( ": " );
                        write( argument._pError->detail() );
                    }
                    return;
                }
            }
        }

    private:
        /** @brief 종료 문자 칸을 뺀 남은 바이트입니다. 잘렸거나 칸이 없으면 0 입니다. */
        uint32 getRoom() const noexcept { return ( _capacity == 0 || _requiredLength > _length ) ? 0 : _capacity - kTerminatorLength - _length; }

        /** @brief 글을 남은 칸 안에서 복사합니다. 넘치면 앞부분만 남기고 그 뒤로는 세기만 합니다. */
        void write( const string_view text ) noexcept
        {
            const uint32 textLength = static_cast<uint32>( text.length() );
            const uint32 room       = getRoom();
            // 버퍼 끝에 걸친 UTF-8 글자는 통째로 뺀다. 바이트 단위로 자르면 깨진 바이트가 남는다(로그, 경로 표시).
            const uint32 copyLength = textLength > room ? static_cast<uint32>( StringUtil::floorToUTF8Boundary( text, room ) ) : textLength;
            if ( copyLength > 0 )
            {
                // NOLINTNEXTLINE(clang-analyzer-core.NullPointerArithm): 버퍼가 없으면 칸 수가 0 이라(`FormatString::write` 가 아니면 멈춘다) 남은 칸도 복사 길이도 0 이다
                Memory::copy( _pBuffer + _length, text.data(), copyLength );
            }
            _length += copyLength;
            _requiredLength += textLength;
        }

        /** @brief 채움 글자 @p ch 를 @p count 개 씁니다. 넘치면 들어가는 만큼만 씁니다. */
        void writeFill( const utf8 ch, const uint32 count ) noexcept
        {
            const uint32 fillLength = MathUtil::min( count, getRoom() );
            std::fill_n( _pBuffer + _length, fillLength, ch );
            _length += fillLength;
            _requiredLength += count;
        }

        /** @brief 너비 · 정렬 · 0 채움을 적용해 씁니다. 너비가 없으면 `write` 와 같습니다. */
        void writePadded( string_view text, const Specifier& specifier ) noexcept
        {
            if ( specifier._width <= text.size() )
            {
                write( text );
                return;
            }
            const uint32 padding = specifier._width - static_cast<uint32>( text.size() );
            if ( specifier._bLeftAlign )
            {
                write( text );
                writeFill( ' ', padding );
                return;
            }

            // 0 으로 채울 때 부호는 채움 앞에 온다(printf 의 "%05d" 로 -42 는 "-0042", "00-42" 가 아니다).
            const bool bSignFirst = specifier._bZeroPad && text.empty() == false && ( text[0] == '-' || text[0] == '+' );
            if ( bSignFirst )
            {
                write( text.substr( 0, 1 ) );
                text = text.substr( 1 );
            }
            writeFill( specifier._bZeroPad ? '0' : ' ', padding );
            write( text );
        }

        void writeSigned( const int64 value, const Specifier& specifier ) noexcept
        {
            const uint64 bits = static_cast<uint64>( value );
            writeInteger( value < 0, value < 0 ? 0 - bits : bits, specifier );
        }

        /** @brief 부호와 절댓값으로 나눈 정수를 씁니다. 숫자 열은 `StringBuilder::append( 수 )` 와 같은 `StringUtil::formatNumber` 가 쓴다. */
        void writeInteger( const bool bNegative, const uint64 absoluteValue, const Specifier& specifier ) noexcept
        {
            constexpr uint32 kIntegerCapacity = constant::buffer::kMax32; // 부호 1 + uint64 의 8 진수 22 자리 + 널
            utf8             digits[kIntegerCapacity];
            uint32           signLength{ 0 };
            if ( bNegative || specifier._bShowSign )
                digits[signLength++] = bNegative ? '-' : '+';
            const uint32 digitLength = StringUtil::formatNumber( digits + signLength, kIntegerCapacity - signLength, absoluteValue, specifier._numberBase );
            if ( specifier._bUpper )
            {
                for ( uint32 index = signLength; index < signLength + digitLength; ++index )
                {
                    digits[index] = CharUtil::toUpper( digits[index] );
                }
            }
            writePadded( string_view{ digits, signLength + digitLength }, specifier );
        }

        /** @brief 실수를 씁니다. 자릿수를 정했으면 그 표기, 아니면(`%#`) 그 타입의 가장 짧은 왕복 표기다(`to_string` 과 같은 글이 나온다). */
        template <typename T>
        void writeFloat( const T value, const Specifier& specifier ) noexcept
        {
            if ( MathUtil::isNan( value ) )
            {
                writePadded( "nan", specifier );
                return;
            }
            if ( MathUtil::isInfinite( value ) )
            {
                writePadded( value > 0 ? "inf" : "-inf", specifier );
                return;
            }

            // 부호 1 + 정수부 309(DBL_MAX) + '.' + 최대 정밀도 255 = 566 이라 to_chars 가 실패할 수 없다.
            constexpr uint32 kFloatCapacity = 640;
            utf8             digits[kFloatCapacity];
            utf8*            pCurrent = digits;
            if ( value < 0 )
                *pCurrent++ = '-';
            else if ( specifier._bShowSign )
                *pCurrent++ = '+';

            const T           absoluteValue = value < 0 ? -value : value;
            std::chars_format style         = std::chars_format::fixed;
            if ( specifier._floatStyle == FloatStyle::General )
                style = std::chars_format::general;
            else if ( specifier._floatStyle == FloatStyle::Scientific )
                style = std::chars_format::scientific;
            const std::to_chars_result result = specifier._bHasPrecision ? std::to_chars( pCurrent, digits + kFloatCapacity, absoluteValue, style, specifier._precision )
                                                                         : std::to_chars( pCurrent, digits + kFloatCapacity, absoluteValue );
            if ( result.ec != std::errc{} )
            {
                // 실패할 수 없다. 그래도 실패하면 조용한 쓰레기 값 대신 표시를 남긴다.
                SW_ASSERT( false && "formatstring: to_chars failed" );
                write( "?" );
                return;
            }
            writePadded( string_view{ digits, static_cast<size_t>( result.ptr - digits ) }, specifier );
        }

    private:
        utf8*  _pBuffer;
        uint32 _capacity;
        uint32 _length;
        uint32 _requiredLength;
    };

    FormatResult FormatString::write( utf8* pBuffer, const uint32 capacity, string_view format, const Argument* pArgument, const uint32 argumentCount ) noexcept
    {
        if ( pBuffer == nullptr && capacity > 0 )
            SW_LOW_LEVEL_FATAL( "formatstring: null buffer with capacity %u", capacity );

        Writer writer{ pBuffer, capacity };
        for ( uint32 argumentIndex = 0; argumentIndex < argumentCount; ++argumentIndex )
        {
            const PlaceholderMatch match = findNextPlaceholder( format );
            if ( match._position == string_view::npos )
            {
                // 플레이스홀더는 없는데 인자가 남았다. 호출하는 쪽이 인자를 더 넘긴 것이다. Release 는 조용히 버린다.
                FormatStringInternal::reportArgumentMismatch( format, "more arguments than placeholders" );
                break;
            }
            const Argument& argument    = pArgument[argumentIndex];
            const bool      bTextInside = argument._type == Argument::Type::Text && argument._textSize > 0 && pBuffer <= argument._pText && argument._pText < pBuffer + capacity;
            if ( bTextInside )
                SW_LOW_LEVEL_FATAL( "formatstring argument points into the destination buffer - format \"%.*s\"", static_cast<int32>( format.size() ), format.data() );
            writer.writeLiteral( format.substr( 0, match._position ) );
            writer.writeArgument( argument, match._specifier );
            format = format.substr( match._position + match._length );
        }

#if defined( SW_DO_CHECKS )
        // 인자를 다 썼는데 플레이스홀더가 남았다. 호출하는 쪽이 인자를 빠뜨린 것이다(리터럴 `%#` 가 남는다).
        if ( findNextPlaceholder( format )._position != string_view::npos )
            FormatStringInternal::reportArgumentMismatch( format, "more placeholders than arguments" );
#endif
        writer.writeLiteral( format );

        const FormatResult result = writer.getResult();
        if ( capacity == 0 )
            return result;
        pBuffer[result.getLength()] = '\0';
        return result.isTruncated() ? FormatResult{ writeTruncatedMarker( pBuffer, capacity, result.getLength() ), result.getRequiredLength() } : result;
    }

    FormatResult FormatString::writeFixed( utf8* pBuffer, const uint32 capacity, const string_view format, const Argument* pArgument, const uint32 argumentCount ) noexcept
    {
        const FormatResult result = write( pBuffer, capacity, format, pArgument, argumentCount );
        if ( result.isTruncated() )
        {
            bool   bKnownLength{ true };
            uint32 arrayTextLength{ 0 };
            for ( uint32 argumentIndex = 0; argumentIndex < argumentCount; ++argumentIndex )
            {
                bKnownLength = bKnownLength && pArgument[argumentIndex]._bKnownLength == SW_TRUE;
                arrayTextLength += pArgument[argumentIndex]._arrayTextLength;
            }
            if ( bKnownLength && arrayTextLength < capacity )
            {
                SW_LOW_LEVEL_FATAL( "fixed_string capacity %u exceeded - format \"%.*s\" needs %u characters", capacity - kTerminatorLength, static_cast<int32>( format.size() ), format.data(),
                                    result.getRequiredLength() );
            }
        }
        std::fill_n( pBuffer + result.getLength(), capacity - result.getLength(), '\0' );
        return result;
    }

    uint32 FormatString::writeTruncatedMarker( utf8* pBuffer, const uint32 capacity, const uint32 length ) noexcept
    {
        constexpr string_view kMarker         = constant::log::kTruncatedMarker;
        constexpr uint32      kMarkerLength   = static_cast<uint32>( kMarker.size() );
        constexpr uint32      kReservedLength = kMarkerLength + kTerminatorLength;
        if ( capacity < kReservedLength )
            return length;
        const uint32 kept = static_cast<uint32>( StringUtil::floorToUTF8Boundary( string_view{ pBuffer, length }, capacity - kReservedLength ) );
        Memory::copy( pBuffer + kept, kMarker.data(), kMarkerLength );
        pBuffer[kept + kMarkerLength] = '\0';
        return kept + kMarkerLength;
    }
} // namespace sw
