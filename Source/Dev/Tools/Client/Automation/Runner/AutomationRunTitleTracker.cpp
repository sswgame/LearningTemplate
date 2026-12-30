#include "pch.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationRunTitleTracker.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PathUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Diagnostics/Automation/IAutomationRuntime.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationScenarioChain.h"

#include "Engine/Base/Frame/EngineFrameHooks.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Platform/Window/GenericWindow.h"
#include "Engine/Platform/Window/MainWindowSubsystem.h"
#include "Engine/Rendering/Graphics/RHI/RHI.h"
#include "Engine/Rendering/Graphics/RHI/RHIBackendInfo.h"
#include "Engine/System/Subsystem/EngineDevArguments.h"

namespace sw
{
    string AutomationRunTitleInput::makeSummary( const AutomationRunTitleInput& input )
    {
        StringBuilder<constant::buffer::kMax256> summary;
        if ( input._scenarioName.empty() == false )
            summary.append( string_view{ input._scenarioName } );
        else if ( input._benchSummary.empty() == false )
            summary.appendFormat( "bench %#", input._benchSummary );
        else
            summary.append( "bench" );
        if ( input._backendName.empty() == false )
            summary.appendFormat( " \xC2\xB7 %#", input._backendName ); // " · "
        if ( input._scenarioName.empty() == false && input._stepType.empty() == false )
            summary.appendFormat( " \xC2\xB7 step %# %#", input._stepNumber, input._stepType );
        summary.appendFormat( " \xC2\xB7 f%#", input._frame );
        return summary.toString();
    }

    string AutomationRunTitleInput::makeStepLogLine( string_view scenarioName, uint32 stepNumber, string_view stepType, uint32 frame )
    {
        StringBuilder<constant::buffer::kMax256> line;
        line.appendFormat( "[Scenario] %# step %# %# frame %#", scenarioName, stepNumber, stepType, frame );
        return line.toString();
    }

    namespace
    {
        /** @brief 재현 명령의 인자 규칙입니다 — 무엇을 버리고 무엇을 가리는지가 이 구조체 하나에 있습니다. */
        struct AutomationReproduceRules
        {
            /** @brief 보고 · 녹화 · 크래시 보고처럼 시나리오의 결과를 바꾸지 않고 사용자 쪽 경로 · 주소를 싣는 인자의 이름(앞의 `-` 없이)입니다. 재현 명령에서 뺀다. */
            static constexpr string_view kArrDroppedName[] = { "scenario-report", "scenario-record", "scenario-record-watches", "crash-reporter" };
            /** @brief 이름에 이 조각이 들어 있으면(대소문자 무시) 값이 비밀이다 — 이름은 남기고 값을 `REDACTED` 로 가린다. */
            static constexpr string_view kArrSecretFragment[] = { "token", "secret", "password", "passwd", "apikey", "api_key", "api-key", "credential", "auth", "license" };
            /** @brief 비밀 값을 대신하는 글입니다(셸에서 따옴표 없이 써도 뜻이 변하지 않는 글자만). */
            static constexpr string_view kRedactedValue = "REDACTED";
            /** @brief 백엔드를 고르는 인자 이름인지입니다(원본에 하나라도 있으면 실행기가 백엔드를 덧붙이지 않는다). 백엔드 플래그는 백엔드 기술자 표의 명령줄 이름이다. */
            static bool isBackendName( string_view name ) { return name == SW_GLOBAL_VARIABLE_NAME( gv_rhiBackend ) || RHIBackendInfoTable::findByCommandLineName( name ) != nullptr; }

            static bool isDropped( string_view name )
            {
                return VectorUtil::contains( kArrDroppedName, name );
            }

