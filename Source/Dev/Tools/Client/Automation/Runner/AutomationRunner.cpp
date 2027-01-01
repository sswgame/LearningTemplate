#include "pch.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationRunner.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Base/Constants.h"
#include "Core/Diagnostics/BusyTimeAccumulator.h"
#include "Core/Diagnostics/CrashHandler.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PathUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Process/Process.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/DateTime.h"
#include "Core/Time/MonotonicClock.h"
#include "Core/Time/WallClock.h"

#include "Dev/Tools/Automation/AutomationRunnerParams.h"
#include "Dev/Tools/Automation/Interface/AutomationStepRegistry.h"
#include "Dev/Tools/Automation/Interface/AutomationWatchRegistry.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationExitCodeUtil.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationImage.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationRunTitleTracker.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationStepArgsUtil.h"
#include "Dev/Tools/Client/Automation/Scenario/AutomationScratchWorkspace.h"
#include "Dev/Tools/Client/Automation/Scenario/AutomationStepValidation.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/DevToolsVariables.h"
#include "Dev/Tools/Profiling/FrameProfileSessionSubsystem.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/Subsystem/GameTimeScaleSubsystem.h"
#include "Engine/Base/Subsystem/QuitRequestSubsystem.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Platform/Input/IInputDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/RawInputEvent.h"
#include "Engine/Platform/Window/GenericWindow.h"
#include "Engine/Platform/Window/MainWindowSubsystem.h"
#include "Engine/Rendering/Graphics/RHI/RHI.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCacheSubsystem.h"
#include "Engine/Rendering/Graphics/View/FrameSkipSubsystem.h"
#include "Engine/Rendering/Graphics/View/ScreenshotRequestQueueSubsystem.h"
#include "Engine/System/Module/ModuleLoaderSubsystem.h"
#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"

#if defined( SW_PLATFORM_WINDOWS )
    #include "Core/Base/PlatformOSHeaders.h" // 전경 가져오기(`bringToForeground`)의 Win32 창 함수
#elif defined( SW_PLATFORM_POSIX )
// 전경 가져오기는 Windows 에만 구현이 있다.
#else
    #error "Unsupported platform"
