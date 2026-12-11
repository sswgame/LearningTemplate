/**
 * @file AutomationEnvironmentSteps.cpp
 * @brief 자동화 시나리오의 환경 단계를 구현합니다. 개발 명령 한 줄(`DevCommand`, 언리얼 자동화의 콘솔 명령 실행에 해당)과 창 크기 바꾸기(`ResizeWindow`) · 최소화와 되돌리기(`MinimizeWindow` · `RestoreWindow`)입니다.
 * @details 개발 명령은 게임, 키트, 에디터 모듈이 `SW_DEV_COMMAND` 로 등록한 것이다(에디터의 `play`, `stop`, `editor <커맨드 id>`, `scene.saveAs` 등).
 *          Shipping 에는 개발 명령이 없으므로 `DevCommand` 를 쓴 시나리오는 시작할 때 읽기 오류다.
 */
#include "pch.h"

#include "Dev/Tools/Client/Automation/Scenario/AutomationEnvironmentSteps.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Automation/AutomationScenario.h"
#include "Dev/Engine/Automation/AutomationStepParams.h"
#include "Dev/Engine/Automation/AutomationStepRegistry.h"
#include "Dev/Engine/Automation/IAutomationStepContext.h"
#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Window/GenericWindow.h"
#include "Engine/Window/MainWindowSubsystem.h"

namespace sw
{
    namespace
    {
        struct AutomationEnvironmentStepsInternal
        {
            /** @brief 명령 실패를 알릴 글입니다. 까닭이 비었으면(인자가 잘못됐다) 사용법입니다. */
            static string_view describeFailure( const DevCommandFailure& failure, string_view usage ) { return failure._reason.empty() ? usage : string_view{ failure._reason }; }

            static expected<void> validateDevCommand( const AutomationStep& step )
            {
                expected<AutomationDevCommandParams> read = step.readProperties<AutomationDevCommandParams>();
                if ( read.has_value() == false )
                    return unexpected( read.error() );
#if !defined( SW_SHIPPING )
                // 인자에는 비밀이 들 수 있다 — 명령 이름(0 번)만 남기고 줄 사본과 낱말을 지운다.
                vector<string> listToken   = StringUtil::splitQuotedTokens( read->_line );
                const bool     bEmpty      = listToken.empty();
                const string   commandName = bEmpty ? string{} : listToken[0];
                StringUtil::wipeSecret( listToken );
                StringUtil::wipeSecret( read->_line );
                if ( bEmpty )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "line is empty" } );
                // 단계 종류 검사와 같은 때(시작 조건이 참인 프레임)라 게임과 에디터 모듈의 명령이 이미 등록되어 있다.
                if ( engine::getSubsystem<DevCommandRegistrySubsystem>().findCommand( commandName ) == nullptr )
                    return unexpected( Error{ ErrorKind::NotFound, "unknown dev command", commandName } );
                return {};
#else
                return unexpected( Error{ ErrorKind::Unsupported, "dev commands are compiled out of Shipping" } );
#endif
            }

            static bool runDevCommand( IAutomationStepContext& runner, const AutomationStep& step )
            {
#if !defined( SW_SHIPPING )
                const AutomationDevCommandParams& params = step.readValidatedProperties<AutomationDevCommandParams>();
                expected<string>                  line   = AutomationEnvironmentSteps::expandVariables( params._line );
                if ( line.has_value() == false )
                {
                    runner.recordFailure( step, AutomationStep::describeReason( line.error() ) );
                    return true;
                }
                // 펼친 줄 · 낱말 · 인자 사본에는 비밀 인자가 들 수 있다 — 명령에 넘긴 뒤 모두 지운다.
                vector<string> listToken = StringUtil::splitQuotedTokens( *line );
                StringUtil::wipeSecret( *line );
                const DevCommandRegistration* pCommand = listToken.empty() ? nullptr : engine::getSubsystem<DevCommandRegistrySubsystem>().findCommand( listToken[0] );
                if ( pCommand == nullptr )
                {
                    StringUtil::wipeSecret( listToken );
                    // 검사 뒤에 모듈이 언로드됐다(핫 리로드). 실패로 적고 이어 간다.
                    runner.recordFailure( step, "the dev command is no longer registered" );
                    return true;
                }
                const DevCommandResult result = DevCommandRegistrySubsystem::runTokens( *pCommand, listToken );
                StringUtil::wipeSecret( listToken );
                const optional<string> mismatch = AutomationEnvironmentSteps::findDevCommandMismatch( result, params._expect, pCommand->_pUsage );
                if ( mismatch.has_value() )
                    runner.recordFailure( step, *mismatch );
                else if ( result.has_value() )
                    SW_LOG_INFO_ID( "DevCommand.Reply", "%# -> %#", step.describe(), result->toString() );
                else
                    SW_LOG_INFO_ID( "DevCommand.Refused", "%# -> %#", step.describe(), describeFailure( result.error(), pCommand->_pUsage ) );
                return true;
#else
                (void)runner;
                (void)step;
                return false;
#endif
            }

            /** @brief 창을 최소화하거나(@p bMinimized) 되돌립니다. 최소화 중에도 시나리오 프레임은 돈다(자동화 실행의 페이싱이 최소화보다 앞선다 — `FramePacer`). */
            static bool setMinimized( IAutomationStepContext& runner, const AutomationStep& step, bool bMinimized )
            {
                GenericWindow* pWindow = MainWindowSubsystem::findMainWindow();
                if ( pWindow != nullptr && pWindow->canMinimize() == false )
                {
                    StringBuilder<constant::buffer::kMax256> reason;
                    reason.appendFormat( "%#: this desktop cannot minimize windows (no window manager)", step.describe() );
                    runner.endScenario( AutomationStepEnd::Skip, reason.view() );
                    return true;
                }
                if ( pWindow == nullptr || pWindow->setMinimized( bMinimized ) == false )
                    runner.recordFailure( step, "this platform could not minimize or restore the window" );
                return true;
            }
            static bool runMinimize( IAutomationStepContext& runner, const AutomationStep& step ) { return setMinimized( runner, step, true ); }
            static bool runRestore( IAutomationStepContext& runner, const AutomationStep& step ) { return setMinimized( runner, step, false ); }