            static bool isSecret( string_view name )
            {
                // 비밀로 등록한 전역 변수(`GlobalVariableType::Secret`)는 이름과 무관하게 가린다 — 이름 조각만 보면 조각이 없는 비밀(`-gv_<이름>Key=…`)이
                // 재현 명령(보고 · 행 덤프 · 로그)에 평문으로 남는다. 조각 표는 등록하지 않은 인자(실행 인자 · 키트 옵션)의 그물로 남긴다.
                GlobalVariableManager* const    pVariables = engine::EngineScopeUtil::findSubsystem<GlobalVariableManager>();
                const GlobalVariableInfo* const pVariable  = pVariables != nullptr ? pVariables->findVariable( name ) : nullptr;
                if ( pVariable != nullptr && pVariable->_type == GlobalVariableType::Secret )
                    return true;
                const string lower = StringUtil::toLower( name );
                for ( const string_view fragment : kArrSecretFragment )
                {
                    if ( string_view{ lower }.find( fragment ) != string_view::npos )
                        return true;
                }
                return false;
            }

            /** @brief 인자 하나에 규칙을 적용합니다. 버리면 false 이고, 비밀 값은 가려서 @p outArgument 에 씁니다. */
            [[nodiscard]] static bool apply( string_view argument, string& outArgument )
            {
                const string_view name = CommandLine::getArgumentName( argument );
                if ( isDropped( name ) )
                    return false;
                const size_t equalPosition = argument.find( '=' );
                if ( isSecret( name ) && equalPosition != string_view::npos )
                {
                    outArgument = string{ argument.substr( 0, equalPosition + 1 ) };
                    outArgument += kRedactedValue;
                    return true;
                }
                outArgument = string{ argument };
                return true;
            }

            /** @brief 원본 인자 가운데 이름이 @p name 인 것이 있는지 봅니다. */
            static bool hasName( const vector<string>& listArgument, string_view name )
            {
                for ( const string& argument : listArgument )
                {
                    if ( CommandLine::getArgumentName( argument ) == name )
                        return true;
                }
                return false;
            }
        };

        /** @struct AutomationRunTitleTrackerInternal @brief 이 .cpp 만 쓰는 함수입니다. */
        struct AutomationRunTitleTrackerInternal
        {
            /** @brief `<기본 제목> — <요약>` 을 `kMaxTitleBytes` 안으로 줄여 씁니다(UTF-8 글자 중간을 자르지 않는다). */
            static string makeWindowTitle( const AutomationRunTitleInput& input )
            {
                StringBuilder<constant::buffer::kMax256> title;
                if ( input._baseTitle.empty() == false )
                    title.appendFormat( "%# \xE2\x80\x94 ", input._baseTitle ); // " — "
                title.append( string_view{ AutomationRunTitleInput::makeSummary( input ) } );
                return StringUtil::truncateWithEllipsis( title.view(), AutomationRunTitleInput::kMaxTitleBytes );
            }

            /** @brief `gv_stressTest` 로 시작하는 `이름=값` 글만 골라 이름순으로 공백으로 이어 한 줄로 씁니다. */
            static string makeBenchSummary( vector<string> listPair )
            {
                static constexpr string_view kPrefix = "gv_stressTest";
                (void)VectorUtil::removeIf( listPair, []( const string& pair )
                { return string_view{ pair }.substr( 0, kPrefix.size() ) != kPrefix; } ); // 지운 개수는 쓰지 않는다 — 요약에는 남은 쌍만 든다
                VectorUtil::sort( listPair );
                return StringUtil::join( listPair, " " );
            }
        };
    } // namespace