#endif

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kAutomationRunnerField{};
        template <>
        constexpr PrivateField<&FrameSkipSubsystem::_remainingCount> kAutomationRunnerField<struct RemainingSkipCount>{};
        template <>
        constexpr PrivateField<&FrameSkipSubsystem::_bLastSimulationOnly> kAutomationRunnerField<struct LastSimulationOnly>{};

        // 0 · 음수 · NaN 이면 모든 벽시계 시한이 0 이 되어 시나리오마다 첫 프레임에 시한으로 진다 — 범위가 받는 입구(명령줄 · 콘솔)에서 거절한다.
        constexpr float32 kMinScenarioWallScale = 0.1f;
        constexpr float32 kMaxScenarioWallScale = 100.0f;
        // 걸음 수는 정수다(소수 배속은 프레임마다 걸음 수가 달라 시나리오 프레임을 셀 수 없다). 상한은 게임 배속의 상한(`GameTimeScaleSubsystem::kMaxScale`)이다.
        constexpr int32 kMinScenarioTimeScale     = 1;
        constexpr int32 kMaxScenarioTimeScale     = 16;
        constexpr int32 kDefaultScenarioTimeScale = 8;
        static_assert( static_cast<float32>( kMaxScenarioTimeScale ) <= GameTimeScaleSubsystem::kMaxScale, "the scenario time scale is set through gv_timeScale" );

        constexpr uint32 kWaitingForRefreshFrames = 64; ///< 붙잡는 단계가 대기 까닭 글(감시 값 · 진척이 든다)을 다시 짓는 간격(`isWaitingForDue`) - 대기 보고는 이만큼 묵은 값을 본다

        /// 마지막 입력 이벤트 뒤 이만큼 지나야 게임 걸음을 묶는다(`canPackGameSteps`) — 입력 맵의 선입력 · 두 번 누르기 창 · 뗀 뒤 단계가 실제 시간으로 꺼지는 여유다
        constexpr Duration kInputIdleTime = Duration::fromSeconds( 1 );

        /**
         * @brief 이 실행의 산출물 폴더(`Automation/<시나리오>/<프로세스>`)입니다 — 사진 · 녹화가 여기 쌓인다.
         * @details 실행마다 새 폴더다 - 만들기가 곧 자리 잡기(`reserveUniquePath`)다. 예전에는 시나리오 이름만이라 나란히 도는 실행(백엔드 넷)이 같은 사진을 덮어썼고,
         *          그다음엔 프로세스 id 폴더를 그대로 써 Windows 가 다시 쓴 id 의 옛 산출물 위에 이어 썼다.
         */
        AbsolutePath makeOutputFolder( string_view scenarioName )
        {
            return FileUtil::reserveUniquePath( AutomationScenario::makeOutputFolderPath().join( scenarioName ).join( to_string( Process::getCurrentProcessID() ) ), {}, FileEntryType::Folder );
        }

        /** @brief @p step 이 그린 프레임에서만 바뀌는 감시 값을 읽으면 true 입니다. */
        bool usesDrawnWatch( const AutomationStep& step )
        {
            const AutomationWatchRegistration* const pWatch = AutomationWatchRegistry::findRegistrationForStep( step );
            return pWatch != nullptr && AutomationWatchRegistration::needsDrawnFrame( pWatch->_source );
        }
    } // namespace
    SW_TEST_GLOBAL_VARIABLE_RANGE( float32, gv_scenarioWallScale, 1.0f, "시나리오 벽시계 시한의 배율 (소프트웨어 렌더러처럼 느린 기계는 키운다)", kMinScenarioWallScale,
                                   kMaxScenarioWallScale );
    /**
     * @brief `-gv_scenarioTimeScale=<N>`: 실행기가 그리지 않는 프레임(진행 구간 · 게임 상태만 읽는 조건 대기)에 거는 게임 배속입니다(1 = 걸지 않는다).
     * @details 게임 걸음의 크기는 그대로이고 한 호스트 프레임에 걸음을 N 번 돈다(`FrameTimestep`). 걸음마다 시나리오 프레임을 세고 조건을 판정해 1 배속과 같은 걸음에서 단계가 돈다.
     *          호스트 프레임마다 한 번 도는 것(런타임 UI · 오디오 · 렌더 패킷)은 걸음보다 덜 돈다 — 판정이 1 배속과 같은지는 `-gv_scenarioTimeScale=1` 실행과 견준다.
     *          기본 8 은 재지 않고 정했다: 호스트 프레임 몫의 7/8 을 덜고, 16 으로 올려 더 더는 몫은 1/16 뿐인데 UI · 오디오가 걸음보다 뒤처지는 폭은 두 배다.
     */
    SW_TEST_GLOBAL_VARIABLE_RANGE( int32, gv_scenarioTimeScale, kDefaultScenarioTimeScale, "시나리오 실행기가 그리지 않는 프레임에 거는 게임 배속 (1 = 걸지 않는다)", kMinScenarioTimeScale,
                                   kMaxScenarioTimeScale );

    AutomationStepTimeline::AutomationStepTimeline()
        : _listPendingScreenshot{}
        , _currentStepType{}
        , _clockHolderName{}
        , _exitDeadline{}
        , _expectedExitCode{ 0 }
        , _wallStart{}
        , _pCompileBusy{ nullptr }
        , _compileBusyAtStart{}
        , _wallEnd{}
        , _lastFrameEnd{}
        , _clockHoldStart{}
        , _nextStepIndex{ 0 }
        , _frameIndex{ 0 }
        , _currentStepNumber{ 0 }
        , _waitFrameCount{ 0 }
        , _screenshotRequestedCount{ 0 }
        , _screenshotCompletedCount{ 0 }
        , _bFinishWaiting{ SW_FALSE }
        , _bClockHeld{ SW_FALSE }
        , _bSimulationOnlyWait{ SW_FALSE }
        , _bDrawnProbe{ SW_FALSE }
        , _reserved{ 0 }
        , _assetStableFrameCount{ 0 }
        , _stableHoldFrame{ kNotStable }
        , _holdFrameCount{ 0 }
        , _stabilityStallClock{}
        , _stabilityPresentedFrames{ 0 }
        , _historyRestartPresentedFrames{}
        , _pHeldStepState{}
        , _pHeldStateStep{ nullptr }
        , _pRetiredStepState{}
        , _holdStart{}
        , _wallStallClock{}
        , _clockHoldFrameCount{ 0 }
        , _seenFrameCount{ 0 }
        , _waitReported{}
        , _noDrawStartValue{}
        , _drawnProbeValue{}
        , _drawnProbeHeldFrames{ 0 }
        , _packedAdvanceFrames{ 0 }
        , _advanceDrawnFramesLeft{ 0 }
        , _heldStepTimeoutFrames{}
        , _plannedStepCount{ 1 }
        , _packedStepCount{ 0 }
    {
    }

    void AutomationStepTimeline::requestScreenshot( PacketScreenshotRequest request )
    {
        _listPendingScreenshot.push_back( std::move( request ) );
        ++_screenshotRequestedCount;
    }

    optional<PacketScreenshotRequest> AutomationStepTimeline::takePendingScreenshot()
    {
        if ( _listPendingScreenshot.empty() )
            return nullopt;
        optional<PacketScreenshotRequest> request = std::move( _listPendingScreenshot.front() );
        _listPendingScreenshot.erase( _listPendingScreenshot.begin() );
        return request;
    }

    AutomationRunner::AutomationRunner( shared_ptr<AutomationLogPolicy> pLogPolicy )
        : _scenario{}
        , _inputScript{}
        , _startPause{}
        , _renderStablePause{}
        , _assetWaitPause{}
        , _drawnSamplePause{}
        , _virtualInput{}
        , _evaluator{ std::move( pLogPolicy ) }
        , _run{}
        , _reportPath{}
        , _wallProfile{}
        , _outputFolder{}
        , _startedAt{}
        , _reproduceInput{}
        , _hangPayload{}
        , _hangWatchdog{}
        , _pInputSubsystem{ nullptr }
        , _startedUnixMs{ 0 }
        , _wallLimit{ AutomationTimeLimits::kDefaultWallTimeout }
        , _startScenePath{}
        , _startSceneLoad{}
        , _runResult{}
        , _bStarted{ SW_FALSE }
        , _bEnded{ SW_FALSE }
        , _bHangWatchArmed{ SW_FALSE }
        , _bInputHoldsControl{ SW_FALSE }
        , _bLoadCheckStarted{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    // 로그 리스너 해제는 `_evaluator` 가 가진 `AutomationLogCapture` 의 소멸자가 맡는다.
    AutomationRunner::~AutomationRunner()
    {
        (void)restoreFilesNow(); // 끝맺지 못하고 사라지는 실행(행 감시 · 강제 종료 길)도 맡긴 파일을 되돌린다 — 못 쓴 파일은 쓰기가 오류로 남겼다
        releaseWriteFilter();
        endPlannedSteps();                                 // 건 배속을 남기지 않는다(걸지 않았으면 엔진 서비스를 건드리지 않는다)
        if ( _bStarted == SW_TRUE && _bEnded == SW_FALSE ) // 끝맺은 실행은 `endRun` 이 이미 뗐다
            engine::EngineScopeUtil::getSubsystem<GameTimeScaleSubsystem>().unregisterStepHandler();
    }

    void AutomationRunner::holdGameTimeUntilStart()
    {
        if ( _startPause.isActive() == false )
            _startPause = engine::EngineScopeUtil::getSubsystem<GameTimeScaleSubsystem>().addPauseRequest( GamePauseReason::Host );
    }

    void AutomationRunner::holdGameTimeUntilRenderStable()
    {
        if ( _renderStablePause.isActive() == false )
            _renderStablePause = engine::EngineScopeUtil::getSubsystem<GameTimeScaleSubsystem>().addPauseRequest( GamePauseReason::Host );
    }

    void AutomationRunner::holdGameTimeUntilAssetsReady()
    {
        if ( _assetWaitPause.isActive() == false )
            _assetWaitPause = engine::EngineScopeUtil::getSubsystem<GameTimeScaleSubsystem>().addPauseRequest( GamePauseReason::Host );
    }

    void AutomationRunner::holdGameTimeForDrawnSample()
    {
        if ( isLoadMeasured() == false )
            _drawnSamplePause = engine::EngineScopeUtil::getSubsystem<GameTimeScaleSubsystem>().addPauseRequest( GamePauseReason::Host );
    }

    void AutomationRunner::finishAppearDither() const
    {
        GameObjectManager* const pManager = findActiveObjectManager();
        if ( pManager != nullptr )
            pManager->getPrimitiveRegistry().finishTimedAssetWaits();
    }

    void AutomationRunner::forwardPendingScreenshot()
    {
        ScreenshotRequestQueueSubsystem* const pMailbox = engine::EngineScopeUtil::findSubsystem<ScreenshotRequestQueueSubsystem>();
        if ( pMailbox == nullptr || pMailbox->isPacketSlotFree() == false )
            return;
        optional<PacketScreenshotRequest> request = _run.takePendingScreenshot();
        if ( request.has_value() == false )
            return;
        (void)pMailbox->requestForNextPacket( std::move( *request ) ); // 칸이 비어 있음을 방금 봤다 — 같은 게임 스레드만 채우고 꺼낸다
        // 이번 프레임의 씬 틱은 멈춘 채 돌아 실은 패킷이 정착한 장면 그대로다. 다음 프레임부터 게임 시간이 흐른다.
        if ( _run.hasQueuedScreenshot() == false )
            _renderStablePause.reset();
    }

    void AutomationRunner::ensureWriteFilter()
    {
        if ( _writeFilterRegistration.isActive() )
            return;
        _writeFilterRegistration = AutomationScratchWorkspace::registerWriteFilter();
    }

    void AutomationRunner::releaseWriteFilter()
    {
        _writeFilterRegistration.reset();
    }

    void AutomationRunner::startFromPath( const AssetID& assetID, const AbsolutePath& reportPath, const AutomationLoadRequest& loadRequest )
    {
        const string_view scenarioPath = assetID.view();
        markWallStart();
        _reportPath                 = reportPath;
        _loadRequest                = loadRequest;
        const expected<void> loaded = _scenario.loadFromPath( assetID, loadRequest );
        if ( loaded.has_value() == false )
        {
            const string error = StringUtil::toString( loaded.error() );
            SW_LOG_ERROR_ID( "Automation.CouldNotLoad", "[Scenario] could not load '%#': %#", scenarioPath, error );
            finish( AutomationRunResult::failed( AutomationFailureType::LoadError, error, {} ) );
            return;
        }
        _outputFolder = makeOutputFolder( _scenario.getName() );
        _wallLimit    = computeWallLimit( _scenario );
        if ( skipIfThisBuildCannotRun() || prepareScratchFolders() == false )
            return; // 건너뜀 · 사본 실패로 이미 끝났다
        SW_LOG_INFO_ID( "Automation.LoadedStepFixedDelta", "[Scenario] %# loaded from %# (%# step(s), fixed delta %#)", _scenario.getName().c_str(), scenarioPath,
                        static_cast<uint32>( _scenario.getSteps().size() ), _scenario.getFixedDelta() );
        if ( _scenario.getInputMode() == VirtualInputMode::Mixed )
            SW_LOG_WARNING_ID( "Automation.UsesMixedInputDo", "[Scenario] %# uses mixed input - do not touch the keyboard or mouse while it runs", _scenario.getName().c_str() );
        _evaluator.startLogCapture(); // 시작을 기다리는 동안(시작 씬 로드)의 줄도 이 시나리오의 것이다 — 위의 실행기 자신의 안내는 빼고
        startHangWatchdog();
    }

    void AutomationRunner::requireStartScene( string_view scenePath )
    {
        _startScenePath = string( scenePath );
    }

    bool AutomationRunner::holdForStartScene()
    {
        if ( _startScenePath.empty() )
            return false;
        SceneSubsystem& sceneManager = engine::EngineScopeUtil::getSubsystem<SceneSubsystem>();
        if ( _startSceneLoad.isValid() == false )
        {
            const Scene* pActive = sceneManager.getActiveScene();
            if ( pActive == nullptr )
                return true; // 게임이 기동하며 연 씬이 아직 서는 중이다 — 선 뒤에 그 씬인지 본다
            // 색인이 푼 경로(`guid:` 로 적은 `<Launch>`)와 씬이 든 경로는 철자(대소문자 · 구분자)가 다를 수 있다.
            if ( PathUtil::isSameAssetID( pActive->getSourcePath(), _startScenePath ) )
            {
                _startScenePath.clear();
                return false;
            }
            _startSceneLoad = sceneManager.loadSceneAsync( _startScenePath, SceneLoadType::Travel );
            if ( _startSceneLoad.isValid() == false )
            {
                finish( AutomationRunResult::failedFormat( AutomationFailureType::LoadError, "the start scene '%#' could not be requested", _startScenePath ) );
                return true;
            }
            SW_LOG_INFO_ID( "Automation.OpeningStartScene", "[Scenario] %#: opening the start scene %#", _scenario.getName().c_str(), _startScenePath.c_str() );
            return true;
        }
        const SceneLoadProgress progress = sceneManager.readLoadProgress( _startSceneLoad );
        if ( progress == SceneLoadProgress::Loading )
            return true;
        if ( progress == SceneLoadProgress::Failed )
        {
            finish( AutomationRunResult::failedFormat( AutomationFailureType::LoadError, "the start scene '%#' failed to load (see the log)", _startScenePath ) );
            return true;
        }
        if ( progress == SceneLoadProgress::Loaded )
            return true; // 전환이 끝나기를 기다린다
        _startScenePath.clear();
        return false;
    }

    bool AutomationRunner::prepareScratchFolders()
    {
        // 사본 id 는 시나리오가 적은 그대로다 — 작업 도메인이 이 프로세스의 실행 뿌리 아래라(`AssetPaths::getScratchFolderPath`) 나란히 도는 App 과 겹치지 않는다.
        _scenario.setOutputFolder( _outputFolder.str() ); // `{out}` — 산출물 폴더도 프로세스마다다(두 시작 길 모두 여기를 지난다)
        for ( const AutomationScratchFolder& folder : _scenario.getTestParams()._listScratchFolder )
        {
            const expected<void> prepared = AutomationScratchWorkspace::prepare( folder );
            if ( prepared.has_value() == false )
            {
                const string error = StringUtil::toString( prepared.error() );
                SW_LOG_ERROR_ID( "Automation.ScratchFolderCouldNot", "[Scenario] %#: scratch folder %# could not be prepared: %#", _scenario.getName().c_str(), folder._scratchID.c_str(), error );
                finish( AutomationRunResult::failed( AutomationFailureType::LoadError, error, {} ) );
                return false;
            }
            SW_LOG_INFO_ID( "Automation.CopiedFreshRun", "[Scenario] %#: %# copied to %# (fresh for this run)", _scenario.getName().c_str(), folder._sourceID.c_str(), folder._scratchID.c_str() );
        }
        ensureWriteFilter(); // 사본을 만든 뒤부터 `scratch/` 밖의 에셋 원본 쓰기를 오류로 만든다
        return true;
    }

    bool AutomationRunner::skipIfThisBuildCannotRun()
    {
        // 키트 · 에디터 확장에 기대는 시나리오는 그 모듈이 없는 빌드(그 키트를 쓰지 않는 활성 게임)에서 건너뛴다 — 단계 검사가 "없는 감시 값" 으로 읽기 오류를 내기 전에 본다.
        const ModuleLoaderSubsystem* const pModuleLoader = engine::EngineScopeUtil::findSubsystem<ModuleLoaderSubsystem>(); // 선택: 호스트 없는 하니스(단위 테스트)에는 없다 — 그때는 모듈 선언을 건너뜀으로 본다
        for ( const string& moduleName : _scenario.getTestParams()._listRequiredModule )
        {
            if ( pModuleLoader != nullptr && pModuleLoader->isModuleActive( moduleName ) )
                continue;
            StringBuilder<constant::buffer::kMax256> reason;
            reason.appendFormat( "needsModule: %# is not loaded in this build", moduleName );
            finish( AutomationRunResult::skipped( reason.view(), true ) );
            return true;
        }
        return false;
    }

    void AutomationRunner::restoreFileAtEnd( const AbsolutePath& absolutePath, string originalText )
    {
        for ( const pair<AbsolutePath, string>& entry : _listFileRestore )
        {
            if ( entry.first.isSamePath( absolutePath ) )
                return; // 처음 맡긴 글이 원본이다 — 두 번째 덮어쓰기 전의 글은 이미 바뀐 글이다
        }
        _listFileRestore.emplace_back( absolutePath, std::move( originalText ) );
    }

    bool AutomationRunner::restoreFilesNow()
    {
        bool bAllWritten = true;
        for ( auto it = _listFileRestore.rbegin(); it != _listFileRestore.rend(); ++it )
        {
            if ( FileUtil::writeFile( it->first, it->second ).has_value() == false )
            {
                SW_LOG_ERROR_ID( "Automation.RestoreFileFailed", "[Scenario] could not restore %# - restore it by hand (git checkout or rebuild)", it->first.c_str() );
                bAllWritten = false;
            }
        }
        _listFileRestore.clear();
        return bAllWritten;
    }

    GameObjectManager* AutomationRunner::findActiveObjectManager() const
    {
        return engine::ActiveSceneUtil::findActiveObjectManager();
    }

    bool AutomationRunner::bringToForeground()
    {
#if defined( SW_PLATFORM_WINDOWS )
        GenericWindow* const pWindow = MainWindowSubsystem::findMainWindow();
        const HWND           hwnd    = pWindow != nullptr ? static_cast<HWND>( pWindow->tryGetWin32Handle() ) : nullptr;
        if ( hwnd == nullptr )
            return false;
        // 최소화된 창도 전경(활성)일 수 있다 — 그때는 클라이언트가 없어 커서를 가둘 수 없으므로 먼저 복원한다.
        if ( IsIconic( hwnd ) != FALSE )
            ShowWindow( hwnd, SW_RESTORE );
        if ( GetForegroundWindow() == hwnd )
            return true;
        // 전경 스레드의 입력 큐에 잠깐 붙어 `SetForegroundWindow` 의 전경 잠금을 넘는다(키 입력을 흉내 내지 않는다).
        // 다른 프로세스가 전경이면 `SetForegroundWindow` 만으로는 거절되고 작업 표시줄만 깜박인다(다른 작업자의 App 창이 떠 있는 기계).
        const HWND  foreground       = GetForegroundWindow();
        const DWORD foregroundThread = foreground != nullptr ? GetWindowThreadProcessId( foreground, nullptr ) : 0;
        const DWORD thisThread       = GetCurrentThreadId();
        const bool  bAttach          = foregroundThread != 0 && foregroundThread != thisThread && AttachThreadInput( thisThread, foregroundThread, TRUE ) != FALSE;
        BringWindowToTop( hwnd );
        SetForegroundWindow( hwnd );
        if ( bAttach )
            AttachThreadInput( thisThread, foregroundThread, FALSE );
        return GetForegroundWindow() == hwnd;
#elif defined( SW_PLATFORM_POSIX )
        return false;
#else
    #error "Unsupported platform"
#endif
    }

    void AutomationRunner::onFrameBegin( InputSubsystem& input )
    {
        if ( isActive() == false )
            return;
        finishIfWallClockExceeded();
        if ( isActive() == false )
            return; // 벽시계 상한을 넘었다 — 이 프레임의 `onFrameEnd` 가 끝맺는다
        if ( _bStarted == SW_FALSE )
        {
            holdGameTimeUntilStart(); // 기다리는 프레임 수(로드 · 백엔드 · 앞 단계)가 게임 상태를 바꾸지 않게 시작까지 게임 시간을 멈춘다
            // 씬 플레이 중이란 활성 씬이 플레이를 시작했고 시작 차단 조건이 모두 풀렸다는 뜻이다(UI 의 로딩 화면은 게임 시간을 멈추므로, 그동안 넣은 입력은 폰에 닿지 않는다).
            // `Immediately` 는 씬이 플레이 중일 필요만 없앤다 — 차단 조건(로딩 화면 · 감시 울타리)은 어느 시작 조건이든 풀려야 시작한다.
            const GameObjectManager* pManager    = findActiveObjectManager();
            const bool               bBlocked    = AutomationBlocker::findWaiting( AutomationBlockScope::Start ).isWaiting();
            const bool               bSceneReady = _scenario.getStartCondition() == AutomationStartCondition::Immediately || ( pManager != nullptr && pManager->hasBegunPlay() );
            const bool               bReady      = bSceneReady && bBlocked == false;
            // 배타 시나리오는 시작 조건을 기다리는 프레임에도 사람의 장치를 버린다. 기다리는 동안 게임이 실제 마우스 위치를 읽으면(건설 커서 등)
            // 그 값이 게임 상태에 남아 같은 시나리오가 실행마다 다른 결과를 낸다. 시작할 때 다시 붙여 가상 입력 프레임을 0 부터 센다.
            const bool bBlockWhileWaiting = _scenario.getInputMode() == VirtualInputMode::Exclusive && _virtualInput.isActive() == false;
            if ( bBlockWhileWaiting )
            {
                _virtualInput = input.attachVirtualInput( _inputScript, VirtualInputMode::Exclusive );
                input.setOSDeviceInputBlocked( true );
            }
            // 전경이 필요한 시나리오는 첫 프레임부터 창을 전경으로 가져오고, 얻을 때까지 시작하지 않는다 — 게임이 시작하며 켜는 상태(1인칭 커서 잠금)가
            // 전경에서 켜지게. 시작 뒤의 단계로는 늦다(게임의 첫 틱이 먼저 돈다). 시작 시한까지 얻지 못하면 이 세션에서 볼 수 없는 시나리오라 건너뛴다.
            const bool bForegroundMissing = _scenario.getTestParams()._bRequiresForeground && bringToForeground() == false;
            // 앞 시나리오(체인)가 남긴 백그라운드 작업이 끝나야 시작한다 — 그 결과 줄이 이 시나리오 창에 떨어지지 않게. 시작 시한은 세지 않는다(벽시계 시한이 본다).
            if ( holdClockForBlockers( input ) )
                return;
            // 시작 씬이 서기 전에는 시작 조건(씬 플레이)을 보지 않는다 — 앞 단계의 씬이 플레이 중이어도 그 씬으로 시작하지 않게.
            if ( holdForStartScene() )
            {
                if ( isActive() && ++_run._waitFrameCount > _scenario.getStartTimeoutFrames() )
                    finish( AutomationRunResult::failed( AutomationFailureType::WaitTimeout, "the start scene did not become active within startTimeoutFrames", {} ) );
                return;
            }
            if ( bReady == false || bForegroundMissing )
            {
                if ( ++_run._waitFrameCount <= _scenario.getStartTimeoutFrames() )
                    return;
                if ( bReady )
                    finish( AutomationRunResult::skipped( "the window could not become the foreground window in this session", false ) );
                else if ( bBlocked )
                    finish( AutomationRunResult::failed( AutomationFailureType::WaitTimeout, "a start blocker (loading screen, content watch fence) never cleared within startTimeoutFrames", {} ) );
                else
                    finish( AutomationRunResult::failed( AutomationFailureType::WaitTimeout, "the start condition never became true", {} ) );
                return;
            }
            _pInputSubsystem                      = &input;
            const expected<void, string> prepared = prepare();
            if ( prepared.has_value() == false )
            {
                finish( AutomationRunResult::failed( AutomationFailureType::LoadError, prepared.error(), {} ) );
                return;
            }
            _bStarted = SW_TRUE;
            _startPause.reset(); // 시작 프레임부터 게임 시간이 흐른다
            // 배속 프레임의 걸음마다 시나리오 프레임을 세고 붙잡은 조건을 본다(`planNextFrameSteps` 가 건 프레임만).
            engine::EngineScopeUtil::getSubsystem<GameTimeScaleSubsystem>().registerStepHandler( SW_DELEGATE_METHOD( GameStepHandlerDelegate, &AutomationRunner::onGameStepEnded, this ) );
            // 상한을 다시 구한다 — 에디터 단계(CaptureEditorUI …)는 에디터 모듈이 실리며 등록돼, 시나리오를 읽던 때의 계산에는 그 단계 예산이 빠져 150 초로 남았다.
            // 행 감시도 같은 상한을 본다 — 바꿨으면 새 상한으로 다시 건다(옛 상한의 감시가 실행기보다 먼저 프로세스를 끝냈다).
            const Duration limitAtStart = computeWallLimit( _scenario );
            if ( limitAtStart != _wallLimit )
            {
                _wallLimit = limitAtStart;
                if ( _hangWatchdog.isRunning() )
                {
                    (void)_hangWatchdog.stop(); // 행 처리가 이미 시작됐으면 stop 이 그것을 기다린다(프로세스가 끝난다)
                    startHangWatchdog();
                }
            }
            _virtualInput.reset(); // 기다리는 동안의 붙임을 풀고 다시 붙여 가상 입력 프레임을 0 부터 센다
            _virtualInput = input.attachVirtualInput( _inputScript, _scenario.getInputMode() );
            // 배타 시나리오는 무인 실행이다. 사람이 같은 PC 에서 마우스를 움직여도 에디터 UI 까지 결과가 바뀌지 않게 장치 이벤트를 창 메시지 단계에서 버린다.
            input.setOSDeviceInputBlocked( _scenario.getInputMode() == VirtualInputMode::Exclusive );
            GenericWindow* const pWindow = MainWindowSubsystem::findMainWindow();
            if ( pWindow != nullptr )
                (void)pWindow->requestInputFocus(); // 청하지 않는 창 시스템(Windows · Wayland · 웹)은 OS 가 초점을 맡는다
            SW_LOG_INFO_ID( "Automation.StartedAfterFrame", "[Scenario] %# started after %# frame(s)", _scenario.getName().c_str(), _run._waitFrameCount );
            updateCrashContext( "started" );
        }
        else if ( holdClockForBlockers( input ) || holdClockForScreenshot( input ) )
        {
            return; // 이 프레임은 단계를 돌리지 않는다(`onFrameEnd` 도 `_run._bClockHeld` 를 본다)
        }
        _evaluator.setFrameIndex( _run._frameIndex );
        if ( _run._holdFrameCount == 0 )
        {
            const uint32 advanceFrames = _scenario.findAdvanceSimulationFramesStartingAt( _run._frameIndex );
            if ( advanceFrames > 0 )
                advanceSimulation( advanceFrames );
            const uint32 renderedFrames = _scenario.getTestParams()._load.has_value() ? _scenario.findRenderedAdvanceFramesStartingAt( _run._frameIndex ) : 0u;
            if ( renderedFrames > 0 )
                advanceRenderedSimulation( renderedFrames );
            if ( _run.takeSkippedAdvanceFrame() && isActive() )
                skipDrawingThisFrame();
        }
        // 액션 계층 단계(레지스트리의 `_bBeforeInput`)는 그 프레임의 입력 재생과 게임 틱 전에 넣는다.
        const vector<AutomationStep>& listStep = _scenario.getSteps();
        for ( size_t stepIndex = _run._nextStepIndex; stepIndex < listStep.size() && listStep[stepIndex]._frameIndex == _run._frameIndex; ++stepIndex )
        {
            const AutomationStepRegistration* pRegistration    = AutomationStepRegistry::find( listStep[stepIndex]._type );
            const bool                        bRunsBeforeInput = pRegistration != nullptr && pRegistration->_bBeforeInput && pRegistration->_pRun != nullptr;
            if ( bRunsBeforeInput && pRegistration->_pRun( *this, listStep[stepIndex] ) == false )
                finish( AutomationRunResult::failed( AutomationFailureType::LoadError, "the step could not run", listStep[stepIndex].describe() ) );
        }
    }

    bool AutomationRunner::needsRenderedFrame() const
    {
        if ( hasPendingScreenshot() )
            return true;
        if ( _bStarted == SW_FALSE || isActive() == false )
            return false;
        // 그리지 않고 기다리는 `WaitUntil` 은 게임 상태만 읽고, 놓인 뒤 렌더 값을 읽는 단계가 없다(`canWaitWithoutDrawing`) — 비울 패킷이 없다.
        if ( _run._holdFrameCount > 0 && _run._bSimulationOnlyWait )
            return false;
        // 차례를 묻는 단계(`_pStepReadiness`)는 렌더 스레드가 올린 값(정착 조건 · 남은 PSO · 감시 값)으로 정한다 — 방금 제출한 패킷까지 그린 값을 읽어야 놓는 프레임이 실행마다 같다.
        const vector<AutomationStep>& listStep = _scenario.getSteps();
        for ( size_t stepIndex = _run._nextStepIndex; stepIndex < listStep.size() && listStep[stepIndex]._frameIndex <= _run._frameIndex; ++stepIndex )
        {
            const AutomationStepRegistration* pRegistration = AutomationStepRegistry::find( listStep[stepIndex]._type );
            const bool                        bAsksTurn     = pRegistration != nullptr && pRegistration->_pStepReadiness != nullptr;
            if ( bAsksTurn || usesDrawnWatch( listStep[stepIndex] ) )
                return true;
        }
        return false;
    }

    AutomationResult AutomationRunner::onFrameEnd( InputSubsystem& input )
    {
        // 이 프레임에 건 배속을 먼저 되돌린다 — 아래 단계(`Time.ScaleSetting` 판정 · 시나리오의 `gv_timeScale` 쓰기)는 1 배속의 값을 본다.
        endPlannedSteps();
        // 붙잡힌 프레임도 센다 — 시계를 붙잡는 동안에도 크래시 자리와 벽시계 감시가 갱신돼야 한다.
        ++_run._seenFrameCount;
        _frameStats.onFrameEnd( engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>() ); // 벤치마크 구간이면 이 프레임의 벽시계 시간을 쌓는다. 프로파일러는 루프가 이 프레임을 접은 뒤다(`Engine::Frame::runEnd`)
        const size_t stepIndexBefore = _run._nextStepIndex;
        finishIfWallClockExceeded();
        const bool bRefreshCrashContext = _bStarted == SW_TRUE && isActive() && _run._seenFrameCount % AutomationRunTitleInput::kTitleRefreshFrames == 0;
        if ( bRefreshCrashContext )
            updateCrashContext();
        const bool bRunsSteps = isActive() && _bStarted == SW_TRUE && _run._bClockHeld == SW_FALSE; // 시계 잡기 조건이 붙잡은 프레임은 단계를 돌리지 않는다
        if ( bRunsSteps )
        {
            _drawnSamplePause.reset(); // 미룬 프레임이 멈춘 채 돌았다 — 게임 시간은 다음 프레임부터 흐른다
            _evaluator.sampleWatches( *this );
            const vector<AutomationStep>& listStep = _scenario.getSteps();
            // `<=` 이므로 스크린샷을 기다리느라 밀린 단계는 다음 프레임에 이어서 돈다.
            bool bStepsLeftForNextFrame = false;
            bool bChangedThisFrame      = false; // 상태를 바꿀 수 있는 단계가 이 프레임 끝에 돌았다 — 지금까지 그린 표본은 모두 바뀌기 전 것이다
            while ( true )
            {
                const bool bNextStepDue = _run._nextStepIndex < listStep.size() && listStep[_run._nextStepIndex]._frameIndex <= _run._frameIndex && isActive();
                if ( bNextStepDue == false )
                    break;
                const AutomationStep&             step          = listStep[_run._nextStepIndex];
                const AutomationStepRegistration* pRegistration = AutomationStepRegistry::find( step._type );
                // 렌더 감시 값은 앞 단계가 바꾼 상태를 그린 뒤에 읽는다. 그 단계부터는 다음 프레임에 돈다(뒤에 돌 단계가 남은 사진과 같은 길이다).
                if ( bChangedThisFrame && usesDrawnWatch( step ) )
                {
                    bStepsLeftForNextFrame = true;
                    holdGameTimeForDrawnSample();
                    break;
                }
                const AutomationStepReadiness hold = pRegistration != nullptr && pRegistration->_pStepReadiness != nullptr ? pRegistration->_pStepReadiness( *this, step, input )
                                                                                                                           : AutomationStepReadiness::Run;
                _run._pRetiredStepState.reset(); // 놓이거나 포기한 단계의 상태는 대기 함수가 돌아온 지금 지운다
                if ( hold == AutomationStepReadiness::Wait )
                {
                    // 붙잡은 단계가 지금 자리다 — 시한 초과 줄 · 크래시 문맥이 앞서 돈 단계가 아니라 기다리는 단계를 가리키게 한다.
                    _run._currentStepType   = step._type;
                    _run._currentStepNumber = step._orderInFile;
                    break;
                }
                ++_run._nextStepIndex;
                _wallProfile.closeWait( step._type, step._orderInFile, _run._frameIndex ); // 앞서 쌓인 고정 대기 · 조건 대기를 이 단계 앞의 대기로 닫는다
                if ( hold == AutomationStepReadiness::Skip )
                    continue;
                // 등록이 없으면 검사 뒤에 그 단계를 등록한 모듈이 내려갔다(핫 리로드). 실행 함수가 없는 단계(입력)는 준비에서 이미 끝났다.
                const bool   bRunsNow        = pRegistration != nullptr && pRegistration->_bBeforeInput == false && pRegistration->_pRun != nullptr;
                const uint32 requestedBefore = _run._screenshotRequestedCount;
                // 단계 전환 한 줄: 실행 함수가 있는 단계만 남긴다(입력 단계는 가상 입력으로 한꺼번에 넘어가 프레임마다 수십 줄이 되므로 뺀다).
                const bool bHasRunFunction = pRegistration != nullptr && pRegistration->_pRun != nullptr;
                if ( bHasRunFunction )
                {
                    _run._currentStepType   = step._type;
                    _run._currentStepNumber = step._orderInFile;
                    const string stepLine   = AutomationRunTitleInput::makeStepLogLine( _scenario.getName(), _run._currentStepNumber, _run._currentStepType, _run._frameIndex );
                    SW_LOG_INFO_ID( "Automation.Step", "%#", stepLine.c_str() );
                    engine::EngineScopeUtil::getSubsystem<CrashHandler>().addBreadcrumb( stepLine ); // 크래시 보고에 최근 단계 전환이 남는다
                    updateCrashContext();
                }
                const bool bStepFailed = pRegistration == nullptr || ( bRunsNow && pRegistration->_pRun( *this, step ) == false );
                if ( bStepFailed )
                    finish( AutomationRunResult::failed( AutomationFailureType::LoadError, "the step could not run", step.describe() ) );
                bChangedThisFrame = bChangedThisFrame || ( bRunsNow && pRegistration->_bReadOnly == false );
                // 사진은 다음 렌더 패킷이 찍는다 — 같은 프레임에 뒤 단계가 돌면 그 변화가 사진에 들어간다. 사진을 요청한 프레임은 여기서 닫고 뒤 단계는 다음 프레임에 돈다.
                if ( _run._screenshotRequestedCount != requestedBefore )
                {
                    bStepsLeftForNextFrame = _run._nextStepIndex < listStep.size() && listStep[_run._nextStepIndex]._frameIndex <= _run._frameIndex;
                    break;
                }
            }
            const bool bExitDeadlineExceeded = isActive() && _run._exitDeadline.has_value() && *_run._exitDeadline < MonotonicClock::now();
            if ( bExitDeadlineExceeded )
                finish( AutomationRunResult::failed( AutomationFailureType::Assertion, "the window was asked to close but the loop kept running past ExpectExitWithin", {} ) );
            // 단계 시점(`_frameIndex`)은 붙잡은 프레임(`WaitUntil` · 입력 대상 자리 잡기 · 씬 로드 …)에 서 있다(뒤 단계가 그만큼 밀린다). 프레임 시한도 이 축으로 본다 —
            // 붙잡기마다 제 시한(`waitUntilReady` 의 `timeoutFrames`)이 있어 늦게 선 조건은 그 단계의 이름으로 지고, 바깥 시한은 시나리오에 적은 프레임(고정 대기 · 단계)만의 예산이다.
            // 예전에는 붙잡힌 프레임까지 세어, 대기 시한의 합보다 작게 잡은 바깥 시한(45 편)이 늦게 선 조건을 "timeoutFrames reached" 로만 지게 했다.
            // 언리얼 latent 명령 · 유니티 WaitUntil 도 대기마다 제 시한이고, 전체를 묶는 것은 벽시계(언리얼 Functional Test 의 TimeLimit, 여기서는 `wallTimeout`)다.
            // 시나리오 끝(`<Pass/>`)이 뒤의 일(캡처 파일 쓰기)을 기다리는 프레임은 세지 않는다 - 단계는 이미 다 돌았고 그 대기는 따로 묶인다.
            const bool bScenarioClockRuns = isActive() && _run._bFinishWaiting == false && _run._holdFrameCount == 0;
            // 사진 뒤나 그린 표본을 읽을 자리에 이 프레임의 단계가 남았으면 시나리오 프레임은 그대로이고 뒤 입력을 민다. 프레임을 세면 다음 프레임의 입력(누르기 · 떼기)이
            // 남은 단계보다 먼저 들어간다(사진 셋 뒤의 `gv_timeScale 1` 보다 `<Release>` 가 먼저 나가 캐릭터가 움직이지 않았다).
            if ( bScenarioClockRuns && bStepsLeftForNextFrame )
            {
                _inputScript.delayEventsFrom( input.getVirtualFrameIndex( _inputScript ), 1 );
            }
            else if ( bScenarioClockRuns )
            {
                ++_run._frameIndex;
                // 진행 구간의 프레임 하나가 지났다. 배속 프레임의 앞 걸음은 걸음 처리기가 이미 셌다(`AutomationStepTimeline::recordGameStep`).
                if ( _run._packedAdvanceFrames > 0 )
                    --_run._packedAdvanceFrames;
            }
            finishIfFrameTimeoutReached();
            // 부하 시나리오의 끝 — 측정 창이 닫혔고(보고를 냈다) 단계가 다 돌았다. 어느 쪽이 먼저 끝나도 된다(창이 먼저면 남은 대기는 제 시한이 묶는다).
            // 창이 닫히지 않거나 판정이 멈추면 다른 시나리오와 같은 벽시계 시한 · 행 감시가 끝낸다(측정 창 길이는 상한에 든다 — `computeWallLimit`).
            const bool bLoadFinished = isLoadWindowClosed() && _run._nextStepIndex >= listStep.size();
            if ( isActive() && bLoadFinished )
                finish( AutomationRunResult::passed() );
        }
        planNextFrameSteps( input );
        if ( _bEnded == SW_FALSE )
        {
            recordTimelineFrame( stepIndexBefore );
            reportOngoingWait();
        }
        if ( isActive() == false )
            endRun();
        return getResult();
    }

    bool AutomationRunner::isLoadWindowClosed() const
    {
        const optional<AutomationLoad>& load = _scenario.getTestParams()._load;
        if ( load.has_value() == false )
            return false;
        if ( _loadRequest._bCheckOnly )
            return _bLoadCheckStarted == SW_TRUE; // 재는 것이 없으니 창을 채우지 않는다 — 단계가 다 돌면 끝이다
        const FrameProfileSessionSubsystem* const pProfileSession = engine::EngineScopeUtil::findSubsystem<FrameProfileSessionSubsystem>();
        return pProfileSession != nullptr && pProfileSession->isCompleted();
    }

    bool AutomationRunner::isLoadMeasured() const
    {
        return _scenario.getTestParams()._load.has_value() && _loadRequest._bCheckOnly == false;
    }

    void AutomationRunner::startLoadWindow()
    {
        const optional<AutomationLoad>& declared = _scenario.getTestParams()._load;
        if ( declared.has_value() == false )
            return;
        const AutomationLoad& load = *declared;
        // 측정 창은 실제 게임처럼 게임 · 렌더 스레드가 겹쳐 돌아야 한다. 프레임마다 에셋 · 렌더를 끝내는 결정적 정책(그림 재현용)은 여기서부터 끈다(다음 단계는 `startStage` 가 다시 켠다).
        DeterministicRunPolicy policy = engine::EngineScopeUtil::getSubsystem<DeterministicRunSubsystem>().getPolicy();
        policy.setFinishAssetJobsEachFrame( false );
        engine::EngineScopeUtil::getSubsystem<DeterministicRunSubsystem>().setPolicy( policy );
        if ( _loadRequest._bCheckOnly )
        {
            _bLoadCheckStarted = SW_TRUE;
            SW_LOG_INFO_ID( "Automation.LoadCheckStarted", "[Scenario] 부하 확인(규모 %#, 재지 않는다)", _scenario.getTestParams()._loadScale );
            return;
        }
        // 창은 `<BeginLoadWindow/>` 프레임부터다(로딩 · 준비를 빼고 측정한다 — `FrameProfileSessionSubsystem` 이 늦게 건 목표를 읽는다). 끝은 실행기가 정한다: 측정 창과
        // 판정 단계가 둘 다 끝나야 통과다. 예전에는 측정 보고가 종료를 요청해, 부하에 느려진 실행은 판정이 돌기 전에 창이 닫혀 졌다.
        FrameProfileSessionSubsystem* const pProfileSession = engine::EngineScopeUtil::findSubsystem<FrameProfileSessionSubsystem>();
        if ( pProfileSession == nullptr )
        {
            finish( AutomationRunResult::failed( AutomationFailureType::LoadError, "<Load> needs the frame profile session (DevTools host did not register it)", {} ) );
            return;
        }
        pProfileSession->resetMeasureWindow(); // 앞 단계(같은 시나리오의 앞 규모)가 이미 창 하나를 닫았을 수 있다
        pProfileSession->setExitOnCompletion( false );
        pProfileSession->setLoadScale( _scenario.getTestParams()._loadScale );
        if ( gv_profileFrames.trySet( static_cast<int32>( load._frames ) ) == false )
        {
            finish( AutomationRunResult::failed( AutomationFailureType::LoadError, "<Load> frames is outside the range of gv_profileFrames", {} ) );
            return;
        }
        // 측정 창의 기계 판독 보고(`profile.report.json`)를 산출물 폴더에 쓴다. 예산과 견주는 `load-budget check`(Scripts/verify/load_budget.py)가 로그 글 대신 칸으로 읽는다. 명령줄로 경로를 이미 줬으면 그것을 둔다.
        if ( gv_profileReportPath.isEmpty() )
            gv_profileReportPath.set( _outputFolder.join( "profile.report.json" ).str() );
        SW_LOG_INFO_ID( "Automation.LoadWindowStarted", "[Scenario] 부하 측정 창 %# 프레임(규모 %#)", load._frames, _scenario.getTestParams()._loadScale );
    }

    void AutomationRunner::markWallStart()
    {
        _run._wallStart    = MonotonicClock::now();
        _run._lastFrameEnd = _run._wallStart;
        // 셰이더 컴파일(빈 캐시의 첫 실행)은 일하는 시간이다 — 시한에 세지 않는다(언리얼 자동화도 셰이더 컴파일을 기다린다). 행 감시도 같은 값을 뺀다.
        _run._pCompileBusy       = &engine::EngineScopeUtil::getSubsystem<ShaderCacheSubsystem>().getCompileBusyTimeAccumulator();
        _run._compileBusyAtStart = _run._pCompileBusy->getBusy( MonotonicClock::now() );
        _startedUnixMs           = WallClock::nowUnixMilliseconds().count();
        DateTime calendar{};
        if ( WallClock::toLocalCalendar( _startedUnixMs / constant::time::kMillisecondsPerSecond, calendar ) == false )
            return; // 달력으로 못 바꾸는 플랫폼이면 지역 시각 글은 비운다(유닉스 밀리초는 남는다)
        utf8 arrText[DateTime::kDisplayTextLength + 1];
        calendar.writeDisplayText( arrText );
        _startedAt = arrText;
    }

    void AutomationRunner::recordTimelineFrame( size_t stepIndexBefore )
    {
        AutomationFrameType type = AutomationFrameType::Start;
        if ( _bStarted == SW_TRUE )
        {
            const bool                      bStepRan        = _run._nextStepIndex != stepIndexBefore;
            const FrameSkipSubsystem* const pSimulationOnly = engine::EngineScopeUtil::findSubsystem<FrameSkipSubsystem>();
            // 그리지 않고 진행한 프레임은 따로 센다 — 고정 대기를 얼마나 줄였는지 보고(`timeline` 의 simulationOnly)에 남는다.
            if ( pSimulationOnly != nullptr && kAutomationRunnerField<LastSimulationOnly>.read( *pSimulationOnly ) != 0 )
                type = AutomationFrameType::SimulationOnly;
            else if ( _run._bClockHeld == SW_TRUE )
                type = AutomationFrameType::BackgroundHold;
            else if ( _run._holdFrameCount > 0 )
                type = AutomationFrameType::ConditionHold;
            else
                type = bStepRan ? AutomationFrameType::StepRan : AutomationFrameType::ScheduledWait;
        }
        const MonotonicNanoseconds now       = MonotonicClock::now();
        const Duration             frameTime = now - _run._lastFrameEnd;
        _wallProfile.recordFrame( type, frameTime );
        if ( type == AutomationFrameType::StepRan )
            _wallProfile.recordStepFrame( _run._currentStepType, frameTime );
        // 프레임마다 꺼내야 다음 프레임의 구간이 이 프레임을 물지 않는다. 글은 남길 프레임일 때만 복사한다(프레임마다 할당하지 않게).
        const bool       bSlow  = _wallProfile.isAmongSlowestFrames( frameTime );
        AutomationLogGap logGap = _evaluator.takeLongestLogGap( bSlow );
        if ( bSlow )
            _wallProfile.recordSlowFrame( AutomationTimeline::SlowFrame{ type, _run._currentStepType, _run._currentStepNumber, _run._frameIndex, frameTime, std::move( logGap ) } );
        _run._lastFrameEnd = now;
    }

    void AutomationRunner::advanceSimulation( uint32 frameCount )
    {
        // 그리지 않고 고정 걸음만 진행한다 — 결과(게임 상태)는 그리며 진행한 것과 같아야 한다(`game.simulation.advance_simulation` 이 두 길의 변환 해시를 견준다).
        // 마지막 몇 프레임은 뒤 단계가 그린 결과를 읽을 때만 그린다 — 렌더 프레임에 묶인 기록(TAA · 노출 적응 · GPU 입자)이 그 전에 자리 잡게. 수는 정책 파일의 칸이고 없으면 멈춘다(기본값이 없다).
        const optional<uint32> policyDrawnFrames = loadAdvanceDrawnFrames();
        if ( policyDrawnFrames.has_value() == false )
            return;
        // 부하 측정은 그린 프레임의 시간을 재므로 끝 프레임을 늘 그린다. 이 함수는 구간의 첫 프레임에 불린다(`onFrameBegin`).
        const bool   bNeedsDrawnTail = isLoadMeasured() || _scenario.needsDrawnAdvanceTail( _run._frameIndex, *policyDrawnFrames );
        const uint32 drawnFrameCount = bNeedsDrawnTail ? *policyDrawnFrames : 0;
        if ( frameCount <= drawnFrameCount )
            return; // 모두 그린다
        _run.openSkippedAdvanceSpan( frameCount - drawnFrameCount );
    }

    void AutomationRunner::advanceRenderedSimulation( uint32 frameCount )
    {
        const optional<uint32> policyDrawnFrames = loadAdvanceDrawnFrames();
        if ( policyDrawnFrames.has_value() )
            _run.openRenderedAdvanceSpan( frameCount, isLoadMeasured(), *policyDrawnFrames );
    }

    optional<uint32> AutomationRunner::loadAdvanceDrawnFrames()
    {
        const expected<AutomationGoldenPolicy>& policy = _evaluator.getGoldenPolicy();
        if ( policy.has_value() )
            return policy->_advanceDrawnFrames;
        finish( AutomationRunResult::failedFormat( AutomationFailureType::LoadError, "<AdvanceSimulation> needs _advanceDrawnFrames from the golden policy: %#", StringUtil::toString( policy.error() ) ) );
        return nullopt;
    }

    void AutomationRunner::skipDrawingThisFrame()
    {
        FrameSkipSubsystem* const pQueue = engine::EngineScopeUtil::findSubsystem<FrameSkipSubsystem>(); // 클라이언트 호스트 전용 서비스(HostOnly)다 — 없으면 이 단계를 받을 수 없다
        // 맡긴 프레임이 줄에 남아 있으면 더 맡기지 않는다 — 수가 쌓이면 구간 뒤의 그릴 프레임까지 건너뛴다.
        const bool bHanded = pQueue != nullptr && ( kAutomationRunnerField<RemainingSkipCount>.read( *pQueue ) > 0 || pQueue->request( 1, DeterministicRunUtil::getRunPolicy().getFixedFrameDelta() ) );
        if ( bHanded == false )
            finish( AutomationRunResult::failed( AutomationFailureType::Assertion, "<AdvanceSimulation> could not hand its frames to the simulation-only frame queue", {} ) );
    }

    bool AutomationRunner::canPackGameSteps( const InputSubsystem& input ) const
    {
        // 부하 측정은 그린 프레임의 시간을 잰다. 프레임 장벽은 묶은 걸음도 하나씩 지나고(`App::runExtraGameSteps`) 넷 세션도 걸음마다 받아 막지 않는다.
        // 에디터는 플레이하는 동안(`SceneTick::Run`)만 걸음을 더 돈다 — 씬이 선 편집 상태에서는 걸음 처리기가 불리지 않아 프레임을 하나씩 센다.
        const bool bFixedDelta = DeterministicRunUtil::getRunPolicy().getFixedFrameDelta() > Duration::zero();
        if ( bFixedDelta == false || isLoadMeasured() )
            return false;
        // 시나리오 · 게임이 배율을 바꿨거나(1 이 아니다) 게임 시간이 서 있으면 건드리지 않는다 — 그 배율이 테스트 내용이다.
        const GameTimeScaleSubsystem& timeScale = engine::EngineScopeUtil::getSubsystem<GameTimeScaleSubsystem>();
        const bool                    bTimeRuns = timeScale.isPaused() == false && timeScale.getSetting() == 1.0f;
        // 입력이 다 끝난 뒤에만 묶는다. 낼 이벤트가 남았으면 걸음 사이에 낼 수 없고, 쥔 컨트롤 · 선입력은 호스트 프레임마다 실제 시간으로 세어 다른 걸음에 발동한다.
        const uint32 idleFrames   = convertToFrames( kInputIdleTime );
        const uint32 virtualFrame = input.getVirtualFrameIndex( _inputScript );
        const bool   bInputOver   = _bInputHoldsControl == SW_FALSE && _inputScript.isFinished( virtualFrame > idleFrames ? virtualFrame - idleFrames : 0u );
        const bool   bInputQuiet  = _scenario.getInputMode() == VirtualInputMode::Exclusive && bInputOver;
        // 사진이 아직 렌더 패킷을 기다리면 다음 프레임은 그린다(`shouldHoldForCondition` 과 같은 조건).
        return bTimeRuns && bInputQuiet && isScreenshotWaitingForPacket() == false;
    }

    void AutomationRunner::planNextFrameSteps( const InputSubsystem& input )
    {
        if ( isActive() == false || _bStarted == SW_FALSE )
            return;
        const uint32 stepCount = _run.planGameSteps( static_cast<uint32>( gv_scenarioTimeScale ) );
        if ( stepCount <= 1 || canPackGameSteps( input ) == false )
            return;
        engine::EngineScopeUtil::getSubsystem<GameTimeScaleSubsystem>().set( static_cast<float32>( stepCount ) );
        _run._plannedStepCount = stepCount;
    }

    void AutomationRunner::endPlannedSteps()
    {
        if ( _run._plannedStepCount <= 1 )
            return;
        GameTimeScaleSubsystem& timeScale = engine::EngineScopeUtil::getSubsystem<GameTimeScaleSubsystem>();
        if ( timeScale.getSetting() == static_cast<float32>( _run._plannedStepCount ) )
            timeScale.set( 1.0f );
        _run._plannedStepCount = 1;
    }

    GameStepFlow AutomationRunner::onGameStepEnded()
    {
        if ( _run._plannedStepCount <= 1 )
            return GameStepFlow::Continue;
        // 시계 잡기 조건이 붙잡은 프레임은 1 배속처럼 한 걸음만 돈다(끝난 실행은 `finish` 가 배속을 풀어 위에서 돌아간다).
        if ( _run._bClockHeld == SW_TRUE )
            return GameStepFlow::EndFrame;
        _evaluator.sampleWatches( *this ); // 1 배속이면 프레임마다 뜨는 표본이다 — `<ExpectVisited>` 가 걸음 사이에 스친 값을 놓치지 않는다
        bool bEndsFrame = false;
        if ( _run._holdFrameCount == 0 )
        {
            // 진행 구간의 걸음이 로딩 화면을 열었으면 남은 걸음은 게임이 흐르지 않는다 — 다음 호스트 프레임부터 시계 잡기가 붙잡는다(`holdClockForBlockers`).
            bEndsFrame = AutomationBlocker::findWaiting( AutomationBlockScope::Start ).isWaiting();
        }
        else if ( _run._bSimulationOnlyWait )
        {
            // 그리며 기다리는 값은 걸음 사이에 바뀌지 않는다 — 프레임 끝에서만 판정한다.
            // 붙잡는 동안 단계 상태에 든 속성이다(`shouldHoldForCondition` 이 첫 프레임에 풀었다).
            const AutomationWaitUntilParams& params   = AutomationHeldProperties<AutomationWaitUntilParams>::read( *this, _scenario.getSteps()[_run._nextStepIndex] );
            bool                             bMatched = false;
            string                           message;
            bEndsFrame = _evaluator.compareWatch( *this, params, AutomationWatchText::Skip, bMatched, message ) && bMatched;
        }
        const GameStepFlow flow = _run.recordGameStep( bEndsFrame );
        _evaluator.setFrameIndex( _run._frameIndex );
        finishIfFrameTimeoutReached();
        return isActive() ? flow : GameStepFlow::EndFrame;
    }

    void AutomationRunner::finishIfFrameTimeoutReached()
    {
        const bool bWatchesFrames = isActive() && _run._exitDeadline.has_value() == false && _scenario.getTestParams()._load.has_value() == false;
        if ( bWatchesFrames && _run._frameIndex > _scenario.getTimeoutFrames() )
            finish( AutomationRunResult::failed( AutomationFailureType::WaitTimeout, "timeoutFrames reached without <Pass/>", {} ) );
    }

    void AutomationRunner::reportOngoingWait()
    {
        // 시계 잡기 조건이 붙잡은 대기만 시작 시각이 있다. 사진을 패킷에 싣는 한 프레임(`holdClockForScreenshot`)은 시각을 적지 않아 보고하지 않는다.
        const bool bClockHeld = _run._bClockHeld == SW_TRUE && _run._clockHoldFrameCount > 0;
        if ( bClockHeld == false && _run._holdFrameCount == 0 )
        {
            _run._waitReported.reset();
            return;
        }
        const MonotonicNanoseconds now    = readNowWithoutCompile();
        const MonotonicNanoseconds start  = bClockHeld ? _run._clockHoldStart : _run._holdStart;
        const bool                 bFirst = _run._waitReported.has_value() == false;
        if ( now - _run._waitReported.value_or( start ) < ( bFirst ? AutomationTimeLimits::kWaitReportFirst : AutomationTimeLimits::kWaitReportInterval ) )
            return;
        _run._waitReported         = now;
        const uint32 waitedSeconds = static_cast<uint32>( ( now - start ).toSeconds() );
        if ( bClockHeld )
        {
            SW_LOG_INFO_ID( "Automation.StillWaiting", "[Scenario] %# has held the clock for %# s (%# frame(s)) - active blockers: %#", _run._clockHolderName.c_str(), waitedSeconds,
                            _run._clockHoldFrameCount, AutomationBlocker::describeActiveBlockers().c_str() );
        }
        else
        {
            SW_LOG_INFO_ID( "Automation.StillWaiting", "[Scenario] step %# %# has waited %# s (%# frame(s)) for %# - active blockers: %#", _run._currentStepNumber,
                            _run._currentStepType.c_str(), waitedSeconds, _run._holdFrameCount, _run._waitingFor.c_str(), AutomationBlocker::describeActiveBlockers().c_str() );
        }
    }

    Duration AutomationRunner::computeWallLimit( const AutomationScenario& scenario )
    {
        // 단계 하나가 몇 초씩 드는 종류(백엔드 교체 — 디바이스 · 모듈 · 씬을 다시 세운다)는 그 수만큼 상한을 늘린다. 고정 상한이면 교체가 많은 시나리오만
        // 부하가 걸린 기계에서 넘었고, 숫자를 올리면 교체가 없는 시나리오의 행 감지까지 늦어진다(언리얼 Gauntlet 도 테스트마다 MaxDuration 을 따로 둔다).
        // 조건 대기(`timeoutFrames` · `timeout`)는 제 시한이 판정한다 — 그 시한만큼(시뮬레이션 초, 실시간 이상으로 도는 기준)을 더해 바깥 그물이 먼저 끝내지 않게 한다.
        // 더하지 않으면 정당하게 긴 대기(게임 상태를 기다리는 시나리오)가 부하 걸린 기계에서 "wall-clock limit" 으로만 졌다(프레임 시한의 "바깥 < 안쪽 대기 합" 과 같은 모양).
        Duration limit = scenario.getWallTimeout();
        // 부하 시나리오의 측정 창(워밍업 포함)도 같은 상한에 든다 — 예전에는 따로 둔 배율 없는 그물이 프레임 끝에서만 봐서, 게임 스레드가 측정 뒤 대기에서 멈추면 행 감시 없이 ctest 시한까지 갔다.
        const optional<AutomationLoad>& load = scenario.getTestParams()._load;
        if ( load.has_value() )
            limit += AutomationTimeLimits::kLoadFrameWall * static_cast<int64>( load->_frames ) + AutomationTimeLimits::kLoadDeadlineSlack;
        for ( const AutomationStep& step : scenario.getSteps() )
        {
            const AutomationStepRegistration* pRegistration = AutomationStepRegistry::find( step._type );
            if ( pRegistration != nullptr )
                limit += pRegistration->_wallBudget;
            // 렌더 정착을 기다리는 단계(`<WaitRenderStable/>`, `stability="Render"` 인 사진)는 제 벽시계 상한을 든다 — 옛 사진 앞 정착 대기(`<WaitUntil … timeoutWall="30">`)가 더하던 몫이다.
            // 등록의 고정 몫(`withWallBudget`)이 아니라 단계마다 묻는다 — 고정 몫이면 정착을 기다리지 않는 사진 수십 장이 프로세스 시한을 넘겼다.
            // 읽지 못한 값은 시작 때 검사가 읽기 오류로 멈춘다 — 묻는 함수는 그때 false 다.
            if ( pRegistration != nullptr && pRegistration->needsRenderStable( step ) )
                limit += AutomationTimeLimits::kMaxRenderStableWall;
            if ( pRegistration != nullptr && pRegistration->_pDeclaredWait != nullptr ) // 틀린 시한은 시작 때 검사가 읽기 오류로 멈춘다 — 그때 0 이다
            {
                const AutomationDeclaredWait wait = pRegistration->_pDeclaredWait( step );
                limit += wait._time + Duration::fromSeconds( scenario.getFixedDelta() ) * static_cast<int64>( wait._frames );
            }
        }
        return scaleWallTime( limit ); // 기계가 느린 만큼(소프트웨어 렌더러) 데이터로 늘린다 — 시나리오마다 시한을 고치지 않는다
    }

    Duration AutomationRunner::scaleWallTime( Duration wallTime )
    {
        return wallTime.scaledBy( static_cast<float64>( gv_scenarioWallScale ) );
    }

    MonotonicNanoseconds AutomationRunner::readNowWithoutCompile() const
    {
        const MonotonicNanoseconds now = MonotonicClock::now();
        if ( _run._pCompileBusy == nullptr )
            return now;
        return now - _run._pCompileBusy->getBusy( now );
    }

    Duration AutomationRunner::readElapsedWithoutCompile() const
    {
        const MonotonicNanoseconds now     = MonotonicClock::now();
        const Duration             elapsed = now - _run._wallStart;
        if ( _run._pCompileBusy == nullptr )
            return elapsed;
        return elapsed - ( _run._pCompileBusy->getBusy( now ) - _run._compileBusyAtStart );
    }

    void AutomationRunner::finishIfWallClockExceeded()
    {
        const bool bWatches = isActive();
        if ( bWatches == false )
            return;
        if ( readElapsedWithoutCompile() <= _wallLimit )
            return;
        StringBuilder<constant::buffer::kMax512> reason;
        reason.appendFormat( "the wall-clock limit of %# s (wallTimeout %# + step budgets) was exceeded at %#", _wallLimit.toSeconds(), _scenario.getWallTimeout().toSeconds(), describeRunPosition() );
        if ( _bStarted == SW_FALSE )
            reason.appendFormat( ", the scenario never started (%# frame(s) spent waiting for the start condition)", _run._waitFrameCount );
        if ( _run._holdFrameCount > 0 )
            reason.appendFormat( ", the current step has held the scenario clock for %# frame(s), waiting for %#", _run._holdFrameCount, _run._waitingFor );
        if ( _run._clockHoldFrameCount > 0 )
            reason.appendFormat( ", %# has held the scenario clock for %# frame(s)", _run._clockHolderName, _run._clockHoldFrameCount );
        finish( AutomationRunResult::failed( AutomationFailureType::WaitTimeout, reason.view(), {} ) );
    }

    string AutomationRunner::findBackendName()
    {
        // 창이 없는 호스트는 디바이스를 만들지 않아 `gv_rhiBackend` 가 설정 기본값일 뿐이다 — 그때는 적지 않는다.
        if ( MainWindowSubsystem::findMainWindow() == nullptr )
            return string{};
        return string{ RHI::getBackendTypeName( gv_rhiBackend ) };
    }

    string AutomationRunner::describeRunPosition() const
    {
        const string backendName = findBackendName();
        // 이름이 없으면(읽기 오류) 요약이 벤치 실행으로 읽힌다 — 자리표시 이름을 쓴다.
        const string            scenarioName = _scenario.getName().empty() ? string( "(scenario not loaded)" ) : _scenario.getName();
        AutomationRunTitleInput input;
        input._scenarioName = scenarioName;
        input._backendName  = backendName;
        input._stepType     = _run._currentStepType;
        input._stepNumber   = _run._currentStepNumber;
        input._frame        = _run._frameIndex;
        return AutomationRunTitleInput::makeSummary( input );
    }

    void AutomationRunner::updateCrashContext( string_view note )
    {
        const string                             position = describeRunPosition();
        StringBuilder<constant::buffer::kMax256> text;
        text.append( string_view{ position } );
        if ( note.empty() == false )
            text.appendFormat( " (%#)", note );
        // 키 하나가 시나리오 · 백엔드 · 단계 · 프레임을 든다. 값 길이를 넘으면 저장소(`CrashContextTable::set`)가 글자 경계에서 잘라 표지를 붙인다.
        engine::EngineScopeUtil::getSubsystem<CrashHandler>().setContextValue( &CrashContextKeys::_pScenario, text.view() );
        publishHangSnapshot( position ); // 행 감시 스레드가 읽을 같은 자리(단계 전환 때와 30 프레임마다)
    }

    string AutomationRunner::makeReproduceCommand() const
    {
        AutomationReproduceInput reproduceInput = _reproduceInput;
        for ( const NamedText& variable : _scenario.getTestParams()._listLaunchVariable )
        {
            // `<Launch>` 변수는 명령줄에 있어야 시작한다
            StringBuilder<constant::buffer::kMax256>::emplaceFormatTo( reproduceInput._listExtraArgument, "-%#=%#", variable._name, variable._value );
        }
        return AutomationRunTitleInput::makeReproduceCommand( reproduceInput );
    }

    void AutomationRunner::startHangWatchdog()
    {
        const bool bWatches = _bHangWatchArmed == SW_TRUE && isActive();
        if ( bWatches == false )
            return;
        // 바뀌지 않는 칸은 지금 한 번 채운다. 행에서는 이것만 읽는다(감시 스레드는 실행기 멤버를 건드리지 않는다).
        _hangPayload = AutomationHangPayload{};
        AutomationHangPayload::assign( _hangPayload._scenario, AutomationHangPayload::kScenarioBytes, _scenario.getName() );
        AutomationHangPayload::assign( _hangPayload._game, AutomationHangPayload::kGameBytes, _reproduceInput._game );
        AutomationHangPayload::assign( _hangPayload._startedAt, AutomationHangPayload::kStartedAtBytes, _startedAt );
        AutomationHangPayload::assign( _hangPayload._reproduce, AutomationHangPayload::kReproduceBytes, makeReproduceCommand() );
        AutomationHangPayload::assign( _hangPayload._reportPath, AutomationHangPayload::kReportPathBytes, _reportPath.str() );
        _hangPayload._startedUnixMs         = _startedUnixMs;
        _hangPayload._wallLimitMilliseconds = static_cast<uint32>( _wallLimit.toMilliseconds() );
        // 행에서는 보고 폴더를 만들 수 없다(할당 · 잠금 없이 쓴다) — 미리 만들어 둔다.
        const AbsolutePath reportFolder = _reportPath.getParent();
        if ( reportFolder.empty() == false )
            (void)FileUtil::ensureFolderExists( reportFolder ); // 못 만들면 행 보고만 못 쓴다 — 정상 종료의 보고는 자기 쓰기가 알린다
        _hangWatchdog.publish( _hangPayload );                  // 감시가 뜨기 전에 한 번 채운다
        AutomationHangWatchdog::Settings settings;
        settings._start               = _run._wallStart;
        settings._pExcludedBusy       = _run._pCompileBusy;
        settings._excludedBusyAtStart = _run._compileBusyAtStart;
        settings._limit               = _wallLimit;
        settings._grace               = AutomationTimeLimits::kHangGrace;
        settings._exitCode            = AutomationExitCodeUtil::getExitStatus( AutomationResult::TimedOut );
        settings._pCrashHandler       = &engine::EngineScopeUtil::getSubsystem<CrashHandler>();
        _hangWatchdog.start( settings );
    }

    void AutomationRunner::publishHangSnapshot( string_view position )
    {
        if ( _hangWatchdog.isRunning() == false )
            return;
        AutomationHangPayload::assign( _hangPayload._lastStep, AutomationHangPayload::kLastStepBytes, position );
        AutomationHangPayload::assign( _hangPayload._backend, AutomationHangPayload::kBackendBytes, findBackendName() );
        _hangPayload._frame = _run._frameIndex;
        _hangWatchdog.publish( _hangPayload );
    }

    AutomationResult AutomationRunner::onWindowClosed()
    {
        if ( isActive() )
        {
            if ( _run._exitDeadline.has_value() )
            {
                const MonotonicNanoseconds  now          = MonotonicClock::now();
                const QuitRequestSubsystem& quitRequest  = engine::EngineScopeUtil::getSubsystem<QuitRequestSubsystem>();
                const int32                 quitExitCode = quitRequest.isRequested() ? static_cast<int32>( quitRequest.getExitCode() ) : 0;
                if ( quitExitCode != _run._expectedExitCode )
                    finish( AutomationRunResult::failedFormat( AutomationFailureType::Assertion, "the engine ended with exit code %#, not the ExpectExitWithin exitCode %#", quitExitCode, _run._expectedExitCode ) );
                else if ( now <= *_run._exitDeadline )
                    finish( AutomationRunResult::passed() );
                else
                    finish( AutomationRunResult::failed( AutomationFailureType::Assertion, "the window closed after the ExpectExitWithin deadline", {} ) );
            }
            else
            {
                finish( AutomationRunResult::failed( AutomationFailureType::Assertion, "the window closed before the scenario ended", {} ) );
            }
        }
        endRun();
        return getResult();
    }

    void AutomationRunner::recordFailure( const AutomationStep& step, string_view message )
    {
        _evaluator.addFailure( step, message );
    }

    void AutomationRunner::endScenario( AutomationStepEnd end, string_view reason )
    {
        // 단계의 말(Pass · Fail · Skip)을 종료 코드로 번역하는 곳은 여기 하나다. 새 끝 까닭이 늘면 스위치가 컴파일러 경고로 알린다.
        switch ( end )
        {
            case AutomationStepEnd::Pass:
            {
                finish( AutomationRunResult::passed() );
                return;
            }
            case AutomationStepEnd::Fail:
            {
                finish( AutomationRunResult::failed( AutomationFailureType::Assertion, reason, {} ) );
                return;
            }
            case AutomationStepEnd::Skip:
            {
                finish( AutomationRunResult::skipped( reason, false ) );
                return;
            }
        }
    }

    void AutomationRunner::finish( const AutomationRunResult& runResult )
    {
        if ( isActive() == false )
            return;
        _startPause.reset(); // 시작하지 못하고 끝나도(시작 시한 · 읽기 오류) 다음 단계에 정지가 남지 않는다
        _renderStablePause.reset();
        _assetWaitPause.reset();
        _drawnSamplePause.reset();
        endPlannedSteps(); // 건 배속도 남기지 않는다(걸음 처리기는 `endRun` 이 푼다 — 처리기 안에서 끝맺을 수 있다)
        // 통과로 끝맺었는데 적힌 실패가 있으면 첫 실패 줄이 까닭이다 — 끝 단계 이름(`<Pass/>`)이 실패의 까닭으로 남지 않는다.
        const vector<string>& listFailure = _evaluator.getFailures();
        _runResult                        = runResult.concludeWithFailures( listFailure.empty() ? string_view{} : string_view{ listFailure.front() }, _evaluator.getFirstFailureType() );
    }

    expected<void, string> AutomationRunner::prepare()
    {
        // 기동 때 정해지는 값(첫 씬 · 렌더 파이프라인)은 시나리오가 바꿀 수 없다 — 띄운 명령줄이 선언과 다르면 다른 화면을 단언하게 되므로 멈춘다.
        for ( const NamedText& variable : _scenario.getTestParams()._listLaunchVariable )
        {
            const GlobalVariableInfo* pInfo           = engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>().findVariable( variable._name );
            bool                      bMatched        = false;
            const bool                bLaunchedWithIt = pInfo != nullptr && AutomationStepArgsUtil::compareVariable( *pInfo, string_view{ variable._value }, 0.0f, bMatched ) && bMatched;
            if ( bLaunchedWithIt == false )
            {
                StringBuilder<constant::buffer::kMax256> reason;
                reason.appendFormat( "<Launch> needs the command line -%#=%# (now ", variable._name, variable._value );
                if ( pInfo != nullptr )
                    reason.appendFormat( "'%#')", pInfo->getValueAsString() );
                else
                    reason.append( "no such variable)" );
                return unexpected( reason.toString() );
            }
        }
        const expected<void> scenarioChecked = AutomationStepValidation::validateDesktopSteps( _scenario )
                                                   .and_then( [&]
        { return AutomationStepValidation::validateScreenshotFiles( _scenario ); } )
                                                   .and_then( [&]
        { return AutomationStepValidation::validateStepPhaseOrder( _scenario ); } )
                                                   .and_then( [&]
        { return AutomationStepValidation::validateComparedScreenshotStability( _scenario ); } );
        if ( scenarioChecked.has_value() == false )
            return unexpected( StringUtil::toString( scenarioChecked.error() ) );
        for ( const AutomationStep& step : _scenario.getSteps() )
        {
            const AutomationStepRegistration* pRegistration = AutomationStepRegistry::find( step._type );
            if ( pRegistration == nullptr )
            {
                StringBuilder<constant::buffer::kMax256> reason;
                reason.appendFormat( "%#: unknown step (nothing registered under that name)", step.describe() );
                return unexpected( reason.toString() );
            }
            const expected<void> validated = pRegistration->_schema.validate( step );
            const expected<void> prepared  = validated.has_value() && pRegistration->_pPrepare != nullptr ? pRegistration->_pPrepare( *this, step ) : validated;
            if ( prepared.has_value() == false )
                return unexpected( step.describeError( prepared.error() ) );
        }
        _evaluator.prepare( _scenario );
        _bInputHoldsControl = _inputScript.hasHeldControlAtEnd() ? SW_TRUE : SW_FALSE; // 입력 단계가 모두 가상 입력으로 옮겨진 뒤다
        return {};
    }

    AutomationStepReadiness AutomationRunner::waitUntilReady( [[maybe_unused]] const AutomationStep& step, InputSubsystem& input, bool bReady, uint32 timeoutFrames, string_view waitingFor )
    {
        if ( bReady || _run._holdFrameCount >= timeoutFrames )
        {
            if ( bReady && _run._holdFrameCount > 0 )
                SW_LOG_INFO_ID( "Automation.HeldClockFrame", "[Scenario] %# held the clock for %# frame(s), last waiting for %#", step.describe().c_str(), _run._holdFrameCount, _run._waitingFor.c_str() );
            _run._holdFrameCount = 0;
            _run.clearHeldStepState(); // 놓인 단계의 상태는 이번 붙잡기의 것이다
            return AutomationStepReadiness::Run;
        }
        if ( _run._holdFrameCount == 0 )
            _run._holdStart = readNowWithoutCompile(); // 대기 보고(`reportOngoingWait`)의 기준 — 벽시계 시한 판(`waitUntilReadyWithin`)은 먼저 같은 값을 적었다
        ++_run._holdFrameCount;
        if ( waitingFor.empty() == false )
            _run._waitingFor = waitingFor;
        else if ( _run._waitingFor.empty() )
            FatalFormat::reportFatalError( "waitUntilReady: the first held frame of '%#' has no waitingFor text", step.describe() );
        // 이 프레임은 시나리오 프레임으로 세지 않는다. 다음 프레임에 낼 입력 이벤트부터 한 프레임씩 밀어 시나리오 프레임과 맞춘다.
        _inputScript.delayEventsFrom( input.getVirtualFrameIndex( _inputScript ), 1 );
        return AutomationStepReadiness::Wait;
    }

    bool AutomationRunner::isWaitingForDue() const
    {
        return _run._holdFrameCount % kWaitingForRefreshFrames == 0;
    }

    AutomationStepReadiness AutomationRunner::waitUntilReadyWithin( const AutomationStep& step, InputSubsystem& input, bool bReady, Duration wallTimeout, string_view waitingFor )
    {
        const MonotonicNanoseconds now = readNowWithoutCompile(); // 컴파일(빈 캐시 · GL 링크)로 멈춘 프레임은 대기 시간이 아니다 — 전체 시한과 같은 시계
        if ( _run._holdFrameCount == 0 )
            _run._holdStart = now;
        const bool bExpired = _run._holdFrameCount > 0 && now - _run._holdStart >= scaleWallTime( wallTimeout );
        // 프레임 판(`waitUntilReady`)이 붙잡기 · 놓기 · 입력 밀기를 한 곳에서 한다 — 시한만 벽시계로 정해 넘긴다.
        return waitUntilReady( step, input, bReady, bExpired ? _run._holdFrameCount : UINT32_MAX, waitingFor );
    }

    AutomationStepReadiness AutomationRunner::waitUntilAssetsReady( const AutomationStep& step, InputSubsystem& input, Duration wallTimeout )
    {
        const bool bHoldsGameTime = isLoadMeasured() == false; // 부하 측정은 실제 게임의 프레임을 잰다(`shouldHoldForCondition` 과 같다)
        if ( bHoldsGameTime )
            finishAppearDither();
        const uint32                             pendingCount   = AutomationBlocker::countPendingCaptureJobs( findActiveObjectManager() );
        const uint32                             heldFrameCount = _run._holdFrameCount;
        StringBuilder<constant::buffer::kMax256> waitingFor;
        if ( isWaitingForDue() ) // 대기 까닭 글은 실행기가 글을 쓸 차례에만 짓는다
            waitingFor.appendFormat( "%# to reach 0 (now %#)", AutomationBlocker::kPendingCaptureWatch, pendingCount );
        const AutomationStepReadiness hold = waitUntilReadyWithin( step, input, pendingCount == 0, wallTimeout, waitingFor.view() );
        if ( hold == AutomationStepReadiness::Wait && holdWhileWallWatchActive( step, AutomationBlocker::kPendingCaptureWatch ) )
        {
            if ( bHoldsGameTime )
                holdGameTimeUntilAssetsReady();
            return AutomationStepReadiness::Wait;
        }
        _assetWaitPause.reset();
        if ( hold == AutomationStepReadiness::Wait )
            return AutomationStepReadiness::Skip; // 정지 시한에 걸려 포기했다
        if ( pendingCount == 0 )
            return AutomationStepReadiness::Run;
        StringBuilder<constant::buffer::kMax256> lastWait;
        lastWait.appendFormat( "%# to reach 0 (now %#)", AutomationBlocker::kPendingCaptureWatch, pendingCount );
        giveUpAfterFrames( step, AutomationFailureType::WaitTimeout, AutomationBlocker::kPendingCaptureWatch, heldFrameCount, lastWait.view() );
        return AutomationStepReadiness::Skip;
    }

    IAutomationStepState* AutomationRunner::findHeldStepState( const AutomationStep& step ) const
    {
        return _run._pHeldStateStep == &step ? _run._pHeldStepState.get() : nullptr;
    }

    IAutomationStepState& AutomationRunner::setHeldStepState( const AutomationStep& step, unique_ptr<IAutomationStepState> state )
    {
        SW_ASSERT( state != nullptr );
        _run._pHeldStepState = std::move( state );
        _run._pHeldStateStep = &step;
        return *_run._pHeldStepState;
    }

    bool AutomationRunner::isScreenshotWaitingForPacket() const
    {
        const ScreenshotRequestQueueSubsystem* const pMailbox = engine::EngineScopeUtil::findSubsystem<ScreenshotRequestQueueSubsystem>();
        return _run.hasQueuedScreenshot() || ( pMailbox != nullptr && pMailbox->isPacketSlotFree() == false );
    }

    bool AutomationRunner::holdClockForScreenshot( InputSubsystem& input )
    {
        // 정착을 기다린 사진은 패킷에 실릴 때까지 늘 붙잡는다. 이 프레임은 게임 시간이 멈춘 채 돌므로, 세면 그 시나리오 프레임의 입력 · 틱이 경과 0 으로 지나간다.
        const bool bRenderStableShot = _renderStablePause.isActive();
        const bool bHoldsFrame       = isScreenshotWaitingForPacket() && ( bRenderStableShot || _scenario.hasFrameStartJobAt( _run._nextStepIndex, _run._frameIndex ) );
        if ( bHoldsFrame == false )
            return false;
        _run._bClockHeld = SW_TRUE; // 다음 프레임의 `holdClockForBlockers` 가 푼다
        // 이 프레임에 낼 입력 이벤트를 한 프레임 밀어 시나리오 프레임과 맞춘다(`holdClockForBlockers` 와 같다).
        _inputScript.delayEventsFrom( input.getVirtualFrameIndex( _inputScript ), 1 );
        return true;
    }

    bool AutomationRunner::holdClockForBlockers( InputSubsystem& input )
    {
        // 입력이 시작하는 프레임과 진행 구간의 모든 프레임은 시작 차단 조건(로딩 화면)도 본다. 로딩 화면이 게임 시간을 멈춘 프레임(경과 0)의 누름은 게임이 버리고(`GameModeViewComponent::dispatchInput`),
        // 진행 구간의 그 프레임은 게임이 흐르지 않은 채 세어진다(구간 도중에 씬 전환이 열려도 같다). 판정 · 대기만 있는 프레임은 로딩 중에도 돈다(로딩 화면을 보는 시나리오를 멈추지 않는다).
        const bool  bNeedsGameTime = _bStarted == SW_TRUE && _run._holdFrameCount == 0 &&
                                     ( _scenario.hasFrameStartJobAt( _run._nextStepIndex, _run._frameIndex ) || _scenario.isAdvanceSimulationFrame( _run._frameIndex ) );
        const utf8* pHolder        = AutomationBlocker::findWaiting( bNeedsGameTime ? AutomationBlockScope::Start : AutomationBlockScope::Clock )._pName;
        if ( pHolder == nullptr )
        {
            if ( _run._clockHoldFrameCount > 0 )
                SW_LOG_INFO_ID( "Automation.HeldClockFrame", "[Scenario] %# held the clock for %# frame(s)", _run._clockHolderName.c_str(), _run._clockHoldFrameCount );
            _run._clockHoldFrameCount = 0;
            _run._bClockHeld          = SW_FALSE;
            return false;
        }
        const MonotonicNanoseconds now = readNowWithoutCompile();
        if ( _run._clockHoldFrameCount == 0 )
        {
            _run._clockHoldStart  = now;
            _run._clockHolderName = pHolder;
        }
        ++_run._clockHoldFrameCount;
        _run._bClockHeld = SW_TRUE;
        // 시작한 시나리오는 이 프레임을 세지 않는다. 이 프레임에 낼 입력 이벤트부터 한 프레임씩 밀어 시나리오 프레임과 맞춘다(`waitUntilReady` 와 같다).
        if ( _bStarted == SW_TRUE )
            _inputScript.delayEventsFrom( input.getVirtualFrameIndex( _inputScript ), 1 );
        // 시한은 `AutomationTimeLimits` 한 곳에 있다(저장 검증은 쉬는 기계에서 몇 초, 빌드가 겹치면 30 초를 넘긴다).
        if ( now - _run._clockHoldStart > AutomationTimeLimits::kClockHoldTimeout )
            finish( AutomationRunResult::failedFormat( AutomationFailureType::WaitTimeout, "%# held the scenario clock for more than %# s", _run._clockHolderName, static_cast<uint32>( AutomationTimeLimits::kClockHoldTimeout.toSeconds() ) ) );
        return true;
    }

    bool AutomationRunner::shouldHoldForCondition( const AutomationStep& step, InputSubsystem& input )
    {
        // 맞았는지만 본다(`Skip`) — 대기 프레임마다 주어 · 값 · 규칙 글을 짓지 않는다. 글이 필요한 길은 `describeWait` 가 `Build` 로 다시 읽어 짓는다.
        // 붙잡는 프레임마다 다시 풀지 않는다(단계 상태). 참조는 이 함수가 돌아올 때까지 산다.
        const AutomationWaitUntilParams& params = AutomationHeldProperties<AutomationWaitUntilParams>::read( *this, step );
        // 정착 감시 값(`Assets.Pending`)을 기다리는 대기는 값을 읽기 전에 등장 디더를 끝낸다(`finishAppearDither`). 부하 측정은 실제 게임의 프레임을 재므로 디더도 그대로 흘린다.
        const AutomationWatchRegistration* const pWatch             = AutomationWatchRegistry::find( params._watch );
        const bool                               bNeedsStableAssets = pWatch != nullptr && pWatch->_bRenderStableOrder && isLoadMeasured() == false;
        if ( bNeedsStableAssets )
            finishAppearDither();
        bool                                            bMatched = false;
        string                                          message;
        const bool                                      bHasValue      = _evaluator.compareWatch( *this, params, AutomationWatchText::Skip, bMatched, message );
        const bool                                      bReady         = bHasValue && bMatched;
        const AutomationStepArgsUtil::WaitTimeoutParams timeout        = AutomationStepArgsUtil::resolveWaitTimeout( params );
        const uint32                                    heldFrameCount = _run._holdFrameCount;
        const uint32                                    timeoutFrames  = timeout._bSeconds ? convertToFrames( timeout._gameTimeout ) : timeout._timeoutFrames;
        // 대기 까닭 글(단계 글 + 감시 값)은 붙잡는 프레임마다 짓지 않는다 — 시작 프레임과 이후 일정 간격에만 짓고, 놓이는 길(실패 문구)은 그때 지어 쓴다.
        StringBuilder<constant::buffer::kMax256> waitingForText;
        const auto                               describeWait = [&]() -> string_view
        {
            if ( waitingForText.view().empty() )
            {
                bool bBuiltMatched = false;
                (void)_evaluator.compareWatch( *this, params, AutomationWatchText::Build, bBuiltMatched, message ); // 못 읽은 이유도 글로 남는다
                waitingForText.appendFormat( "%# (%#)", step.describe(), message );
            }
            return waitingForText.view();
        };
        const string_view heldWaitingFor = isWaitingForDue() ? describeWait() : string_view{};
        const string_view watchName      = params._watch;
        // 감시 값의 지금 글이다. 그려 보기 판정에만 읽는다(그리지 않는 대기의 첫 프레임에 한 번, 시한에 닿았을 때 두 번).
        const auto readValueText = [&]
        {
            AutomationWatchValue value{};
            string               reason;
            return _evaluator.readWatchValue( *this, params._watch, params._target, params._key, AutomationWatchText::Skip, value, reason ) ? AutomationStepArgsUtil::makeValueText( value ) : string{};
        };
        // 끝 상태(`failIs`)에 닿았으면 시한을 기다리지 않고 바로 진다 — 다시 바뀌지 않는 값(패키징 `Failed`)을 정지 시한까지 기다리면 실패 까닭이 한참 뒤에, 대기 시한의 꼴로 나온다.
        // 이 칸을 적은 대기만 값을 글로 읽는다(붙잡는 프레임마다 한 번).
        const bool bReachedFailValue = bReady == false && _run._bDrawnProbe == false && params._failIs.has_value() && readValueText() == *params._failIs;
        if ( bReachedFailValue )
        {
            StringBuilder<constant::buffer::kMax512> textBuilder;
            textBuilder.appendFormat( "watch '%#' reached the failing value '%#' while waiting for %#", watchName, *params._failIs, describeWait() );
            _run._bSimulationOnlyWait = SW_FALSE;
            giveUpWait( step, AutomationFailureType::Assertion, watchName, textBuilder.view() );
            return false;
        }
        if ( _run._bDrawnProbe )
        {
            const uint32                heldFrames = _run._drawnProbeHeldFrames;
            const AutomationFailureType type       = _run.finishDrawnProbe( bReady, readValueText() );
            if ( type == AutomationFailureType::WatchSourceMismatch )
            {
                StringBuilder<constant::buffer::kMax256> textBuilder;
                textBuilder.appendFormat( "watch '%#' only changed after a drawn frame - register it as Render", watchName );
                giveUpWait( step, type, watchName, textBuilder.view() );
            }
            else
            {
                giveUpAfterFrames( step, type, watchName, heldFrames, describeWait() );
            }
            return false;
        }
        const bool                    bWasSimulationOnly = _run._bSimulationOnlyWait;
        const AutomationStepReadiness hold               = timeout._bWallSeconds ? waitUntilReadyWithin( step, input, bReady, timeout._wallTimeout, heldWaitingFor )
                                                                                 : waitUntilReady( step, input, bReady, timeoutFrames, heldWaitingFor );
        const bool                    bTimedOutNoDraw    = hold == AutomationStepReadiness::Run && bReady == false && bWasSimulationOnly;
        if ( bTimedOutNoDraw )
        {
            // 그리지 않는 프레임만으로 시한에 닿았다. 한 프레임을 그려(패킷을 비운 뒤 읽는다 — `needsRenderedFrame`) 렌더 스레드가 쓰는 값인지 가린다.
            _run.startDrawnProbe( readValueText(), heldFrameCount );
            (void)waitUntilReady( step, input, false, UINT32_MAX, describeWait() ); // 시한에서 놓인 붙잡기를 한 프레임 더 잇는다
            return true;
        }
        if ( hold == AutomationStepReadiness::Wait )
        {
            if ( bNeedsStableAssets )
                holdGameTimeUntilAssetsReady(); // 정지는 다음 프레임부터다. 놓인 프레임은 멈춘 채 돌아, 기다린 수와 상관없이 게임은 한 프레임만 나아간다
            if ( holdWhileWallWatchActive( step, watchName ) == false )
            {
                _run._bSimulationOnlyWait = SW_FALSE;
                return false;
            }
            if ( _run._holdFrameCount == 1 )
            {
                _run._bSimulationOnlyWait = canWaitWithoutDrawing( step ) ? SW_TRUE : SW_FALSE;
                if ( _run._bSimulationOnlyWait )
                    _run._noDrawStartValue = readValueText();
                // 게임 걸음을 늘리면 빨라지는 대기만 배속을 받는다(`planGameSteps`): 그리지 않고 기다리는 게임 상태(`Simulation`)나 게임 시계가 정하는 그린 값(`_bGameClock`)이고, 시한이 프레임 · 게임 초다.
                // 벽시계 시한의 대기는 바깥 일을 기다리고 `HostFrame` 값은 호스트 프레임에 한 번 바뀌어, 게임 걸음을 늘려도 빨라지지 않는다.
                const AutomationWatchRegistration* const pRegistration = AutomationWatchRegistry::findRegistrationForStep( step );
                const bool                               bStepWritten  = pRegistration != nullptr && pRegistration->_source == AutomationReadSource::Simulation && _run._bSimulationOnlyWait;
                const bool                               bGameClock    = pRegistration != nullptr && pRegistration->_bGameClock;
                const bool                               bNotWallClock = timeout._bWallSeconds == false;
                const bool                               bPackable     = bStepWritten || bGameClock;
                if ( bPackable && bNotWallClock )
                    _run._heldStepTimeoutFrames = timeoutFrames;
            }
            // 다음 프레임 하나를 그리지 않게 맡긴다. 사진이 아직 렌더 패킷을 기다리면 그 프레임은 그린다(사진은 그린 패킷이 찍는다).
            FrameSkipSubsystem* const pQueue     = _run._bSimulationOnlyWait ? engine::EngineScopeUtil::findSubsystem<FrameSkipSubsystem>() : nullptr;
            const bool                bQueueIdle = pQueue != nullptr && kAutomationRunnerField<RemainingSkipCount>.read( *pQueue ) == 0;
            if ( bQueueIdle && isScreenshotWaitingForPacket() == false )
                (void)pQueue->request( 1, DeterministicRunUtil::getRunPolicy().getFixedFrameDelta() ); // 고정 델타는 `canWaitWithoutDrawing` 이 봤다 — 거절하지 않는다
            return true;
        }
        _run._bSimulationOnlyWait = SW_FALSE;
        // 처음부터 참이던 조건도 남긴다 - 고정 대기를 조건 대기로 바꿀 때 "기다리지 않고 지나간" 단언(일어나지 않음을 보는 부정형일 수 있다)을 가려낸다.
        if ( bReady && heldFrameCount == 0 )
            SW_LOG_INFO_ID( "Automation.AlreadyTrue", "[Scenario] %# was already true", step.describe().c_str() );
        if ( bReady == false )
            giveUpAfterFrames( step, AutomationFailureType::WaitTimeout, watchName, heldFrameCount, describeWait() );
        return false;
    }

    bool AutomationRunner::holdWhileWallWatchActive( const AutomationStep& step, string_view watchName )
    {
        // 벽시계 감시 값만 활동 수를 낸다(`SW_AUTOMATION_WALL_WATCH`) — 프레임 감시 값의 대기는 시한만 본다.
        const AutomationWatchRegistration* pRegistration = AutomationWatchRegistry::find( watchName );
        if ( pRegistration == nullptr || pRegistration->_pActivityFunction == nullptr )
            return true;
        const AutomationRunPolicy* pPolicy = loadRunPolicy( step );
        if ( pPolicy == nullptr )
            return false;
        const uint64   activity  = pRegistration->_pActivityFunction( findActiveObjectManager() );
        const Duration unchanged = _run._wallStallClock.advance( pRegistration->_pName, activity, readNowWithoutCompile() ); // 시한(`waitUntilReadyWithin`)과 같은 시계
        if ( unchanged < scaleWallTime( pPolicy->_stallWall ) )
            return true;
        StringBuilder<constant::buffer::kMax256> textBuilder;
        textBuilder.appendFormat( "WaitUntil stalled - %# made no progress (activity %#) for %# s", pRegistration->_pName, activity, static_cast<uint32>( unchanged.toSeconds() ) );
        giveUpWait( step, AutomationFailureType::WaitStalled, watchName, textBuilder.view() );
        return false;
    }

    bool AutomationRunner::canWaitWithoutDrawing( const AutomationStep& step ) const
    {
        const AutomationWatchRegistration* pRegistration = AutomationWatchRegistry::findRegistrationForStep( step );
        const bool                         bReadsState   = pRegistration != nullptr && AutomationWatchRegistration::needsDrawnFrame( pRegistration->_source ) == false;
        // 벽시계 실행(고정 델타 없음)에서 그리기를 건너뛰면 프레임 시간이 바뀌어 결과가 달라진다. 부하 측정은 그린 프레임의 시간을 잰다.
        const bool bWallClockOrLoad = DeterministicRunUtil::getRunPolicy().getFixedFrameDelta() <= Duration::zero() || isLoadMeasured();
        if ( bReadsState == false || bWallClockOrLoad )
            return false;
        return _scenario.needsDrawnFramesFrom( _run._nextStepIndex + 1 ) == false;
    }

    const AutomationRunPolicy* AutomationRunner::loadRunPolicy( const AutomationStep& step )
    {
        if ( _runPolicy.has_value() == false )
        {
            const expected<AutomationRunPolicy> runPolicy = AutomationRunPolicy::load();
            if ( runPolicy.has_value() == false )
            {
                finish( AutomationRunResult::failed( AutomationFailureType::LoadError, StringUtil::toString( runPolicy.error() ), step.describe() ) );
                return nullptr;
            }
            _runPolicy = *runPolicy;
        }
        return &*_runPolicy;
    }

    void AutomationRunner::giveUpWait( const AutomationStep& step, AutomationFailureType type, string_view target, string_view reason )
    {
        StringBuilder<constant::buffer::kMax256> repeatKey;
        repeatKey.appendFormat( "%# %#", step._type, target );
        _evaluator.addFailure( step, reason, type );
        _run._holdFrameCount = 0;
        _run.clearHeldStepState();
        _run.clearScreenshotStability();
        _renderStablePause.reset();
        finish( AutomationRunResult::failed( type, reason, step.describe() ).withRepeatKey( repeatKey.view() ) );
    }

    void AutomationRunner::giveUpAfterFrames( const AutomationStep& step, AutomationFailureType type, string_view target, uint32 frameCount, string_view waitingFor )
    {
        StringBuilder<constant::buffer::kMax512> reason;
        reason.appendFormat( "gave up after %# frame(s) waiting for %#", frameCount, waitingFor );
        giveUpWait( step, type, target, reason.view() );
    }

    uint32 AutomationRunner::convertToFrames( Duration gameTime ) const
    {
        return MathUtil::roundToInt<uint32>( gameTime.toSeconds() / static_cast<float64>( _scenario.getFixedDelta() ) );
    }

    AbsolutePath AutomationRunner::resolveOutputPath( string_view file ) const
    {
        return PathUtil::isAbsolutePath( file ) ? FileUtil::toDiskPath( file ) : _outputFolder.join( file );
    }

    void AutomationRunner::endRun()
    {
        if ( _bEnded == SW_TRUE )
            return;
        _bEnded       = SW_TRUE;
        _run._wallEnd = MonotonicClock::now();
        _run._pHeldStepState.reset(); // 붙잡힌 채 끝난 단계의 상태(요청한 씬 로드 …)를 이 실행과 함께 지운다(대기 함수 밖이라 바로 지운다)
        _run.clearHeldStepState();
        (void)restoreFilesNow(); // 쓰기 게이트를 놓기 전에 — 되돌리는 쓰기도 같은 규칙을 받는다. 못 쓴 파일은 오류로 남는다
        releaseWriteFilter();
        _hangWatchdog.stop();  // 정상 끝맺음이 보고를 쓴다 — 감시가 같은 보고를 덮거나 프로세스를 끝내지 못하게 먼저 내린다
        _virtualInput.reset(); // 이 실행이 부른 입력 재생(`bugreport.replay` …)도 함께 떨어진다
        if ( _bStarted == SW_TRUE )
            engine::EngineScopeUtil::getSubsystem<GameTimeScaleSubsystem>().unregisterStepHandler();
        _evaluator.stopLogCapture();
        if ( _runResult.has_value() == false )
            _runResult = AutomationRunResult::failed( AutomationFailureType::Assertion, "the run ended without a result", describeRunPosition() ); // 끝맺는 길은 모두 판정을 정한다 — 남은 틈을 통과로 두지 않는다
        // 시작한 시나리오는 결과와 상관없이 로그 게이트를 지난다 — 시작하지 못한 실행은 허용 목록도 로그 수집도 준비되지 않았다.
        string logAdvice;
        if ( _bStarted == SW_TRUE )
        {
            const optional<string> advice = _evaluator.applyLogCheck( getResult() );
            if ( advice.has_value() )
            {
                logAdvice  = *advice;
                _runResult = _runResult->concludeWithUnhandledLogs( _evaluator.getUnhandledLogs() );
            }
        }
        const AutomationRunResult& runResult = *_runResult;
        const AutomationResult     result    = runResult.getResult();
        if ( result == AutomationResult::Passed )
        {
            SW_LOG_INFO_ID( "Automation.PASSFrame", "[Scenario] PASS %# (%# frame(s))", _scenario.getName().c_str(), _run._frameIndex );
        }
        else if ( result == AutomationResult::Skipped && runResult.isSkippedByBuild() )
        {
            // 시나리오가 선언한 조건(이 빌드에 없는 모듈 · 빠진 개발 명령)이다 - 결함이 아니라 빌드 구성이다(언리얼 자동화의 조건부 제외와 같다).
            SW_LOG_INFO_ID( "Automation.SKIP", "[Scenario] SKIP %#: %#", _scenario.getName().c_str(), runResult.getReason().c_str() );
        }
        else if ( result == AutomationResult::Skipped )
        {
            SW_LOG_WARNING_ID( "Automation.SKIP", "[Scenario] SKIP %#: %#", _scenario.getName().c_str(), runResult.getReason().c_str() );
        }
        else
        {
            // 첫 줄은 판정 값 하나(`<종류> - <까닭>`)다 — 아래 줄은 그 밖의 실패와 처리 안내다.
            StringBuilder<constant::buffer::kMax1024> detail;
            detail.append( string_view{ runResult.describe() } );
            if ( runResult.getStepLocation().empty() == false )
                detail.appendFormat( " [%#]", runResult.getStepLocation() );
            for ( const string& failure : _evaluator.getFailures() )
            {
                if ( failure == runResult.getReason() )
                    continue;
                detail.appendFormat( "\n    %#", failure );
            }
            if ( logAdvice.empty() == false )
                detail.appendFormat( "\n    %#", logAdvice );
            // 진 실행의 처리하지 않은 줄은 `failures` 에 섞지 않고 보고의 `unhandledLogs` 에 둔다 — 로그에는 있다는 사실만 적는다.
            if ( result != AutomationResult::UnhandledLog && _evaluator.getUnhandledLogs().empty() == false )
                detail.appendFormat( "\n    (%# unhandled Warning/Error log line(s) also remain - see unhandledLogs in the report)", static_cast<uint32>( _evaluator.getUnhandledLogs().size() ) );
            SW_LOG_ERROR_ID( "Automation.Finished", "[Scenario] %# %# at frame %#: %#", EnumNameCache::getEnumName( result ), _scenario.getName().c_str(), _run._frameIndex, detail.c_str() );
        }
        // 결과마다 말씨가 다른 위 줄과 별개로, 시작 줄(`started after`)과 짝이 되는 같은 모양의 끝 줄을 남긴다(grep 한 번으로 시작 · 끝을 묶는다).
        SW_LOG_INFO_ID( "Automation.FinishedFrames", "[Scenario] %# finished %# frames %#", _scenario.getName().c_str(), EnumNameCache::getEnumName( result ), _run._frameIndex );
        SW_LOG_INFO_ID( "Automation.Timeline", "[Scenario] %# timeline: %#", _scenario.getName().c_str(), _wallProfile.describe().c_str() );
        // 배속을 받은 시나리오만 남긴다 — 판정이 1 배속(`-gv_scenarioTimeScale=1`)과 같은지 견줄 대상이다.
        if ( _run._packedStepCount > 0 )
        {
            SW_LOG_INFO_ID( "Automation.TimeScaleSteps", "[Scenario] %# 배속으로 게임 걸음 %# 개를 호스트 프레임 없이 돌았다 (gv_scenarioTimeScale %#)", _scenario.getName().c_str(), _run._packedStepCount,
                            static_cast<int32>( gv_scenarioTimeScale ) );
        }
        AutomationReportParams report{};
        report._scenarioName         = _scenario.getName();
        report._pResultName          = EnumNameCache::getEnumName( result );
        report._exitCode             = AutomationExitCodeUtil::getExitStatus( result );
        report._frameCount           = _run._frameIndex;
        report._pRunResult           = &runResult;
        report._pListFailure         = &_evaluator.getFailures();
        report._pListUpdatedGolden   = &_evaluator.getUpdatedGoldens();
        report._pListNearLimitGolden = &_evaluator.getNearLimitGoldens();
        report._pListGoldenSample    = &_evaluator.getGoldenSamples();
        report._pListUnhandledLog    = &_evaluator.getUnhandledLogs();
        report._pListAllowedLog      = &_evaluator.getAllowedLogIDs();
        report._pListMetric          = &_evaluator.getMetricLines();
        report._pListRecord          = &_evaluator.getRecords();
        // 실행 환경 — 이 보고만으로 어디서 어떻게 돌았고 어떻게 다시 돌리는지 알게 한다.
        const string   backendName    = findBackendName();
        const string   lastStep       = describeRunPosition();
        const string   reproduce      = makeReproduceCommand();
        const Duration wallTime       = _run._wallEnd.has_value() && *_run._wallEnd > _run._wallStart ? *_run._wallEnd - _run._wallStart : Duration::zero();
        report._backendName           = backendName;
        report._gameName              = _reproduceInput._game;
        report._startedAt             = _startedAt;
        report._startedUnixMs         = _startedUnixMs;
        report._wallMilliseconds      = static_cast<uint32>( wallTime.toMilliseconds() );
        report._wallLimitMilliseconds = static_cast<uint32>( _wallLimit.toMilliseconds() );
        report._lastStep              = lastStep;
        report._reproduce             = reproduce;
        report._outputFolder          = _outputFolder.str();
        report._pTimeline             = &_wallProfile;
        report.write( _reportPath );
        StringBuilder<constant::buffer::kMax64> endNote;
        endNote.appendFormat( "ended %#", EnumNameCache::getEnumName( result ) );
        updateCrashContext( endNote.view() );
    }
} // namespace sw