            /** @brief 창을 창 모드의 그 클라이언트 크기로 바꿉니다. 창의 최소 크기보다 작으면 창이 최소 크기에서 멈춘다(그것을 보는 단언은 뒤 단계가 한다). */
            static bool runResize( IAutomationStepContext& runner, const AutomationStep& step )
            {
                const AutomationResizeWindowParams params      = step.readValidatedProperties<AutomationResizeWindowParams>();
                MainWindowSubsystem*               pWindowHost = engine::findSubsystem<MainWindowSubsystem>();
                GenericWindow*                     pWindow     = pWindowHost != nullptr ? pWindowHost->getWindow() : nullptr;
                if ( pWindow == nullptr || pWindow->setDisplayMode( WindowDisplayMode::Windowed, params._width, params._height ) == false )
                {
                    runner.recordFailure( step, "this platform could not resize the window" );
                    return true;
                }
                // 창의 최소 크기보다 작게 요청했으면 창은 최소 크기에서 멈춘다 — 그 크기를 기다린다.
                pWindowHost->setPendingClientSize( std::max( params._width, pWindow->getMinimumClientWidth() ), std::max( params._height, pWindow->getMinimumClientHeight() ) );
                return true;
            }
        };
    } // namespace

    expected<string> AutomationEnvironmentSteps::expandVariables( string_view line )
    {
        static constexpr string_view kOpen = "{gv_";
        // 줄에는 비밀 인자가 들 수 있다 — 값을 먼저 모아 크기를 한 번에 잡는다(늘며 옮긴 앞 버퍼는 호출자가 지울 수 없다).
        vector<string> listValue;
        size_t         expandedSize = line.size();
        size_t         position     = 0;
        for ( size_t open = line.find( kOpen ); open != string_view::npos; open = line.find( kOpen, position ) )
        {
            const size_t close = line.find( '}', open );
            if ( close == string_view::npos )
                return unexpected( Error{ ErrorKind::InvalidArgument, "the {gv_...} token is not closed", line.substr( open, line.find( ' ', open ) - open ) } ); // 줄 전체는 비밀 인자를 실을 수 있어 그 자리 낱말만 적는다
            const string_view         name  = line.substr( open + 1, close - open - 1 );
            const GlobalVariableInfo* pInfo = engine::getSubsystem<GlobalVariableManager>().findVariable( name );
            if ( pInfo == nullptr )
                return unexpected( Error{ ErrorKind::NotFound, "unknown global variable", name } );
            listValue.push_back( pInfo->getValueAsString() );
            expandedSize += listValue.back().size();
            position = close + 1;
        }
        string expanded;
        expanded.reserve( expandedSize );
        position = 0;
        for ( const string& value : listValue )
        {
            const size_t open = line.find( kOpen, position );
            expanded.append( line.substr( position, open - position ) ).append( value );
            position = line.find( '}', open ) + 1;
        }
        expanded.append( line.substr( position ) );
        return expanded;
    }

    optional<string> AutomationEnvironmentSteps::findDevCommandMismatch( const DevCommandResult& result, AutomationDevCommandResult expect, string_view usage )
    {
        const bool bWantFailure = expect == AutomationDevCommandResult::Failed;
        if ( result.has_value() && bWantFailure )
            return string( "the dev command succeeded but the step expects Failed" );
        if ( result.has_value() || bWantFailure )
            return nullopt;
        StringBuilder<constant::buffer::kMax256> text;
        text.appendFormat( "dev command failed: %#", AutomationEnvironmentStepsInternal::describeFailure( result.error(), usage ) );
        return string( text.view() );
    }

    bool AutomationEnvironmentSteps::isWindowResizeApplied()
    {
        MainWindowSubsystem* const pWindowHost = engine::findSubsystem<MainWindowSubsystem>();
        return pWindowHost == nullptr || pWindowHost->consumePendingClientSize(); // 창 주인이 없으면 요청도 없다
    }

    // 등록은 글자 리터럴만 받는다(SW_AUTOMATION_STEP) — 실행기 · 검사가 견주는 상수와 같은 글인지 컴파일이 본다.
    static_assert( string_view( AutomationEnvironmentSteps::kDevCommandKind ) == "DevCommand", "the DevCommand step registration must use kDevCommandKind's text" );
    SW_AUTOMATION_STEP( devCommand, "DevCommand", &AutomationEnvironmentStepsInternal::runDevCommand, &AutomationEnvironmentStepsInternal::validateDevCommand, AutomationStepDesc{}, Simulation );
    SW_AUTOMATION_STEP( resizeWindow, "ResizeWindow", &AutomationEnvironmentStepsInternal::runResize, &AutomationStep::validateProperties<AutomationResizeWindowParams>, AutomationStepDesc{}, Simulation );
    SW_AUTOMATION_STEP( minimizeWindow, "MinimizeWindow", &AutomationEnvironmentStepsInternal::runMinimize, &AutomationStep::validateProperties<AutomationNoParams>, AutomationStepDesc{}, Simulation );
    SW_AUTOMATION_STEP( restoreWindow, "RestoreWindow", &AutomationEnvironmentStepsInternal::runRestore, &AutomationStep::validateProperties<AutomationNoParams>, AutomationStepDesc{}, Simulation );
} // namespace sw