    string AutomationRunTitleInput::makeReproduceCommand( const AutomationReproduceInput& input )
    {
        using Rules                = AutomationReproduceRules;
        const bool bScenarioInArgs = Rules::hasName( input._listOriginalArgument, "scenario" );
        if ( bScenarioInArgs == false && input._scenarioArgument.empty() )
            return string{};
        // 공백이나 점이 든 인자는 감싼다 — PowerShell 이 `-scenario=a.b.xml` 을 점에서 쪼갠다.
        const auto appendArgument = []( string& inoutCommand, string_view argument )
        {
            inoutCommand += ' ';
            const bool bNeedsQuote = argument.find_first_of( " ." ) != string_view::npos;
            if ( bNeedsQuote )
                inoutCommand += '"';
            inoutCommand += argument;
            if ( bNeedsQuote )
                inoutCommand += '"';
        };
        // 실행 파일 이름은 타깃 · 플랫폼마다 다르다(Linux 의 `App`, 서버 타깃). 따옴표는 공백이 있을 때만 — PowerShell 은 따옴표로 시작하는 첫 낱말을 실행하지 않는다.
        const AbsolutePath executablePath = FileUtil::getExecutablePath();
        const string_view  executableName = PathUtil::getFileNamePart( executablePath.str() );
        string             command;
        if ( executableName.find( ' ' ) != string_view::npos )
        {
            command += '"';
            command += executableName;
            command += '"';
        }
        else
        {
            command += executableName;
        }
        // 원본 인자를 그대로 옮긴다(버릴 것과 비밀 값만 규칙이 거른다). 아래는 원본에 없는 것만 실행기가 아는 값으로 채운다(세션 없이 돈 실행 · 실제 백엔드).
        for ( const string& original : input._listOriginalArgument )
        {
            string argument;
            if ( Rules::apply( original, argument ) )
                appendArgument( command, argument );
        }
        const auto hasInOriginal = [&]( string_view name )
        { return Rules::hasName( input._listOriginalArgument, name ); };
        // 경로가 들 수 있어(-scenario=) 잘리지 않게 StringBuilder 로 만든다.
        StringBuilder<constant::buffer::kMax1024> namedArgument;
        const bool                                bBackendInArgs = ContainerUtil::containsIf( input._listOriginalArgument,
                                                                                              [&]( const string& argument )
        { return Rules::isBackendName( CommandLine::getArgumentName( argument ) ); } );
        if ( input._backendName.empty() == false && bBackendInArgs == false )
        {
            namedArgument.clear();
            namedArgument.appendFormat( "-%#=%#", SW_GLOBAL_VARIABLE_NAME( gv_rhiBackend ), input._backendName );
            appendArgument( command, namedArgument.view() );
        }
        if ( input._bEditor && hasInOriginal( "EnableEditor" ) == false )
            appendArgument( command, "-EnableEditor" );
        if ( bScenarioInArgs == false )
        {
            namedArgument.clear();
            namedArgument.appendFormat( "-%#=%#", EngineDevArguments::kScenario._pSpelling, input._scenarioArgument );
            appendArgument( command, namedArgument.view() );
        }
        if ( input._failurePolicy == ScenarioFailurePolicy::KeepGoing && hasInOriginal( "scenario-keep-going" ) == false )
            appendArgument( command, "-scenario-keep-going" );
        for ( const string& extra : input._listExtraArgument )
        {
            string argument;
            if ( hasInOriginal( CommandLine::getArgumentName( extra ) ) == false && Rules::apply( extra, argument ) )
                appendArgument( command, argument );
        }
        return command;
    }

    AutomationRunTitleTracker::AutomationRunTitleTracker()
        : _initialTitle{}
        , _lastBase{}
        , _benchSummary{}
        , _lastStepType{}
        , _frame{ 0 }
        , _lastStepNumber{ 0 }
        , _bInitialized{ SW_FALSE }
        , _bRunShown{ SW_FALSE }
    {
    }

    AutomationRunTitleTracker::~AutomationRunTitleTracker() = default;

    void AutomationRunTitleTracker::reset()
    {
        // `clear` 만으로는 힙 버퍼가 남는다. 빈 글과 맞바꾸지 않는 것은 Debug STL 이 맞바꾼 글의 프록시를 새로 잡은 블록으로 남기기 때문이다.
        for ( string* pText : { &_initialTitle, &_lastBase, &_benchSummary, &_lastStepType } )
        {
            pText->clear();
            pText->shrink_to_fit();
        }
        _frame          = 0;
        _lastStepNumber = 0;
        _bInitialized   = SW_FALSE;
        _bRunShown      = SW_FALSE;
    }

