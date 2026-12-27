#include "pch.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationSessionSubsystem.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Base/Constants.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Diagnostics/MemoryProfiler.h"
#include "Core/File/FileUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationScenario.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationStepRegistry.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationTimeLimits.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationExitCodeUtil.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationGoldenUtil.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationHangWatchdog.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationLogPolicy.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationPerBackend.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationRunPolicy.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationRunner.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationScenarioChain.h"
#include "Dev/Tools/Client/Automation/Scenario/AutomationScratchWorkspace.h"
#include "Dev/Tools/Client/Automation/Scenario/AutomationUserDataRoot.h"
#include "Dev/Tools/Client/Shader/ShaderHotReloadSubsystem.h"
#include "Dev/Tools/DevToolsArguments.h"

#include "Engine/Base/Module/IDevToolsModule.h"
#include "Engine/Base/Module/ModuleSubsystemAutoRegister.h"
#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Gameplay/UserSettings/UserSettingsSubsystem.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Window/GenericWindow.h"
#include "Engine/Platform/Window/MainWindowSubsystem.h"
#include "Engine/Rendering/Graphics/RHI/RHI.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCacheSubsystem.h"
#include "Engine/Rendering/Graphics/View/ScreenshotRequestQueueSubsystem.h"
#include "Engine/Rendering/Renderer/Interface/IEngineRenderer.h"
#include "Engine/System/Config/GameSelection.h"
#include "Engine/System/Launch/Engine.h"
#include "Engine/System/Launch/HeadlessSubsystem.h"
#include "Engine/System/Module/IHostModule.h"
#include "Engine/System/Subsystem/EngineDevArguments.h"
#include "Engine/UI/Input/UIInputRouter.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneLaunchVariables.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        /**
         * @class AutomationShutdownWatch
         * @brief 시나리오 실행 뒤 프로세스 종료를 지켜보는 감시입니다(`IAutomationRuntime::watchShutdown`) — 행(실행기의 감시와 같은 스레드 · 행 처리) · 종료 중에 늘어난 Error 줄 · 남은 할당을 본다.
         * @details 단계 보고는 이미 썼다 — 행 보고 경로를 비워 덮지 않고, stderr 줄과 종료 코드 12 만 남긴다. 크래시 처리기는 넘기지 않는다(종료 도중 서비스가 먼저 내려간다).
         */
        class AutomationShutdownWatch final : public IAutomationShutdownWatch
        {
        public:
            /** @param maxLeakedBytes 남아도 되는 바이트. 빈 값이면 누수를 보지 않는다(할당을 추적하지 않은 실행은 셀 것이 없다). */
            AutomationShutdownWatch( string_view lastStage, const optional<uint64>& maxLeakedBytes )
                : _errorCountAtStart{ Logger::getErrorCount() }
                , _maxLeakedBytes{ maxLeakedBytes }
                , _leakedBytes{ nullopt }
                , _leakSubscription{ MemoryProfiler::registerShutdownLeakReceiver( &_leakedBytes ) }
                , _watchdog{}
            {
                AutomationHangPayload payload;
                AutomationHangPayload::assign( payload._scenario, AutomationHangPayload::kScenarioBytes, lastStage );
                AutomationHangPayload::assign( payload._lastStep, AutomationHangPayload::kLastStepBytes, "process shutdown after the scenario run (engine / module teardown)" );
                const Duration limit           = AutomationRunner::scaleWallTime( AutomationTimeLimits::kShutdownWall );
                payload._wallLimitMilliseconds = static_cast<uint32>( limit.toMilliseconds() );
                _watchdog.publish( payload );
                AutomationHangWatchdog::Settings settings;
                settings._start    = MonotonicClock::now();
                settings._limit    = limit;
                settings._grace    = AutomationTimeLimits::kHangGrace;
                settings._exitCode = AutomationExitCodeUtil::getExitStatus( AutomationResult::TimedOut );
                _watchdog.start( settings );
            }

            int32 resolveExitCode( int32 exitCode ) const override
            {
                const uint64 errorCount = Logger::getErrorCount();
                int32        resolved   = AutomationExitCodeUtil::resolveShutdownExitStatus( exitCode, _errorCountAtStart, errorCount );
                if ( resolved != exitCode ) // 로거가 내려간 뒤라 이 줄은 stderr 로 간다. 오류 줄 자신은 로거가 내려가기 전이면 로그 파일에도 있다
                    SW_LOG_ERROR_ID( "AutomationSessionSubsystem.ShutdownErrors", "[Scenario] 시나리오는 통과했지만 종료 중 Error 줄이 %# 개 남았다 - 종료 코드를 %# 로 바꾼다", errorCount - _errorCountAtStart, resolved );
                if ( _maxLeakedBytes.has_value() == false )
                    return resolved;
                const int32 beforeLeak = resolved;
                resolved               = AutomationExitCodeUtil::resolveShutdownLeakStatus( beforeLeak, _leakedBytes, *_maxLeakedBytes );
                if ( resolved != beforeLeak && _leakedBytes.has_value() )
                    SW_LOG_ERROR_ID( "AutomationSessionSubsystem.ShutdownLeak", "[Scenario] 시나리오는 통과했지만 엔진을 내린 뒤 %# 바이트가 남았다(한도 %#, 태그마다의 몫은 위 [MemoryLeak] 줄) - 종료 코드를 %# 로 바꾼다", *_leakedBytes, *_maxLeakedBytes, resolved );
                else if ( resolved != beforeLeak )
                    SW_LOG_ERROR_ID( "AutomationSessionSubsystem.ShutdownLeakUnknown", "[Scenario] 시나리오는 통과했지만 종료 누수 보고가 오지 않았다 - 종료 코드를 %# 로 바꾼다", resolved );
                return resolved;
            }

        private:
            uint64                                   _errorCountAtStart; ///< 내리기 시작할 때의 Error 줄 수 — 시나리오 구간의 오류는 실행기의 로그 게이트가 이미 판정했다
            optional<uint64>                         _maxLeakedBytes;    ///< 남아도 되는 바이트. 빈 값이면 보지 않는다
            optional<uint64>                         _leakedBytes;       ///< 메모리 프로파일러의 종료 보고가 적는다. 오지 않았으면 빈 값
            MemoryProfiler::ShutdownLeakSubscription _leakSubscription;  ///< 위 칸을 건 구독
            AutomationHangWatchdog                   _watchdog;          ///< 소멸이 감시를 내린다(`~AutomationHangWatchdog` 가 `stop`)
        };

        /** @brief 시나리오가 첫 씬을 선언하는 `<Launch>` 변수의 이름입니다. 체인의 단계는 이 씬을 새로 열고 시작한다. */
        constexpr string_view kStartSceneVariable = SW_GLOBAL_VARIABLE_NAME( gv_firstScene );
        /** @brief 단계 사이에 앞 씬을 비우는 빈 씬의 이름입니다. */
        constexpr string_view kStageResetSceneName = "AutomationScenarioReset";
        /** @brief 보이는 실행이 끝 결과를 남기는 기본 프레임 수입니다(60 Hz 로 1.5 초 — HUD 가 4 Hz 로 갱신하므로 몇 번은 읽힌다). */
        constexpr int32 kDefaultResultHoldFrames = 90;
    } // namespace

    /**
     * @brief `-gv_scenarioPresentInterval=<N>`: 지켜보는 시나리오(창이 보이는 실행)가 그린 프레임 N 개마다 하나만 화면에 내보낸다(1 = 매 프레임) — 시나리오 배속.
     * @details 그리기 · 사진 · 판정은 매 프레임 그대로이고 내보내기(DWM 합성 · VSync 대기)만 준다. 표시 경로를 보는 시나리오(`present="true"`)는 늘 매 프레임이다.
     *          게임 시간 배율(`gv_timeScale`)은 실행기가 그리지 않는 프레임에만 건다(`gv_scenarioTimeScale`, `AutomationRunner::planNextFrameSteps`) — 그린 프레임에 걸면 프레임마다 흘리는
     *          게임 시간이 바뀌어 골든이 달라진다(언리얼 `-benchmark` · 유니티 `captureFramerate` 도 그린 프레임의 시간은 고정한다).
     */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_scenarioPresentInterval, 1, "Watched scenario runs present one of every N drawn frames (1 = every frame) - scenario fast-forward" );
    /**
     * @brief `-gv_scenarioResultHoldFrames=<N>`: 창이 보이는 실행은 체인이 끝난 뒤 N 프레임 동안 끝 결과를 남기고 종료한다(0 = 바로 종료). 무인 숨김 실행은 늘 바로 끝낸다.
     * @details 판정 · 보고는 끝난 뒤라 결과를 바꾸지 않는다. 언리얼 Gauntlet 이 테스트 끝 상태를 화면에 남기고 세션을 닫는 것과 같은 자리다.
     */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_scenarioResultHoldFrames, kDefaultResultHoldFrames, "Watched scenario runs keep the final result on screen for N frames before exiting (0 = exit at once)" );

    AutomationSessionSubsystem::AutomationSessionSubsystem()
        : _pLogPolicy{ make_shared<AutomationLogPolicy>() }
        , _pRunner{ nullptr }
        , _pChain{ nullptr }
        , _recorder{}
        , _listRecordWatch{}
        , _recordPath{}
        , _reportPath{}
        , _workingFolder{}
        , _runPolicyError{}
        , _maxShutdownLeakBytes{ 0 }
        , _startWindowWidth{ 0 }
        , _startWindowHeight{ 0 }
        , _listStartVariable{}
        , _stageSnapshot{}
        , _reproduceInput{}
        , _loadRequest{}
        , _listLaterScale{}
        , _screenshotBaseline{ 0 }
        , _bUnattended{ SW_FALSE }
        , _runtime{ *this }
        , _runTitle{}
        , _runStatus{}
        , _heldExit{ kEngineFrameRunning }
        , _heldExitFrames{ 0 }
    {
    }

    AutomationSessionSubsystem::~AutomationSessionSubsystem() = default;

    AutomationSessionSubsystem::Runtime::Runtime( AutomationSessionSubsystem& owner )
        : _owner{ owner }
    {
    }

    AutomationSessionSubsystem::Runtime::~Runtime() = default;

    void AutomationSessionSubsystem::shutdownSubsystem()
    {
        // 실행기가 로그 리스너 · 입력을 빌려 쓴다 — 엔진 서비스가 사라지기 전에 떼고 비운다.
        _runtime.detach();
        _pRunner.reset();
        _pChain.reset();
        _recordPath.clear();
        _pEngineRenderer = nullptr;
    }

    bool AutomationSessionSubsystem::beginRecording( string_view outputPath, string_view watchList )
    {
        if ( ScenarioRecorder::isAllowedOutputPath( outputPath ) == false )
        {
            SW_LOG_ERROR_ID( "AutomationSessionSubsystem.OutputMustRelativePath", "[ScenarioRecord] the output must be a relative path under Automation/ ending in .scenario.xml, got '%#'", string( outputPath ).c_str() );
            return false;
        }
        _recordPath      = string( outputPath );
        _listRecordWatch = AutomationScenarioChain::splitList( watchList );
        SW_LOG_INFO_ID( "AutomationSessionSubsystem.RecordingPlayCheckpoint", "[ScenarioRecord] recording the play into %# (%# checkpoint(s))", _recordPath.c_str(), static_cast<uint32>( _listRecordWatch.size() ) );
        return true;
    }

    void AutomationSessionSubsystem::startRecordingWhenReady()
    {
        if ( _recordPath.empty() || _recorder.isRecording() )
            return;
        Scene*                   pScene   = engine::getSubsystem<SceneSubsystem>().getActiveScene();
        const GameObjectManager* pManager = pScene != nullptr ? pScene->getObjectManager() : nullptr;
        const bool               bReady   = pManager != nullptr && pManager->hasBegunPlay() && AutomationBlocker::findWaiting( AutomationBlockScope::Start ).isWaiting() == false;
        if ( bReady )
            _recorder.start();
    }

    void AutomationSessionSubsystem::finishRecording()
    {
        if ( _recorder.isRecording() == false )
            return;
        ScenarioRecordParams settings;
        settings._name                               = AutomationScenario::getScenarioStem( _recordPath );
        settings._fixedDelta                         = _pRunner != nullptr ? _pRunner->getScenario().getFixedDelta() : settings._fixedDelta;
        settings._firstFrame                         = 0;
        settings._bIncludeSynthetic                  = true;
        settings._bStartWhenScenePlaying             = true;
        const MainWindowSubsystem* const pWindowHost = engine::findSubsystem<MainWindowSubsystem>();
        const GenericWindow*             pWindow     = pWindowHost != nullptr ? pWindowHost->findWindow() : nullptr;
        settings._clientWidth                        = pWindow != nullptr ? pWindow->getWidth() : 0;
        settings._clientHeight                       = pWindow != nullptr ? pWindow->getHeight() : 0;
        Scene*                   pScene              = engine::getSubsystem<SceneSubsystem>().getActiveScene();
        const GameObjectManager* pManager            = Scene::findObjectManager( pScene );
        for ( const string& checkpointText : _listRecordWatch )
        {
            expected<ScenarioRecordCheckpoint> checkpoint = ScenarioRecorder::readCheckpoint( checkpointText, pManager );
            if ( checkpoint.has_value() )
                settings._listCheckpoint.push_back( std::move( *checkpoint ) );
            else
                SW_LOG_WARNING_ID( "AutomationSessionSubsystem.CheckpointSkipped", "[ScenarioRecord] checkpoint %# skipped: %#", checkpointText.c_str(), checkpoint.error() );
        }
        const ScenarioRecordOutput output   = _recorder.stop( settings );
        const AbsolutePath         diskPath = ScenarioRecorder::makeOutputDiskPath( _recordPath );
        if ( FileUtil::writeFile( diskPath, output._xmlText ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "AutomationSessionSubsystem.CouldNotWrite", "[ScenarioRecord] could not write %#", _recordPath.c_str() );
            return;
        }
        SW_LOG_INFO_ID( "AutomationSessionSubsystem.WroteStepCheckpointEvent", "[ScenarioRecord] wrote %# (%# step(s), %# checkpoint(s), %# event(s) skipped) - replay with -scenario=%#", _recordPath.c_str(),
                        output._writtenStepCount, static_cast<uint32>( settings._listCheckpoint.size() ), output._skippedEventCount,
                        ScenarioRecorder::makeReplayID( _recordPath ).c_str() );
    }

    void AutomationSessionSubsystem::applyPresentPolicy()
    {
        if ( _pEngineRenderer == nullptr || _pRunner == nullptr )
            return;
        // 보는 사람이 없으면 내보내지 않는다(그림 · 사진은 같다). 표시 경로를 보는 시나리오는 매 프레임 내보낸다. 지켜보는 실행(-unattended 없음)은 늘 보이고
        // `gv_scenarioPresentInterval` 프레임마다 내보낸다(배속 — `begin` 이 1 이상인지 확인했다).
        const bool   bPresents       = _pRunner->getScenario().getTestParams()._bPresents;
        const bool   bPresentSkipped = _bUnattended && bPresents == false;
        const uint32 presentInterval = bPresentSkipped ? 0u : ( bPresents ? 1u : static_cast<uint32>( gv_scenarioPresentInterval ) );
        _pEngineRenderer->setPresentInterval( presentInterval );
        // Present 캡처는 단계마다 정한다(기본 켬). 끈 단계(`presentCapture="false"`)는 사진을 찍는 프레임만 캡처를 켜는 길을 본다 — 다음 단계가 다시 켠다.
        _pEngineRenderer->setScenarioCaptureEnabled( _pRunner->getScenario().getTestParams()._bKeepsPresentCapture );
        // 무인 실행은 창도 띄우지 않는다(App 이 띄우지 않았다 — 언리얼 -RenderOffScreen). 내보내는 단계만 메인 창을 보이고, 다음 단계가 다시 정한다.
        const MainWindowSubsystem* const pWindowHost = engine::findSubsystem<MainWindowSubsystem>();
        GenericWindow* const             pWindow     = pWindowHost != nullptr ? pWindowHost->findWindow() : nullptr;
        if ( _bUnattended && pWindow != nullptr )
            pWindow->showWindow( bPresentSkipped == false );
    }

    bool AutomationSessionSubsystem::begin( string_view scenarioArgument, const AbsolutePath& reportPath, ScenarioFailurePolicy failurePolicy )
    {
        if ( gv_scenarioPresentInterval < 1 )
        {
            SW_LOG_ERROR_ID( "AutomationSessionSubsystem.PresentIntervalInvalid", "[Scenario] gv_scenarioPresentInterval=%# must be 1 or more (1 = present every frame)", static_cast<int32>( gv_scenarioPresentInterval ) );
            return false;
        }
        // 같은 커밋에서 이미 통과한 단계를 뺀다(묶음 검증 gpu-release). 표를 읽지 못하면 아래에서 단계마다 읽기 오류로 진다.
        const expected<string> scenarioList          = AutomationScenarioChain::applyPassedStageFile( scenarioArgument );
        scenarioArgument                             = scenarioList.has_value() ? string_view( *scenarioList ) : scenarioArgument;
        _reportPath                                  = reportPath;
        _workingFolder                               = FileUtil::getCurrentPath();
        const MainWindowSubsystem* const pWindowHost = engine::findSubsystem<MainWindowSubsystem>();
        const GenericWindow* const       pWindow     = pWindowHost != nullptr ? pWindowHost->findWindow() : nullptr;
        if ( pWindow != nullptr )
        {
            _startWindowWidth  = pWindow->getWidth();
            _startWindowHeight = pWindow->getHeight();
        }
        // 재현 명령의 재료 — 이 실행을 같은 게임 · 백엔드 · 에디터 · 시나리오 목록으로 다시 띄우는 데 필요한 것을 지금(엔진이 선 뒤) 모은다.
        _reproduceInput                       = AutomationReproduceInput{};
        _reproduceInput._game                 = GameSelection::getName();
        _reproduceInput._backendName          = AutomationRunner::findBackendName();
        _reproduceInput._scenarioArgument     = string( scenarioArgument );
        _reproduceInput._failurePolicy        = failurePolicy;
        const CommandLine& commandLine        = engine::getSubsystem<CommandLine>(); // 아래 전역 변수 관리자도 바로 getSubsystem 이라 묶임 검사는 두지 않는다
        _reproduceInput._bEditor              = commandLine.isFlagGiven( EngineDevArguments::kEnableEditor );
        _reproduceInput._listOriginalArgument = commandLine.getOriginalArguments();
        _loadRequest                          = readLoadRequest( commandLine );
        // 녹화(`Automation/…`)를 id(`automation/…`)로 다시 돌릴 수 있게 붙인다. 못 붙이면 오류가 남고 그 id 를 읽는 단계만 읽기 오류로 진다.
        (void)ScenarioRecorder::mountAutomationDomain();
        // 골든 · 테스트 입력(`Test/Integration/Scenario/Fixtures`)을 id(`fixture/…`)로 읽게 붙인다. 소스 트리가 없으면 붙이지 않고, 그 id 를 읽는 단계가 그 까닭으로 진다.
        (void)AutomationGoldenUtil::mountFixtureDomain();
        _listStartVariable.clear();
        vector<GlobalVariableInfo*> listVariable;
        engine::getSubsystem<GlobalVariableManager>().collectVariables( listVariable );
        for ( const GlobalVariableInfo* pVariable : listVariable )
        {
            _listStartVariable.emplace_back( pVariable->_name, pVariable->getValueAsString() );
        }
        // 대기 정책(`Config/Dev/DevConfig.json:_scenarioRun`)의 반복 실패 한도. 읽지 못하면 단계마다 읽기 오류로 끝낸다(`startStage`) — 그때 한도는 쓰이지 않는다
        // (읽기 오류에는 반복 열쇠가 없다). 1 은 그 자리를 채우는 값일 뿐이다.
        const expected<AutomationRunPolicy> runPolicy = AutomationRunPolicy::load();
        _runPolicyError                               = runPolicy.has_value() ? string() : toString( runPolicy.error() );
        if ( runPolicy.has_value() )
            _maxShutdownLeakBytes = runPolicy->_maxShutdownLeakBytes;
        if ( scenarioList.has_value() == false && _runPolicyError.empty() )
            _runPolicyError = toString( scenarioList.error() );
        _pChain = make_unique<AutomationScenarioChain>();
        _pChain->begin( AutomationScenarioChain::splitList( scenarioArgument ), failurePolicy, runPolicy.has_value() ? runPolicy->_repeatedFailureLimit : 1u );
        if ( _pChain->isActive() == false )
        {
            _pChain.reset();
            return false;
        }
        startStage( findCompletedScreenshotCount() );
        return true;
    }

    void AutomationSessionSubsystem::startStage( uint32 completedScreenshotCount )
    {
        // 앞 단계가 프로세스의 작업 폴더를 옮겼으면(파일 대화상자 같은 것) 상대 경로를 쓰는 다음 단계가 엉뚱한 폴더에 쓴다 — 알리고 처음 폴더로 되돌린다.
        if ( _pChain->getStageIndex() > 0 && _workingFolder.empty() == false )
        {
            const DiskPath currentFolder = FileUtil::getCurrentPath();
            if ( currentFolder != _workingFolder )
            {
                SW_LOG_WARNING_ID( "AutomationSessionSubsystem.WorkingFolderChangedDuring", "[Scenario] the working folder changed to '%#' during stage %# - restoring '%#'", currentFolder.str(),
                                   static_cast<uint32>( _pChain->getStageIndex() ), _workingFolder.str() );
                (void)FileUtil::setCurrentPath( _workingFolder );
            }
        }

        const bool                 bLaterStage = _pChain->getStageIndex() > 0;
        const MonotonicNanoseconds resetStart  = MonotonicClock::now();
        if ( bLaterStage )
        {
            // 앞 단계의 씬을 먼저 비운다 — 변수를 되돌리고 거는 사이에 앞 씬이 다음 단계의 설정(렌더 파이프라인)으로 그려지면 둘이 맞지 않는 조합이 생긴다
            // (2D 쿠키 빛을 3D 파이프라인이 그리면 DX11 · GL 의 흉내 슬롯이 겹친다). 빈 씬은 어느 설정으로 그려도 된다.
            (void)engine::getSubsystem<SceneSubsystem>().createEmptyActiveScene( kStageResetSceneName );
            restoreStartVariables();
            // 사람(무인 실행에서는 앞 단계)이 정한 프로세스 수명 값도 시작 값으로 — 사용자 설정, 마지막 입력 장치(글리프 · UI 입력 방식). 게임을 다시 시작하는 것만으로는 바뀌지 않아야 한다
            // (패드를 쥔 사람의 타이틀 복귀가 키보드 글리프로 바뀌지 않게).
            // 셋 다 필수 서브시스템이다(`SW_SUBSYSTEM_SLOT( …, Required, … )`) — 없으면 바인딩이 이미 멈췄으므로 널 검사로 넘기지 않는다.
            (void)engine::getSubsystem<UserSettingsSubsystem>().restoreScenarioBaseline();
            engine::getSubsystem<InputSubsystem>().setActiveGlyphStyle( InputGlyphStyle::KeyboardMouse );
            engine::getSubsystem<UISubsystem>().setInputMode( UIInputMode::Pointer );
            // 창 크기도 시작 때로 — 앞 단계가 바꾼 크기에서 편집기의 기본 배치를 세우면 도크 칸이 새 프로세스와 화소 몇 개 달라 골든이 어긋났다(씬 뷰 160x64 대 62).
            restoreStartWindowSize();
            // 게임 인스턴스와 무관한 에디터 세션(패널 · 팝업 · 배치)도 새 프로세스처럼 — 에디터가 등록한 되돌리기를 부른다. 게임과 함께 사라질 상태는 아래 재시작이 비운다.
            (void)AutomationScenarioResetRegistry::resetAll();
            // 패널 · 콘솔이 엔진 서브시스템에 써 둔 도구 상태(씬 뷰 보기 모드 · 프레임 디버거 멈춤 · 디버그 그리기 범주 · 믹서 버스 · 프로파일러 켬)는 패널을 새로 만들어도 남는다.
            // 서브시스템이 `ToolState` 칸으로 쥐므로 칸마다 시작 값으로 돌아간다.
            vector<Subsystem*> listSubsystem;
            engine::EngineScopeUtil::collectInitializedSubsystems( listSubsystem );
            for ( Subsystem* const pSubsystem : listSubsystem )
            {
                pSubsystem->resetToolState();
            }
            // 앞 단계의 사본 폴더를 거둔다 — 패널 · 문서를 새로 만든 뒤라 연 파일이 없다. 남기면 이 프로세스의 색인 · Quick Open 이 원본과 같은 이름의 사본을 집는다.
            const AutomationTestParams& endedParams = _pRunner->getScenario().getTestParams();
            vector<string>              listDiscardedFolder;
            for ( const AutomationScratchFolder& folder : endedParams._listScratchFolder )
            {
                (void)AutomationScratchWorkspace::discard( folder ); // 못 지우면 경고가 남는다 — 다음 단계의 prepare 는 자기 사본만 새로 만든다
                listDiscardedFolder.push_back( folder._scratchID );
            }
            // 거둔 사본의 셰이더로 만든 것도 버린다. 남기면 같은 자리에 뜬 다음 사본의 깨진 셰이더가 앞 단계의 성공 판으로 그려진다.
            // 사본의 셰이더는 굽지 않아 컴파일을 허락한 단계만 만든다. 나머지 단계는 캐시를 그대로 둔다(PSO 를 다시 만드는 시간을 아낀다).
            ShaderHotReloadSubsystem* const pShaderHotReload = engine::findSubsystem<ShaderHotReloadSubsystem>(); // 선택: 렌더러가 없는 실행에는 없다
            const bool                      bCompiledScratch = endedParams._bAllowsShaderCompile && listDiscardedFolder.empty() == false;
            if ( bCompiledScratch && pShaderHotReload != nullptr )
                pShaderHotReload->discardShaders( listDiscardedFolder );
            // 뷰 대상(풀 · 시간 누적 기록)은 여기서 버리지 않는다. 앞 단계의 기록도 이 단계의 로딩 프레임도 시나리오 시작 프레임에 한 번 버린다(`onFrameBegin`).
            // 단계 사이 초기화가 든 시간이다 - 다음 시나리오가 시작하기까지의 프레임(새 게임 · 첫 씬)은 그 실행의 timeline `start` 가 센다.
            SW_LOG_INFO_ID( "AutomationSessionSubsystem.StageResetTookMs", "[Scenario] stage reset took %#ms", static_cast<uint32>( ( MonotonicClock::now() - resetStart ).toMilliseconds() ) );
        }

        // 부하 시나리오는 규모마다 한 단계다 — 규모마다 프로세스를 띄우면 엔진을 켜고 끄는 시간이 측정보다 길다.
        AutomationLoadRequest loadRequest = _loadRequest;
        const bool            bLaterScale = _listLaterScale.empty() == false;
        if ( bLaterScale )
        {
            loadRequest._scale = _listLaterScale.front();
            _listLaterScale.erase( _listLaterScale.begin() );
        }
        _pRunner = make_unique<AutomationRunner>( _pLogPolicy );
        _pRunner->setReproduceInput( _reproduceInput );
        _pRunner->armHangWatchdog(); // 실제 프로세스를 구동하는 세션만 행 감시를 켠다(상한 + 유예 뒤 보고를 쓰고 종료 코드 12 로 끝낸다)
        _pRunner->startFromPath( AssetID{ _pChain->getCurrentPath() }, AutomationScenarioChain::makeStageReportPath( _reportPath, _pChain->getStageIndex(), _pChain->getStageCount() ), loadRequest );
        const optional<AutomationLoad>& load        = _pRunner->getScenario().getTestParams()._load;
        const bool                      bFirstScale = bLaterScale == false && load.has_value() && _pRunner->isActive();
        if ( bFirstScale )
        {
            _listLaterScale = load->collectRemainingScales( _loadRequest );
            _pChain->repeatCurrentStage( _listLaterScale.size() );
        }
        // 겹친 정적 등록(감시 값 · 단계 · 차단 조건 …)이 있으면 단계를 돌리지 않는다 — 뒤의 등록이 조용히 빠진 채 도는 단계는 그 등록을 본 적이 없다. 단계마다 본다(뒤에 오른 모듈의 등록도).
        const vector<string> listRejected = RegistrationListBase::collectRejectedStaticRegistrations();
        if ( listRejected.empty() == false && _pRunner->isActive() )
        {
            for ( const string& rejectedLine : listRejected )
            {
                SW_LOG_ERROR_ID( "AutomationSessionSubsystem.RejectedRegistration", "[Scenario] %#", rejectedLine.c_str() );
            }
            _pRunner->finish( AutomationRunResult::failedFormat( AutomationFailureKind::LoadError, "a static registration was rejected at startup: %#", listRejected.front() ) );
        }
        // 대기 정책을 읽지 못했으면 단계를 돌리지 않는다 — 정지 시한 · 반복 실패 한도 · 정착 조건의 문턱에 기본값이 없다.
        if ( _runPolicyError.empty() == false && _pRunner->isActive() )
            _pRunner->finish( AutomationRunResult::failed( AutomationFailureKind::LoadError, _runPolicyError, {} ) );
        _screenshotBaseline = completedScreenshotCount;
        engine::getSubsystem<ShaderCacheSubsystem>().setEditCompileAllowed( _pRunner->getScenario().getTestParams()._bAllowsShaderCompile );
        applyPresentPolicy();
        if ( _pRunner->isActive() )
        {
            // 단계의 `<Launch>` 값을 건다(첫 단계는 명령줄로 이미 같다). 실행 중에 걸어도 다 듣는다 — 렌더 파이프라인은 다시 고르고(`FrameRendererSubsystem`),
            // 씬이 세울 때 읽는 값(스트레스 씬 · 첫 씬)은 아래에서 씬을 새로 열 때 읽힌다. 실행기의 `<Launch>` 확인(`prepare`)이 걸렸는지 본다.
            GlobalVariableManager& globalVariables = engine::getSubsystem<GlobalVariableManager>();
            string                 startScene;
            // 이 단계의 `<Launch>` 는 이 단계의 명령줄이다 — 아래 재시작의 사용자 설정 적용(`GameInstance` → `reapplyAll`)이 설정에 묶인 변수를 기본값으로 덮지 않게 한다.
            vector<string> listStageGlobal;
            for ( const NamedText& variable : _pRunner->getScenario().getTestParams()._listLaunchVariable )
            {
                listStageGlobal.push_back( variable._name );
            }
            engine::getSubsystem<CommandLine>().setStageGlobalVariables( std::move( listStageGlobal ) );
            for ( const NamedText& variable : _pRunner->getScenario().getTestParams()._listLaunchVariable )
            {
                GlobalVariableInfo* const pVariable = globalVariables.findVariable( variable._name );
                if ( pVariable == nullptr )
                    continue; // 모르는 변수는 `prepare` 가 읽기 오류로 낸다
                const string valueBefore = pVariable->getValueAsString();
                if ( valueBefore != variable._value )
                    (void)pVariable->setValueFromString( variable._value );
                const bool bGivenOnCommandLine = bLaterStage == false && pVariable->getValueAsString() == valueBefore;
                if ( bGivenOnCommandLine )
                    removeStartValue( variable._name, pVariable->getDefaultValueAsString() );
                if ( variable._name == kStartSceneVariable )
                    startScene = variable._value;
            }
            // 결정적 실행 정책: 애니메이터가 시작 클립을 기다리고(첫 포즈가 디스크 지연에 달리지 않게), 에셋 도착을 프레임에 묶는다(끄면 셰이더 캐시가 빈 첫 실행의
            // 느린 프레임이 다른 그림을 낸다). 게임이 서기 전에 건다(첫 단계는 게임이 이 뒤에 서고, 다음 단계는 아래에서 다시 선다). 환경 시간 멈춤은 시나리오가 고른다.
            DeterministicRunPolicy policy = engine::getSubsystem<DeterministicRunSubsystem>().getPolicy();
            policy.setWaitForAnimationClips( true );
            policy.setFinishAssetJobsEachFrame( true );
            policy.setSkipLoadingScreenMinimum( true ); // 로딩 화면 최소 0.5 초는 사람에게 보이는 몫이다 — 시나리오 시작 시간의 15 % 였다(2026-11-17 측정)
            const AutomationScenario& scenario = _pRunner->getScenario();
            policy.setFixedFrameDelta( Duration::fromSeconds( scenario.getFixedDelta() ) ); // 시나리오 프레임 시간 — App 이 벽시계 대신 흘린다
            engine::getSubsystem<DeterministicRunSubsystem>().setPolicy( policy );
            // 둘째 단계부터는 게임을 처음부터 다시 세운다 — 새 게임 인스턴스가 기동 때처럼 첫 씬(`gv_firstScene` > 타이틀 > 시작 맵)을 열거나 벤치를 세운다.
            // 그래서 단계는 첫 단계와 같은 길로 선다(첫 씬을 선언하지 않은 단계도 체인에 든다). 재시작할 호스트가 없으면 앞 단계의 상태로 돌지 않고 멈춘다.
            if ( bLaterStage )
            {
                IHostLoop* const                           pHostLoop = engine::findSubsystem<IHostLoop>();
                string                                     leak;
                const IHostLoop::GameInstanceEndedDelegate onInstanceEnded = SW_DELEGATE_LAMBDA( IHostLoop::GameInstanceEndedDelegate, [this, &leak]()
                {
                    leak = captureStageAndDescribeLeaks();
                } );
                if ( pHostLoop == nullptr || pHostLoop->restartGame( onInstanceEnded ) == false )
                {
                    _pRunner->finish( AutomationRunResult::failed( AutomationFailureKind::Assertion,
                                                                   pHostLoop == nullptr ? "this host cannot restart the game for a later chain stage" : "the game could not be restarted for this stage", {} ) );
                    return;
                }
                if ( leak.empty() == false )
                {
                    StringBuilder<constant::buffer::kMax1024> reason;
                    reason.appendFormat( "stage '%#' left state behind - %#", _runStatus._previousStageName, leak );
                    SW_LOG_ERROR_ID( "AutomationSessionSubsystem.StageStateLeak", "[Scenario] %#", reason.view() );
                    _pRunner->finish( AutomationRunResult::failed( AutomationFailureKind::StageStateLeak, reason.view(), {} ) );
                    return;
                }
            }
            else
            {
                (void)captureStageAndDescribeLeaks(); // 첫 단계는 기준을 찍을 뿐이다
            }
            if ( startScene.empty() == false )
            {
                // `<Launch>` 의 씬은 참조 글이다(`guid:` 나 경로 — 게임 쪽 변수는 `GlobalAssetPath`). 게임이 여는 것과 같은 경로로 풀어 활성 씬과 견준다.
                const expected<AssetReferenceTarget> scene = AssetIndex::readReferenceText( startScene );
                if ( scene.has_value() )
                    _pRunner->requireStartScene( scene->_path );
                else
                    _pRunner->finish( AutomationRunResult::failedFormat( AutomationFailureKind::LoadError, "<Launch> %#=%# does not name a scene: %#", kStartSceneVariable, startScene, toString( scene.error() ) ) );
            }
        }
    }

    string AutomationSessionSubsystem::captureStageAndDescribeLeaks()
    {
        const bool                 bFirstStage = _pChain->getStageIndex() == 0;
        AutomationScenarioSnapshot current     = AutomationScenarioSnapshot::capture( bFirstStage == false && _reproduceInput._bEditor == false );
        const vector<string>       listLeak    = bFirstStage ? vector<string>{} : AutomationScenarioSnapshot::describeLeaks( _stageSnapshot, current );
        _stageSnapshot                         = std::move( current );
        StringBuilder<constant::buffer::kMax512> text;
        for ( const string& leak : listLeak )
        {
            text.append( text.view().empty() ? "" : "; " );
            text.append( leak );
        }
        return text.toString();
    }

    void AutomationSessionSubsystem::removeStartValue( string_view name, string_view value )
    {
        for ( auto& [startName, startValue] : _listStartVariable )
        {
            if ( startName == name )
                startValue = string( value );
        }
    }

    void AutomationSessionSubsystem::restoreStartWindowSize()
    {
        const MainWindowSubsystem* const pWindowHost = engine::findSubsystem<MainWindowSubsystem>();
        GenericWindow* const             pWindow     = pWindowHost != nullptr ? pWindowHost->findWindow() : nullptr; // 선택: 창 없는 하니스에는 없다
        if ( pWindow == nullptr || _startWindowWidth == 0 )
            return;
        if ( pWindow->getWidth() == _startWindowWidth && pWindow->getHeight() == _startWindowHeight )
            return;
        if ( pWindow->setDisplayMode( WindowDisplayMode::Windowed, _startWindowWidth, _startWindowHeight ) == false )
            SW_LOG_WARNING_ID( "AutomationSessionSubsystem.WindowCouldNotReturn", "[Scenario] the window could not return to its start size %#x%# for the next stage", _startWindowWidth, _startWindowHeight );
    }

    void AutomationSessionSubsystem::restoreStartVariables()
    {
        GlobalVariableManager& globalVariables = engine::getSubsystem<GlobalVariableManager>();
        for ( const auto& [name, value] : _listStartVariable )
        {
            GlobalVariableInfo* const pVariable = globalVariables.findVariable( name );
            if ( pVariable == nullptr )
                continue;
            const string current = pVariable->getValueAsString();
            if ( current == value )
                continue;
            if ( pVariable->setValueFromString( value ) )
                SW_LOG_INFO_ID( "AutomationSessionSubsystem.RestoredNextStage", "[Scenario] %# restored '%#' -> '%#' for the next stage", name.c_str(), current.c_str(), value.c_str() );
            else
                SW_LOG_WARNING_ID( "AutomationSessionSubsystem.CouldNotRestoredNext", "[Scenario] %# could not be restored to '%#' for the next stage", name.c_str(), value.c_str() );
        }
    }

    EngineFrameHooks AutomationSessionSubsystem::makeFrameHooks()
    {
        EngineFrameHooks hooks{};
        hooks._onFrameBegin     = SW_DELEGATE_METHOD( EngineFrameDelegate, &AutomationSessionSubsystem::onFrameBegin, this );
        hooks._onAfterSceneTick = SW_DELEGATE_METHOD( EngineFrameDelegate, &AutomationSessionSubsystem::onAfterSceneTick, this );
        hooks._onFrameEnd       = SW_DELEGATE_METHOD( EngineFrameExitDelegate, &AutomationSessionSubsystem::onFrameEnd, this );
        hooks._onWindowClosed   = SW_DELEGATE_METHOD( EngineFrameExitDelegate, &AutomationSessionSubsystem::onWindowClosed, this );
        return hooks;
    }

    void AutomationSessionSubsystem::onFrameBegin( const EngineFrameContext& context )
    {
        startRecordingWhenReady();
        if ( _pRunner == nullptr || context._pInput == nullptr )
            return;
        const bool bWasStarted = _pRunner->hasStarted();
        _pRunner->onFrameBegin( *context._pInput );
        // 시작 프레임에 뷰 대상(풀 · TAA · 기록 첨부 · 노출 · 깊이 기록 · 지터 순번)을 통째로 버린다. 시작 전 프레임(로딩 · 셰이더 굽기 · 앞 단계)은 실행마다 수가 달라,
        // 남기면 사진에 든 기록과 정지 프레임 수(사진 앞 정착)가 그 수를 따라 바뀌었다. 이 프레임의 패킷부터 새 프로세스처럼 기록 없이 그린다
        // (언리얼 레벨 시작 · `bCameraCut` 에서 `FSceneViewState` 를 새로 세우는 자리, 설계 D5). 게임 시간도 이 프레임부터 흐른다(`AutomationRunner::holdGameTimeUntilStart`).
        const bool bStartedThisFrame = bWasStarted == false && _pRunner->hasStarted();
        if ( bStartedThisFrame && _pEngineRenderer != nullptr )
            _pEngineRenderer->resetViewTargets();
    }

    EngineFrameExit AutomationSessionSubsystem::onFrameEnd( const EngineFrameContext& context )
    {
        updateRunStatus();
        updateRunTitle();
        if ( _heldExit.has_value() )
        {
            // 끝 결과를 남기는 프레임 — 판정 · 보고는 끝났다. 다 세면 쥔 코드를 낸다.
            if ( _heldExitFrames > 0 )
                --_heldExitFrames;
            return _heldExitFrames == 0 ? _heldExit : kEngineFrameRunning;
        }
        // 녹화는 시나리오보다 먼저 이 프레임을 적는다 — 시나리오가 이 프레임에 끝나도 마지막 프레임이 녹화에 포함된다.
        // 입력 장치는 실제 시간으로 돈다(`InputSubsystem::beginFrame`). 게임 시간을 적으면 정지 · 배율 동안의 입력 간격이 틀린다.
        if ( _recorder.isRecording() && context._pInput != nullptr )
            _recorder.update( *context._pInput, context._unscaledDeltaTime );
        // `isActive` 가 아니라 `hasEnded` — 시작 프레임에서 진 시나리오(읽기 오류 · 시작 시한)도 여기서 끝맺고 그 코드로 끝난다.
        const bool bNoRunnerToUpdate = _pRunner == nullptr || _pRunner->hasEnded() || context._pInput == nullptr;
        if ( bNoRunnerToUpdate )
            return kEngineFrameRunning;
        const uint32 completedScreenshotCount = findCompletedScreenshotCount();
        _pRunner->setCompletedScreenshotCount( completedScreenshotCount >= _screenshotBaseline ? completedScreenshotCount - _screenshotBaseline : 0u );
        // 사진을 실은 패킷은 방금 제출했고 렌더 스레드가 아직 그리는 중일 수 있다. 렌더 설정 스위치는 패킷의 사본(`RenderFrameSettings`)이라 섞이지 않지만, 패킷 밖 사본
        // (텍스처 품질 `TextureCache::refreshQualitySettings` · 진단 정책 `RenderDiagnostics`)은 다음 패킷을 지을 때 바뀌어 그리는 중인 사진의 업로드에 들 수 있다 —
        // 예전에는 렌더 스레드가 변수를 직접 읽어 Vulkan · GL 만 FSR 이 섞였다(user_options scale). 단계 앞에서 패킷을 비운다(언리얼 FlushRenderingCommands).
        // 시계를 붙잡지 않는다 — 붙잡으면 게임이 그동안 더 돌아 뒤 사진의 게임 시간이 렌더 지연에 따라 흔들린다.
        // 차례를 묻는 단계(렌더 정착 · 대기)도 비운 뒤에 본다 — 렌더 스레드가 올린 값이 늘 방금 제출한 패킷의 것이다(`AutomationRunner::needsRenderedFrame`).
        if ( _pEngineRenderer != nullptr && _pRunner->needsRenderedFrame() )
            _pEngineRenderer->flushSubmittedPackets();
        const AutomationResult result = _pRunner->onFrameEnd( *context._pInput );
        if ( result == AutomationResult::Running )
            return kEngineFrameRunning;
        const EngineFrameExit exitCode = onStageEnded( completedScreenshotCount );
        if ( exitCode.has_value() == false )
            return kEngineFrameRunning;
        finishRecording();
        return holdFinalExit( exitCode );
    }

    EngineFrameExit AutomationSessionSubsystem::holdFinalExit( EngineFrameExit exitCode )
    {
        // 보이는 실행만 남긴다 — 무인 숨김 실행(`_bUnattended`)과 창 없는 호스트(엔진 렌더러 없음)는 바로 끝낸다.
        const bool bWatched = _bUnattended == SW_FALSE && _pEngineRenderer != nullptr && gv_scenarioResultHoldFrames > 0;
        if ( bWatched == false )
            return exitCode;
        updateRunStatus(); // 끝난 프레임의 결과를 바로 싣는다
        _heldExit       = exitCode;
        _heldExitFrames = static_cast<uint32>( gv_scenarioResultHoldFrames );
        return kEngineFrameRunning;
    }

    AutomationLoadRequest AutomationSessionSubsystem::readLoadRequest( const CommandLine& commandLine )
    {
        int32 scale  = 0;
        int32 frames = 0;
        commandLine.overrideIfGiven( DevToolsArguments::kScenarioScale, scale ); // 등록의 범위가 음수를 거절한다
        commandLine.overrideIfGiven( DevToolsArguments::kScenarioLoadFrames, frames );
        AutomationLoadRequest request;
        request._scale      = static_cast<uint32>( scale );
        request._frames     = static_cast<uint32>( frames );
        request._bCheckOnly = commandLine.isFlagGiven( DevToolsArguments::kScenarioLoadCheck );
        return request;
    }

    uint32 AutomationSessionSubsystem::findCompletedScreenshotCount()
    {
        const ScreenshotRequestQueueSubsystem* const pMailbox = engine::findSubsystem<ScreenshotRequestQueueSubsystem>();
        return pMailbox != nullptr ? pMailbox->getCompletedPacketCount() : 0u;
    }

    void AutomationSessionSubsystem::updateRunTitle()
    {
        MainWindowSubsystem* const pWindowHost = engine::findSubsystem<MainWindowSubsystem>();
        const RHI* const           pRHI        = _pEngineRenderer != nullptr ? _pEngineRenderer->findRHI() : nullptr;
        const utf8* const          pBackend    = pRHI != nullptr && pRHI->hasDevice() ? RHI::getBackendTypeName( pRHI->getCommittedBackend() ) : "";
        const bool                 bRunning    = _pRunner != nullptr && _pRunner->isActive();
        const bool                 bHasWindow  = pWindowHost != nullptr && pWindowHost->findWindow() != nullptr;
        _runTitle.onFrameEnd( bHasWindow ? pWindowHost : nullptr, &engine::getSubsystem<CommandLine>(), pBackend,
                              bRunning ? &_runStatus : nullptr );
    }

    void AutomationSessionSubsystem::updateRunStatus()
    {
        if ( _pRunner == nullptr )
            return;
        const AutomationRunner& runner = *_pRunner;
        _runStatus._scenarioName       = runner.getScenario().getName();
        _runStatus._stepKind           = runner.getCurrentStepKind();
        _runStatus._stepNumber         = runner.getCurrentStepNumber();
        _runStatus._frame              = runner.getFrameIndex();
        _runStatus._result             = runner.getResult();
        _runStatus._resultLine         = runner.getRunResult().has_value() ? runner.getRunResult()->describe() : string{};
        _runStatus._stageIndex         = _pChain != nullptr ? static_cast<uint32>( _pChain->getStageIndex() ) : 0u;
        _runStatus._stageCount         = _pChain != nullptr ? static_cast<uint32>( _pChain->getStageCount() ) : 1u;
        const vector<string>& listFail = runner.getFailures();
        _runStatus._failureCount       = static_cast<uint32>( listFail.size() );
        if ( listFail.empty() )
            _runStatus._firstFailure.clear();
        else if ( _runStatus._firstFailure != listFail.front() )
            _runStatus._firstFailure = listFail.front();
        // 끝맺은 뒤에는 로그 게이트가 판정한 줄 수, 그 전에는 모은 Warning · Error 수(허용 판정 전)다.
        _runStatus._warningErrorCount = runner.hasEnded() ? static_cast<uint32>( runner.getUnhandledLogs().size() ) : runner.getCapturedWarningErrorCount();
    }

    EngineFrameExit AutomationSessionSubsystem::onStageEnded( uint32 completedScreenshotCount )
    {
        SW_ASSERT( _pRunner->getRunResult().has_value() ); // 끝난 단계만 온다(`onFrameEnd` 가 결과를 본 뒤)
        const AutomationRunResult runResult  = *_pRunner->getRunResult();
        const AutomationResult    result     = runResult.getResult();
        const size_t              stageIndex = _pChain->getStageIndex();
        const string              stageName  = _pRunner->getScenario().getName().empty() ? _pChain->getCurrentPath() : _pRunner->getScenario().getName();
        const bool                bNextStage = _pChain->onStageEnded( runResult, stageName );
        if ( _pChain->isChain() )
        {
            const string line = _pChain->describeStageEnd( stageIndex, runResult, stageName );
            // 건너뜀은 실패가 아니다 - 까닭과 등급(빌드 구성이면 Info, 환경 탓이면 Warning)은 실행기의 SKIP 줄이 이미 남겼다.
            if ( isPassedOrSkipped( result ) )
                SW_LOG_INFO_ID( "AutomationSessionSubsystem.ChainStageEnded", "[Scenario] %#", line.c_str() );
            else
                SW_LOG_ERROR_ID( "AutomationSessionSubsystem.ChainStageFailed", "[Scenario] %#", line.c_str() );
        }
        if ( bNextStage )
        {
            _runStatus._previousStageName       = stageName; // 다음 단계가 곧 서므로 끝난 단계의 결과는 "앞 단계" 줄로 남긴다
            _runStatus._previousStageResult     = result;
            _runStatus._previousStageResultLine = runResult.describe();
            startStage( completedScreenshotCount );
            return kEngineFrameRunning;
        }
        if ( _pChain->isChain() )
        {
            SW_LOG_INFO_ID( "AutomationSessionSubsystem.ChainStageFailedSkipped", "[Scenario] chain %# (%# stage(s), %# failed, %# skipped, %# not run)", getEnumName( _pChain->getFinalResult() ),
                            static_cast<uint32>( _pChain->getStageCount() ), static_cast<uint32>( _pChain->getFailedStageCount() ),
                            static_cast<uint32>( _pChain->getSkippedResultCount() ), static_cast<uint32>( _pChain->getSkippedStageCount() ) );
            // 체인 끝 표 — 진 단계마다 판정 값 한 줄(실행기의 끝 줄 · 보고와 같은 값이다).
            for ( const string& failedLine : _pChain->describeFailedStages() )
            {
                SW_LOG_INFO_ID( "AutomationSessionSubsystem.ChainFailedStage", "[Scenario] chain failed stage %#", failedLine.c_str() );
            }
        }
        return AutomationExitCodeUtil::getExitCode( _pChain->getFinalResult() );
    }

    EngineFrameExit AutomationSessionSubsystem::onWindowClosed( const EngineFrameContext& /*context*/ )
    {
        finishRecording();
        // 끝 결과를 남기던 중에 창이 닫혔다 — 쥔 체인 결과를 그대로 낸다.
        if ( _heldExit.has_value() )
            return _heldExit;
        // 이미 끝난 세션은 정하지 않는다 — 종료 코드는 끝낸 프레임(`onStageEnded`)이 체인 전체의 결과로 정했다. 여기서 러너의 결과를 돌려주면
        // 마지막 단계의 결과(통과 0)가 앞 단계의 실패(10)를 덮는다(엔진 루프는 창 닫힘 관찰자의 코드를 앞선 종료 요청보다 앞세운다).
        if ( _pRunner == nullptr || _pRunner->hasEnded() )
            return kEngineFrameRunning;
        AutomationResult result = _pRunner->onWindowClosed();
        // 창이 닫히면 루프가 끝난다 — 종료 코드는 이 단계가 아니라 체인 전체의 결과다(`CloseWindow` 는 마지막 단계에만 둔다).
        if ( _pChain != nullptr && _pRunner->getRunResult().has_value() )
        {
            if ( _pChain->onWindowClosed( *_pRunner->getRunResult(), _pRunner->getScenario().getName() ) )
            {
                SW_LOG_ERROR_ID( "AutomationSessionSubsystem.WindowClosedStageStill", "[Scenario] the window closed with %# stage(s) still to run (put <CloseWindow> in the last scenario of a chain)",
                                 static_cast<uint32>( _pChain->getSkippedStageCount() ) );
            }
            result = _pChain->getFinalResult();
        }
        return AutomationExitCodeUtil::getExitCode( result );
    }

    void AutomationSessionSubsystem::onAfterSceneTick( [[maybe_unused]] const EngineFrameContext& context )
    {
        if ( _pRunner != nullptr )
            _pRunner->forwardPendingScreenshot();
    }

    // 실행기는 스스로 엔진 범위에 선다 — 개발 도구 이미지의 등록도 호스트 라이브러리 걷기(`engine::ModuleRegistrationUtil::registerHostLibraryTypes`)가 "Engine" 이름으로 걷는다. 이 폴더를 짓지 않는 구성(배포 · 전용 서버)은 등록이 없어 호스트가 찾지 못한다(`IAutomationRuntime`).
    SW_MODULE_SUBSYSTEM( Engine, AutomationSessionSubsystem, IAutomationRuntime );

    bool AutomationSessionSubsystem::Runtime::start( Engine& engine, const CommandLine& commandLine )
    {
        string recordPath;
        string recordProbes;
        if ( commandLine.readText( DevToolsArguments::kScenarioRecord, recordPath ) )
        {
            commandLine.overrideIfGiven( DevToolsArguments::kScenarioRecordProbes, recordProbes ); // 없으면 검사점 없이 입력만 녹화한다
            (void)_owner.beginRecording( recordPath, recordProbes );                               // 거절하면 이유를 로그로 남기고 녹화 없이 돈다
        }

        string       scenarioPath;
        AbsolutePath reportPath;
        commandLine.overrideIfGiven( DevToolsArguments::kScenarioReport, reportPath ); // 없으면 보고 파일을 쓰지 않는다
        IEngineRenderer* const      pEngineRenderer = engine.getEngineRenderer();
        const ScenarioFailurePolicy failurePolicy   = commandLine.isArgumentProvided( DevToolsArguments::kScenarioKeepGoing ) ? ScenarioFailurePolicy::KeepGoing
                                                                                                                              : ScenarioFailurePolicy::StopAtFailure;
        _owner._bUnattended                         = MainWindowSubsystem::shouldRenderOffScreen( commandLine ); // 지켜보는 무인 실행은 보이고 내보낸다
        const bool bScenario                        = commandLine.readText( EngineDevArguments::kScenario, scenarioPath );
        const bool bStarted                         = bScenario && _owner.begin( scenarioPath, reportPath, failurePolicy );
        _owner._pEngineRenderer                     = pEngineRenderer;
        if ( bStarted )
            _owner.applyPresentPolicy(); // 첫 단계는 렌더 스레드를 받기 전에 시작했다 — 다음 단계는 시작할 때 다시 정한다

        // 늘 붙인다 — 녹화(`-scenario-record`)만 도는 실행도 프레임을 본다. 쉬는 세션의 프레임 훅은 아무것도 하지 않는다.
        _frameSubscription = engine.getFrameHooks().add( _owner.makeFrameHooks() );
        return true;
    }

    const AutomationRunStatus* AutomationSessionSubsystem::Runtime::findRunStatus() const
    {
        // 끝난 단계의 실행기도 남는다(마지막 단계 · 결과를 남기는 프레임) — 그동안은 끝난 상태를 준다. 녹화만 도는 실행은 시나리오가 없다.
        return _owner._pRunner != nullptr ? &_owner._runStatus : nullptr;
    }

    unique_ptr<IAutomationShutdownWatch> AutomationSessionSubsystem::Runtime::watchShutdown()
    {
        // 시나리오를 돌린 실행(체인이 있다)만 — 사람이 띄운 에디터 · 게임의 종료는 감시하지 않는다.
        if ( _owner._pChain == nullptr )
            return nullptr;
        const string     lastStage = _owner._pRunner != nullptr ? _owner._pRunner->getScenario().getName() : string( _owner._pChain->getCurrentPath() );
        optional<uint64> maxLeakedBytes{ nullopt };
        if ( engine::getSubsystem<CommandLine>().isFlagGiven( EngineDevArguments::kMemoryTracking ) )
            maxLeakedBytes = _owner._maxShutdownLeakBytes;
        return make_unique<AutomationShutdownWatch>( lastStage, maxLeakedBytes );
    }

    bool AutomationSessionSubsystem::Runtime::isBusy() const
    {
        return _owner.isBusy();
    }

    void AutomationSessionSubsystem::Runtime::detach()
    {
        _owner._runTitle.reset();
        _frameSubscription.reset();
    }

    void AutomationSessionSubsystem::Runtime::runPerBackend( string_view backends, CommandLine& commandLine, CommandletState& inoutState )
    {
        // 창 · RHI 를 세우기 전에 가로챈다 — 이 프로세스는 기다리기만 한다. 헤드리스 표시와 누수 기준선은 작업을 고른 `CommandletRegistration::selectAndRun` 이 이미 잡았다.
        const auto failLoad = [&inoutState]
        {
            inoutState._bFailed = SW_TRUE;
            inoutState._failureExitCode.emplace( AutomationExitCodeUtil::getExitStatus( AutomationResult::LoadError ) );
        };
        AutomationPerBackendParams params;
        commandLine.overrideIfGiven( EngineDevArguments::kScenario, params._scenarioPath );
        commandLine.overrideIfGiven( CommandLineArgument::LOG_FILE, params._logFilePath );
        commandLine.overrideIfGiven( DevToolsArguments::kScenarioReport, params._reportPath );
        params._executablePath          = FileUtil::getExecutablePath();
        params._listPassThroughArgument = AutomationPerBackend::filterPassThroughArguments( commandLine.getOriginalArguments() );
        commandLine.overrideIfGiven( DevToolsArguments::kScenarioBackendSplitOffset, params._splitOffset );
        commandLine.overrideIfGiven( DevToolsArguments::kScenarioBackendSlots, params._slotCount );
        params._loadRequest                    = readLoadRequest( commandLine );
        expected<AutomationBackendSplit> split = AutomationBackendSplit::None;
        string                           splitText;
        if ( commandLine.getArgument( DevToolsArguments::kScenarioBackendSplit, splitText ) )
            split = AutomationPerBackend::parseBackendSplit( splitText );
        if ( split.has_value() )
            params._split = *split;
        const expected<vector<string>> listBackend = AutomationPerBackend::parseBackendList( backends );
        if ( listBackend.has_value() )
            params._listBackend = *listBackend;
        const bool bParamsValid = params._scenarioPath.empty() == false && listBackend.has_value() && split.has_value();
        if ( bParamsValid == false )
        {
            if ( params._scenarioPath.empty() )
                SW_LOG_ERROR_ID( "AutomationSessionSubsystem.BackendsOptionInvalid", "%#", "-scenario-backends needs -scenario=<path>" );
            else if ( listBackend.has_value() == false )
                SW_LOG_ERROR_ID( "AutomationSessionSubsystem.BackendsOptionInvalid", "%#", listBackend.error() );
            else
                SW_LOG_ERROR_ID( "AutomationSessionSubsystem.BackendsOptionInvalid", "%#", split.error() );
            failLoad();
            return;
        }
        // 부모의 뿌리(기동 단계 `AutomationUserDataSubsystem` 이 이미 정했으면 같은 값) — 자식마다 그 아래 제 폴더를 건다. 자동화 폴더 밖이면 자식을 띄우지 않는다.
        expected<string> userDataRoot = AutomationUserDataRoot::resolve( AutomationUserDataRoot::isOutsideAllowed() );
        if ( userDataRoot.has_value() == false )
        {
            SW_LOG_ERROR_ID( "AutomationUserData.RootRejected", "[Automation] %#", userDataRoot.error() );
            failLoad();
            return;
        }
        // 상태 자리 변수(`-gv_editorStateDir` 등)를 그대로 넘기면 자식 모두가 한 자리를 함께 쓴다 — 사용자 데이터 뿌리와 같은 결함이라 띄우지 않는다.
        const optional<string> shared = AutomationUserDataRoot::findSharedStateArgument( params._listPassThroughArgument );
        if ( shared.has_value() )
        {
            SW_LOG_ERROR_ID( "AutomationUserData.SharedStateArgument", "[Scenario] -scenario-backends would hand '%#' to every backend child - they would share one state folder; drop it",
                             shared->c_str() );
            failLoad();
            return;
        }
        // 이미 통과한 단계는 부모가 빼야 부모 보고의 단계 목록 · 시한 · 나누기가 자식과 같다(자식이 다시 걸러도 그대로다).
        const expected<string> scenarioList = AutomationScenarioChain::applyPassedStageFile( params._scenarioPath );
        if ( scenarioList.has_value() == false )
        {
            SW_LOG_ERROR_ID( "AutomationSessionSubsystem.SkipFileUnreadable", "[Scenario] %#", scenarioList.error() );
            failLoad();
            return;
        }
        params._scenarioPath = *scenarioList;
        params._userDataRoot = std::move( *userDataRoot );
        const int32 exitCode = AutomationPerBackend::run( params );
        inoutState._bFailed  = exitCode != 0;
        inoutState._failureExitCode.emplace( exitCode );
    }
} // namespace sw
