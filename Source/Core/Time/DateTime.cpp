#include "pch.h"

#include "Core/Time/DateTime.h"

namespace sw
{
    namespace
    {
        struct DateTimeInternal
        {
            static constexpr uint32 kYearDigitCount  = 4;
            static constexpr uint32 kFieldDigitCount = 2; ///< 월 · 일 · 시 · 분 · 초
            static constexpr uint32 kDecimalBase     = 10;

            /**
             * @brief @p separator(널이면 건너뜀)와 @p value 의 낮은 @p digitCount 자리를 0 을 채워 @p pOut 의 @p inoutLength 자리에 잇습니다.
             * @details 음수는 0 으로 본다. 자릿수가 정해져 있어 글 길이는 값과 상관없이 같다 — 받는 배열 형식이 그 길이를 정한다.
             */
            static void appendField( utf8* pOut, size_t& inoutLength, utf8 separator, int64 value, uint32 digitCount ) noexcept
            {
                if ( separator != '\0' )
                    pOut[inoutLength++] = separator;
                uint64 remaining = value < 0 ? 0u : static_cast<uint64>( value );
                for ( uint32 index = digitCount; index > 0; --index )
                {
                    pOut[inoutLength + index - 1] = static_cast<utf8>( '0' + remaining % kDecimalBase );
                    remaining /= kDecimalBase;
                }
                inoutLength += digitCount;
            }

            /** @brief 날짜 칸 사이에 @p dateSeparator, 날짜와 시각 사이에 @p middle, 시각 칸 사이에 @p timeSeparator 를 두고 널로 끝냅니다. */
            static void writeText( utf8* pOut, const DateTime& value, utf8 dateSeparator, utf8 middle, utf8 timeSeparator ) noexcept
            {
                size_t length = 0;
                appendField( pOut, length, '\0', value._date._year, kYearDigitCount );
                appendField( pOut, length, dateSeparator, value._date._month, kFieldDigitCount );
                appendField( pOut, length, dateSeparator, value._date._day, kFieldDigitCount );
                appendField( pOut, length, middle, value._hour, kFieldDigitCount );
                appendField( pOut, length, timeSeparator, value._minute, kFieldDigitCount );
                appendField( pOut, length, timeSeparator, value._second, kFieldDigitCount );
                pOut[length] = '\0';
            }
        };
    } // namespace

    void DateTime::writeFileNameText( utf8 ( &outText )[kFileNameTextLength + 1] ) const noexcept
    {
        DateTimeInternal::writeText( outText, *this, '\0', '-', '\0' );
    }

    void DateTime::writeDisplayText( utf8 ( &outText )[kDisplayTextLength + 1] ) const noexcept
    {
        DateTimeInternal::writeText( outText, *this, '-', ' ', ':' );
    }
} // namespace sw
