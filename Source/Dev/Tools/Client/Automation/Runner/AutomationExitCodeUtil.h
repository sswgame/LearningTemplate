/**
 * @file AutomationExitCodeUtil.h
 * @brief 시나리오 결과(`AutomationResult`)를 App 프로세스 종료 코드로 번역합니다. 종료 코드 표의 유일한 정의 자리입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/EnumArray.h"
#include "Core/Log/Logger.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationResult.h"

#include "Engine/Base/Frame/EngineFrameHooks.h"

#include "sw/config/ProcessExitCodes.gen.h"

namespace sw
{
    /** @brief 시나리오 결과를 프로세스 종료 코드로 바꿉니다. */
    struct AutomationExitCodeUtil
    {
        /**
         * @brief 결과의 프로세스 종료 코드입니다(아직 도는 중이면 빈 값 `kEngineFrameRunning`). 숫자는 종료 코드 표(`Config/Build/ProcessExitCodes.json` → `ProcessExitCode`)에만 있고,
         *        백엔드마다 실행(`AutomationPerBackend`)과 CTest(`SW_EXIT_CODE_Skipped`)도 같은 표를 읽는다.
         */
        static EngineFrameExit getExitCode( AutomationResult result )
        {
            if ( result == AutomationResult::Running )
                return kEngineFrameRunning;
            // Running 줄은 위에서 돌려줘 읽지 않는다.
            static constexpr auto kArrExitCode = EnumArray<AutomationResult, ProcessExitCode>::makeKeyed( {
                {     AutomationResult::Running,       ProcessExitCode::Failed},
                {      AutomationResult::Passed,       ProcessExitCode::Passed},
                {      AutomationResult::Failed,       ProcessExitCode::Failed},
                {   AutomationResult::LoadError,    ProcessExitCode::LoadError},
                {    AutomationResult::TimedOut,     ProcessExitCode::TimedOut},
                {     AutomationResult::Skipped,      ProcessExitCode::Skipped},
                {AutomationResult::UnhandledLog, ProcessExitCode::UnhandledLog},
            } );
            return kArrExitCode[result];
        }

        /** @brief 끝난 결과 @p result 의 종료 상태(프로세스가 내는 정수)입니다. 자식 프로세스의 종료 코드와 견주는 자리(`AutomationPerBackend`)와 보고가 쓴다. 도는 중(`Running`)은 끝난 결과가 아니라 멈춘다. */
        static int32 getExitStatus( AutomationResult result )
        {
            const EngineFrameExit exitCode = getExitCode( result );
            if ( exitCode.has_value() == false )
                FatalFormat::reportFatalError( "AutomationExitCodeUtil::getExitStatus: a running scenario has no exit status" );
            return static_cast<int32>( *exitCode );
        }

        /**
         * @brief 시나리오를 돌린 프로세스가 엔진을 다 내린 뒤의 종료 코드입니다. 내리기 전 코드 @p exitCode 가 통과인데 종료 중 Error 줄이 늘었으면 `UnhandledLog` 입니다.
         * @details 시나리오의 로그 게이트는 끝 단계에서 닫힌다 — 그 뒤의 오류(`RHI.AllocationLeak` 등)는 여기서만 본다. 이미 진 코드 · 건너뜀은 그대로 둔다(첫 까닭이 이긴다).
         */
        [[nodiscard]] static constexpr int32 resolveShutdownExitStatus( int32 exitCode, uint64 errorCountBefore, uint64 errorCountAfter )
        {
            const bool bFailedInShutdown = exitCode == static_cast<int32>( ProcessExitCode::Passed ) && errorCountAfter > errorCountBefore;
            return bFailedInShutdown ? static_cast<int32>( ProcessExitCode::UnhandledLog ) : exitCode;
        }

        /**
         * @brief 할당을 추적한 실행(`-memory-tracking`)이 엔진을 다 내린 뒤의 종료 코드입니다. 통과였는데 남은 바이트 @p leakedBytes 가 @p maxLeakedBytes 를 넘으면 `Failed` 입니다.
         * @details 보고가 오지 않았으면(빈 값) 누수를 보지 못한 것이라 그것도 `Failed` 다. 이미 진 코드 · 건너뜀은 그대로 둔다(첫 까닭이 이긴다).
         */
        [[nodiscard]] static int32 resolveShutdownLeakStatus( int32 exitCode, const optional<uint64>& leakedBytes, uint64 maxLeakedBytes )
        {
            const bool bWithinLimit = leakedBytes.has_value() && *leakedBytes <= maxLeakedBytes;
            const bool bLeaked      = exitCode == static_cast<int32>( ProcessExitCode::Passed ) && bWithinLimit == false;
            return bLeaked ? static_cast<int32>( ProcessExitCode::Failed ) : exitCode;
        }
    };

} // namespace sw
