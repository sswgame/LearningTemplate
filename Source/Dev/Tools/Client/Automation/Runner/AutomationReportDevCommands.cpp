/**
 * @file AutomationReportDevCommands.cpp
 * @brief 다른 프로세스가 쓴 시나리오 보고로 그 실행을 판정하는 개발 명령 `scenario.expectpassed` 입니다.
 * @details 분리 실행(`Process::launchDetached`)은 종료 코드를 주지 않아, 끝나기만 기다리면 자식이 크래시로 죽거나 시나리오에 져도 통과한다. 자식에게 `-scenario-report={out}/…` 를 넘기고 끝난 뒤 이 명령을 부른다.
 */
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/Path/AbsolutePath.h"

#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationExitCode.h"

#include "Engine/Data/Serialization/JSON/JSONDocument.h"

#include "sw/config/AutomationReportKeys.gen.h"

namespace sw
{
    namespace
    {
        /** @brief `scenario.expectpassed <absolute path>` — 보고가 없거나(보고를 쓰기 전에 죽음) 종료 코드가 통과가 아니면 실패합니다. 보고를 쓴 뒤 종료하다 죽은 것은 보지 못한다. */
        DevCommandResult runExpectPassed( const vector<string>& listArgument )
        {
            const expected<AbsolutePath, DevCommandFailure> reportPath = DevCommandRegistrySubsystem::readDiskPathArgument( listArgument[0] );
            if ( reportPath.has_value() == false )
                return DevCommandFailure::make( reportPath.error() );
            string text;
            if ( FileUtil::readTextFile( *reportPath, text ).has_value() == false )
                return DevCommandFailure::makeFormat( "시나리오 보고가 없다 - 그 실행은 끝까지 돌지 못했다: %#", reportPath->str() );
            JSONDocument document;
            if ( document.parse( text, reportPath->str() ) == false )
                return DevCommandFailure::makeFormat( "시나리오 보고가 JSON 이 아니다: %#", document.getLastError() );
            int32 exitCode = 0;
            if ( document.getRoot().get( AutomationReportKey::kRun ).readMember( AutomationReportKey::kExitCode, Requirement::Required, exitCode ) == false )
                return DevCommandFailure::makeFormat( "시나리오 보고에 run.exitCode 가 없다: %#", reportPath->str() );
            const bool bPassed = exitCode == getAutomationExitStatus( AutomationResult::Passed );
            return DevCommandReply::okOrFailureFormat( bPassed, "시나리오 보고의 종료 코드 %#: %#", exitCode, reportPath->str() );
        }
    } // namespace

    SW_DEV_COMMAND( ScenarioExpectPassed, "scenario.expectpassed", "scenario.expectpassed <absolute path>",
                    "Fail unless the scenario report another process wrote (-scenario-report) says it passed", &runExpectPassed );
} // namespace sw
