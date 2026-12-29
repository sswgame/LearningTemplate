/**
 * @file FatalFormat.h
 * @brief 이어 갈 수 없는 결함을 한 줄로 남기고 멈추는 `reportFatalError` 와 그 서식 형식입니다. 로그 헤더(`Logger.h`)를 끌어오지 않고 아래 층(이름 테이블 · 등록 목록)이 쓰게 따로 둔다.
 * @details 몸통(stderr · 로그 · 백엔드 비우기 · `std::abort`)은 줄 밖 `sw::internal::LowLevelReportUtil::reportFatal`(`Core/Base/Macros.h`)이다. 여기는 서식을 짓는 템플릿만 있다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/FormatString.h"

/**
 * @def SW_COMPILE_ERROR_IF
 * @brief 함수 선언 끝에 붙여, 부르는 자리의 인자가 상수식일 때 @p cond 가 참이면 컴파일 오류로 만듭니다(clang `diagnose_if`). 다른 컴파일러에서는 아무 일도 하지 않습니다.
 * @details 서식을 매크로가 아니라 함수 인자로 받는 자리(`reportFatalError`)는 C++17 형식만으로 글자를 볼 수 없다. 인자가 상수식이 아니면 조용히 지나므로 검사이지 계약이 아니다.
 */
#if defined( __clang__ )
    #define SW_COMPILE_ERROR_IF( cond, message ) __attribute__( ( diagnose_if( cond, message, "error" ) ) )
#else
    #define SW_COMPILE_ERROR_IF( cond, message )
#endif

namespace sw
{
    /** @brief `reportFatalError` 의 서식 글과 부른 자리입니다. 서식은 글자 상수만 받는다(부르면 저절로 만들어진다). */
    struct FatalFormat
    {
        string_view     _format;
        source_location _location;

        template <size_t Count>
        constexpr FatalFormat( const utf8 ( &arrFormat )[Count], source_location location = source_location::current() ) noexcept // NOLINT(misc-explicit-constructor): 서식 리터럴이 부른 자리(`source_location`)와 함께 이 형식으로 바뀐다
            : _format{ arrFormat, Count - 1 }
            , _location{ location }
        {
        }

        /**
         * @brief 이어 갈 수 없는 결함을 한 줄로 남기고 모든 구성에서 멈춥니다(언리얼 `UE_LOG(Fatal)` · LLVM `report_fatal_error` 자리).
         * @details 서식은 `SW_LOG_*` 와 같은 `formatstring` 서식(`%#`)입니다. 줄은 stderr 에 먼저 동기로 쓰이고 로그로도 가며, 비동기 백엔드를 비운 뒤
         *          `std::abort` 합니다(`sw::internal::LowLevelReportUtil::reportFatal`). 로그 수준 필터 · 컴파일 제외를 타지 않습니다. 로그보다 아래 층은 `SW_LOW_LEVEL_FATAL`.
         *          버퍼를 부르는 쪽 프레임에 두지 않게 줄 밖에 둔다(`internal::LogFormatUtil::writeFormattedLog` 와 같은 까닭).
         */
        template <typename... Args>
        [[noreturn]] static SW_NOINLINE void reportFatalError( const FatalFormat format, const Args&... args ) noexcept
            SW_COMPILE_ERROR_IF( FormatString::countPlaceholders( format._format ) != sizeof...( Args ), "fatal error format: the number of placeholders and arguments differ" )
                SW_COMPILE_ERROR_IF( FormatString::hasBareConversion( format._format ), "fatal error format: write %# instead of a bare %d, %i, %u or %s" );
    };

    template <typename... Args>
    SW_NOINLINE void FatalFormat::reportFatalError( const FatalFormat format, const Args&... args ) noexcept
    {
        utf8 arrMessage[constant::buffer::kMax8192];
        formatstring( arrMessage, constant::buffer::kMax8192, format._format, args... );
        internal::LowLevelReportUtil::reportFatal( arrMessage, format._location );
    }
} // namespace sw