    void AutomationRunTitleTracker::onFrameEnd( MainWindowSubsystem* pTitleTarget, const CommandLine* pCommandLine, string_view backendName,
                                                const AutomationRunStatus* pRunStatus )
    {
        if ( _bInitialized == false )
        {
            _bInitialized = SW_TRUE;
            if ( pCommandLine != nullptr )
            {
                vector<string> listPair;
                for ( const string& name : pCommandLine->collectPendingGlobalNames() )
                {
                    string value;
                    if ( pCommandLine->tryGetPendingGlobalValue( name, value ) == false )
                        continue;
                    StringBuilder<constant::buffer::kMax256>::emplaceFormatTo( listPair, "%#=%#", name, value );
                }
                _benchSummary = AutomationRunTitleTrackerInternal::makeBenchSummary( std::move( listPair ) );
            }
            if ( _benchSummary.empty() == false )
                SW_LOG_INFO_ID( "Automation.BackendArgs", "[Bench] backend %# args %#", string{ backendName }.c_str(), _benchSummary.c_str() );
            const GenericWindow* const pWindow = pTitleTarget != nullptr ? pTitleTarget->findWindow() : nullptr;
            if ( pWindow != nullptr )
                _initialTitle = pWindow->getTitle();
        }
        ++_frame;

        AutomationRunTitleInput input;
        const bool              bScenario    = pRunStatus != nullptr;
        const string_view       scenarioName = bScenario ? string_view{ pRunStatus->_scenarioName } : string_view{}; // 프레임마다 부른다 — 복사하지 않는다
        const string_view       stepType     = bScenario ? string_view{ pRunStatus->_stepType } : string_view{};
        const uint32            stepNumber   = bScenario ? pRunStatus->_stepNumber : 0u;
        const uint32            frame        = bScenario ? pRunStatus->_frame : _frame;
        const bool              bBench       = bScenario == false && _benchSummary.empty() == false;
        if ( pTitleTarget == nullptr )
            return;
        // 제목 주인은 이 함수 하나다 — 평소 제목은 호스트가 들고(에디터가 프레임마다 정한다), 정한 적이 없으면 창이 처음 가진 제목이다.
        const string& hostBaseTitle = pTitleTarget->getBaseTitle();
        const string& baseTitle     = hostBaseTitle.empty() ? _initialTitle : hostBaseTitle;
        const bool    bBaseChanged  = baseTitle != _lastBase;
        if ( bScenario == false && bBench == false )
        {
            if ( _bRunShown || bBaseChanged )
            {
                pTitleTarget->applyWindowTitle( baseTitle.c_str() ); // 시나리오가 없거나 끝났다 — 평소 제목 그대로다
                _lastBase = baseTitle;
                _lastStepType.clear();
                _bRunShown = SW_FALSE;
            }
            return;
        }
        const bool bStepChanged = bScenario && ( stepNumber != _lastStepNumber || stepType != _lastStepType );
        const bool bRefreshDue  = _frame % AutomationRunTitleInput::kTitleRefreshFrames == 0;
        const bool bUpToDate    = bStepChanged == false && bRefreshDue == false && bBaseChanged == false && _bRunShown;
        if ( bUpToDate )
            return;
        _lastBase           = baseTitle;
        input._baseTitle    = _lastBase;
        input._scenarioName = scenarioName;
        input._backendName  = backendName;
        input._stepType     = stepType;
        input._benchSummary = _benchSummary;
        input._stepNumber   = stepNumber;
        input._frame        = frame;
        _lastStepNumber     = stepNumber;
        _lastStepType       = stepType;
        _bRunShown          = SW_TRUE;
        pTitleTarget->applyWindowTitle( AutomationRunTitleTrackerInternal::makeWindowTitle( input ).c_str() );
    }
} // namespace sw
