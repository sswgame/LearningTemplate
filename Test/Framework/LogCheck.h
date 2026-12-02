/**
 * @file LogCheck.h
 * @brief "선언한 로그만 허용" 판정 하나입니다. 단위 테스트 케이스(`SW_EXPECT_LOG`, `TestRunner`)와 시나리오(`<ExpectLog>` · `<AllowLog>`, `AutomationLogPolicy`)가 같은 판정을 부릅니다.
 * @details 언리얼 Automation 의 `AddExpectedError` + "경고를 실패로", GoogleTest 의 `ScopedMockLog` 기대와 같은 자리다. 선언 목록을 어디서 모으는지(케이스 매크로 · 시나리오 파일)만 다르고 판정은 같다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"
#include "Core/Log/LogRecord.h"

namespace sw
{
    /** @brief 로그 줄 하나의 판정입니다. */
    enum class LogCheckResult : uint8
    {
        NotChecked, ///< 게이트가 보지 않는 줄(Info 이하, 시나리오 실행기 줄)
        Declared,   ///< 케이스 · 시나리오가 선언한 id 의 줄
        Allowed,    ///< 시나리오의 `<AllowLog>` 가 허용한 id 의 줄
        NotAllowed, ///< id 는 있으나 선언 · 허용하지 않은 줄 — 실패
        MissingID,  ///< id 가 없는 줄 — 선언할 수 없어 실패
    };

    /** @struct LogCheck @brief 로그 게이트 판정입니다(전부 static). */
    struct LogCheck
    {
        /** @brief 게이트가 보는 수준(Warning · Error)이면 true 입니다. */
        static constexpr bool isCheckedLevel( LogLevel level ) { return level == LogLevel::Error || level == LogLevel::Warning; }

        /**
         * @brief 줄 하나를 판정합니다. 선언 · 허용 목록은 부르는 쪽이 본다(@p bDeclared · @p bAllowed).
         * @param id 줄의 로그 id(`SW_LOG_WARNING_ID`). 비면 id 없는 줄이다 — 선언은 id 로만 한다(문장은 문구를 고치면 낡는다).
         */
        static constexpr LogCheckResult classify( LogLevel level, string_view id, bool bDeclared, bool bAllowed )
        {
            if ( isCheckedLevel( level ) == false )
                return LogCheckResult::NotChecked;
            if ( bDeclared )
                return LogCheckResult::Declared;
            if ( id.empty() )
                return LogCheckResult::MissingID;
            return bAllowed ? LogCheckResult::Allowed : LogCheckResult::NotAllowed;
        }

        /** @brief 실패로 칠 판정이면 true 입니다. */
        static constexpr bool isFailure( LogCheckResult result ) { return result == LogCheckResult::NotAllowed || result == LogCheckResult::MissingID; }
    };
} // namespace sw
