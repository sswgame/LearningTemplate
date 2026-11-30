#include "pch.h"

#include "DevTools/Client/Automation/Runner/AutomationRunner.h"

#include "Core/Diagnostics/CrashHandler.h"
#include "Core/File/FileUtil.h"
#include "Core/Foundation/BuildConfig.h"
#include "Core/Foundation/Constants.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Process/Process.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/BusyTimeAccumulator.h"
#include "Core/Time/MonotonicClock.h"
#include "Core/Time/WallClock.h"

#include "DevTools/Client/Automation/Runner/AutomationExitCode.h"
#include "DevTools/Client/Automation/Runner/AutomationImage.h"
#include "DevTools/Client/Automation/Runner/AutomationRunTitleTracker.h"
#include "DevTools/Client/Automation/Runner/AutomationStepArgsUtil.h"
#include "DevTools/Client/Automation/Scenario/AutomationEnvironmentSteps.h"
#include "DevTools/Client/Automation/Scenario/AutomationScratchWorkspace.h"
#include "DevTools/Client/Automation/Scenario/AutomationStepValidation.h"
#include "DevTools/Profiling/FrameProfileSessionSubsystem.h"

#include "Engine/Automation/Scenario/AutomationCaptureUtil.h"
#include "Engine/Automation/Scenario/AutomationRunnerParams.h"
#include "Engine/Automation/Scenario/AutomationStepRegistry.h"
#include "Engine/Automation/Watch/AutomationWatchRegistry.h"
#include "Engine/Config/GameTimeScaleSubsystem.h"
#include "Engine/Console/DevCommandRegistrySubsystem.h"
#include "Engine/Foundation/DeterministicRunSubsystem.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Foundation/QuitRequestSubsystem.h"
#include "Engine/Graphics/RHI/RHI.h"
#include "Engine/Graphics/Shader/Compile/ShaderCacheSubsystem.h"
#include "Engine/Graphics/View/ScreenshotRequestQueueSubsystem.h"
#include "Engine/Graphics/View/SimulationOnlyFrameCounterSubsystem.h"
#include "Engine/Input/IInputDevice.h"
#include "Engine/Input/InputSubsystem.h"
#include "Engine/Input/RawInputEvent.h"
#include "Engine/Localization/LocalizationSubsystem.h"
#include "Engine/Module/ModuleLoaderSubsystem.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Reflection/EnumNameCache.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSubsystem.h"
#include "Engine/Window/GenericWindow.h"
#include "Engine/Window/MainWindowSubsystem.h"

// AutomationStepTimeline
namespace sw
{
    SW_TEST_GLOBAL_VARIABLE( float32, gv_scenarioWallScale, 1.0f, "시나리오 벽시계 시한의 배율 (소프트웨어 렌더러처럼 느린 기계는 키운다)" );

    AutomationStepTimeline::AutomationStepTimeline()
        : _listPendingScreenshot{}
        , _currentStepKind{}
        , _clockHolderName{}
        , _exitDeadlineSeconds{ 0.0 }
        , _expectedExitCode{ 0 }
        , _wallStartSeconds{ 0.0 }
        , _pCompileBusy{ nullptr }
        , _compileBusyAtStartNanoseconds{ 0 }
        , _wallEndSeconds{ 0.0 }
        , _lastFrameEndSeconds{ 0.0 }
        , _clockHoldStartSeconds{ 0.0 }
        , _nextStepIndex{ 0 }
        , _frameIndex{ 0 }
        , _currentStepNumber{ 0 }
        , _waitFrameCount{ 0 }
        , _screenshotRequestedCount{ 0 }
        , _screenshotCompletedCount{ 0 }
        , _advanceSimulationFrameCount{ 0 }
        , _bFinishWaiting{ SW_FALSE }
        , _bClockHeld{ SW_FALSE }
        , _bSimulationOnlyWait{ SW_FALSE }
        , _bDrawnProbe{ SW_FALSE }
        , _reserved{ 0 }
        , _assetStableFrameCount{ 0 }
        , _stableHoldFrame{ kNotStable }
        , _stabilityStallClock{}
        , _stabilityPresentedFrames{ 0 }
        , _historyRestartPresentedFrames{}
        , _pHeldStepState{}
        , _pHeldStateStep{ nullptr }
        , _holdFrameCount{ 0 }
        , _holdStartSeconds{ 0.0 }
        , _wallStallClock{}
        , _clockHoldFrameCount{ 0 }
        , _seenFrameCount{ 0 }
        , _waitReportedSeconds{ 0.0 }
        , _drawnProbeValue{}
        , _drawnProbeHeldFrames{ 0 }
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
} // namespace sw

namespace sw
{
    namespace
    {
        struct AutomationRunnerInternal
        {
            /**
             * @brief 이 실행의 산출물 폴더(`Saved/Automation/<시나리오>/<프로세스>`)입니다 — 사진 · 녹화가 여기 쌓인다.
             * @details 실행마다 새 폴더다 - 만들기가 곧 자리 잡기(`reserveUniquePath`)다. 예전에는 시나리오 이름만이라 나란히 도는 실행(백엔드 넷)이 같은 사진을 덮어썼고,
             *          그다음엔 프로세스 id 폴더를 그대로 써 Windows 가 다시 쓴 id 의 옛 산출물 위에 이어 썼다.
             */
            static AbsolutePath makeOutputDirectory( string_view scenarioName )
            {
                return FileUtil::reserveUniquePath( makeAutomationOutputFolderPath().join( scenarioName ).join( to_string( Process::getCurrentProcessID() ) ), {}, FileEntryKind::Directory );
            }

            /**
             * @brief 이 구성에 없는 단계가 들어 있는 시나리오면 그 첫 단계를 반환합니다. 개발 명령(`DevCommand`)은 Shipping 에서 빠집니다.
             * @details 그런 시나리오는 이 구성에서 돌 수 없을 뿐 틀린 것이 아니다. 읽기 오류(11)가 아니라 건너뜀(13)으로 처리한다
             *          (언리얼 자동화 테스트가 구성에 없는 문맥의 테스트를 목록에서 빼는 것과 같다).
             */
            static const AutomationStep* findStepMissingFromThisBuild( [[maybe_unused]] const AutomationScenario& scenario )
            {
#if !defined( SW_SHIPPING )
                return nullptr;
#else
                for ( const AutomationStep& step : scenario.getSteps() )
                {
                    if ( string_view{ step._kind } == AutomationEnvironmentSteps::kDevCommandKind )
                        return &step;
                }
                return nullptr;
#endif
            }

            /** @brief @p step 의 `watch` 가 렌더 결과를 따르는 감시 값(`AutomationReadSource::Render`)이면 true 입니다. 감시 값이 없거나 등록이 없는 이름(그 단계가 따로 진다)은 false 입니다. */
            static bool usesRenderWatch( const AutomationStep& step )
            {
                const string*                      pWatch        = step.findAttribute( "watch" );
                const AutomationWatchRegistration* pRegistration = pWatch != nullptr ? AutomationWatchRegistry::find( *pWatch ) : nullptr;
                return pRegistration != nullptr && pRegistration->_source == AutomationReadSource::Render;
            }

            /** @brief @p step 의 단계 구현이 렌더 결과를 읽으면(등록의 `AutomationReadSource::Render`) true 입니다. 등록이 없는 종류는 검사가 이미 거절했다 — false 입니다. */
            static bool isRenderStep( const AutomationStep& step )
            {
                const AutomationStepRegistration* pRegistration = AutomationStepRegistry::find( step._kind );
                return pRegistration != nullptr && pRegistration->_source == AutomationReadSource::Render;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    AutomationRunner::AutomationRunner( shared_ptr<AutomationLogPolicy> pLogPolicy )
        : _scenario{}
        , _inputScript{}
        , _startPause{}
        , _renderStablePause{}
        , _virtualInput{}
        , _evaluator{ std::move( pLogPolicy ) }
        , _run{}
        , _reportWriter{}
        , _wallProfile{}
        , _outputDirectory{}
        , _bStarted{ SW_FALSE }
        , _bEnded{ SW_FALSE }
        , _bHangWatchArmed{ SW_FALSE }
        , _reserved{ 0 }
        , _startedAt{}
        , _reproduceInput{}
        , _hangPayload{}
        , _hangWatchdog{}
        , _pObjectManagerOverride{ nullptr }
        , _pInputManager{ nullptr }
        , _startedUnixMs{ 0 }
        , _wallLimitSeconds{ AutomationScenario::kDefaultWallTimeoutSeconds }
        , _startScenePath{}
        , _startSceneLoad{}
        , _runResult{}
    {
    }

    // 로그 리스너 해제는 `_evaluator` 가 가진 `AutomationLogCapture` 의 소멸자가 맡는다.
    AutomationRunner::~AutomationRunner()
    {
        (void)restoreFilesNow(); // 끝맺지 못하고 사라지는 실행(행 감시 · 강제 종료 길)도 맡긴 파일을 되돌린다 — 못 쓴 파일은 쓰기가 오류로 남겼다
        releaseWriteFilter();
    }

    void AutomationRunner::holdGameTimeUntilStart()
    {
        if ( _startPause.isActive() == false )
            _startPause = engine::getSubsystem<GameTimeScaleSubsystem>().addPauseRequest( GamePauseReason::Host );
    }

    void AutomationRunner::holdGameTimeUntilRenderStable()
    {
        if ( _renderStablePause.isActive() == false )
            _renderStablePause = engine::getSubsystem<GameTimeScaleSubsystem>().addPauseRequest( GamePauseReason::Host );
    }

    void AutomationRunner::forwardPendingScreenshot()
    {
        ScreenshotRequestQueueSubsystem* const pMailbox = engine::findSubsystem<ScreenshotRequestQueueSubsystem>();
        if ( pMailbox == nullptr || pMailbox->isPacketSlotFree() == false )
            return;
        optional<PacketScreenshotRequest> request = _run.takePendingScreenshot();
        if ( request.has_value() == false )
            return;
        (void)pMailbox->putForNextPacket( std::move( *request ) ); // 칸이 비어 있음을 방금 봤다 — 같은 게임 스레드만 채우고 꺼낸다
        // 이번 프레임의 씬 틱은 멈춘 채 돌아 실은 패킷이 정착한 장면 그대로다. 다음 프레임부터 게임 시간이 흐른다.
        if ( _run.hasQueuedScreenshot() == false )
            _renderStablePause.reset();
    }

    void AutomationRunner::acquireWriteFilter()
    {
        if ( _writeFilterRegistration.isActive() )
            return;
        _writeFilterRegistration = AutomationScratchWorkspace::acquireWriteFilter();
    }

    void AutomationRunner::releaseWriteFilter()
    {
        _writeFilterRegistration.reset();
    }

    void AutomationRunner::startFromPath( const AssetID& assetID, const AbsolutePath& reportPath )
    {
        const string_view scenarioPath = assetID.view();
        markWallStart();
        _reportWriter.setReportPath( reportPath );
        if ( const expected<void> loaded = _scenario.loadFromPath( assetID ); loaded.has_value() == false )
        {
            StringBuilder<constant::buffer::kMax256> error;
            error.appendFormat( "%#: %#", loaded.error().message(), loaded.error().detail() );
            SW_LOG_ERROR_ID( "Automation.CouldNotLoad", "[Scenario] could not load '%#': %#", scenarioPath, error.view() );
            finish( AutomationRunResult::failed( AutomationFailureKind::LoadError, error.view(), {} ) );
            return;
        }
        _outputDirectory  = AutomationRunnerInternal::makeOutputDirectory( _scenario.getName() );
        _wallLimitSeconds = computeWallLimitSeconds( _scenario );
        if ( skipIfThisBuildCannotRun() || prepareScratchFolders() == false )
            return;
        SW_LOG_INFO_ID( "Automation.LoadedStepFixedDelta", "[Scenario] %# loaded from %# (%# step(s), fixed delta %#)", _scenario.getName().c_str(), string( scenarioPath ).c_str(),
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
        SceneSubsystem& sceneManager = engine::getSubsystem<SceneSubsystem>();
        if ( _startSceneLoad.isValid() == false )
        {
            const Scene* pActive = sceneManager.getActiveScene();
            if ( pActive == nullptr )
                return true; // 게임이 기동하며 연 씬이 아직 서는 중이다 — 선 뒤에 그 씬인지 본다
            if ( pActive->getSourcePath() == _startScenePath )
            {
                _startScenePath.clear();
                return false;
            }
            _startSceneLoad = sceneManager.requestLoadFuture( _startScenePath, SceneLoadKind::Travel );
            if ( _startSceneLoad.isValid() == false )
            {
                StringBuilder<constant::buffer::kMax256> reason;
                reason.appendFormat( "the start scene '%#' could not be requested", _startScenePath );
                finish( AutomationRunResult::failed( AutomationFailureKind::LoadError, reason.view(), {} ) );
                return true;
            }
            SW_LOG_INFO_ID( "Automation.OpeningStartScene", "[Scenario] %#: opening the start scene %#", _scenario.getName().c_str(), _startScenePath.c_str() );
            return true;
        }
        if ( _startSceneLoad.isReady() == false )
            return true;
        const Scene* const pLoaded = sceneManager.resolveScene( _startSceneLoad.get() );
        if ( pLoaded == nullptr )
        {
            StringBuilder<constant::buffer::kMax256> reason;
            reason.appendFormat( "the start scene '%#' failed to load (see the log)", _startScenePath );
            finish( AutomationRunResult::failed( AutomationFailureKind::LoadError, reason.view(), {} ) );
            return true;
        }
        if ( sceneManager.getActiveScene() != pLoaded )
            return true; // 전환이 끝나기를 기다린다
        _startScenePath.clear();
        return false;
    }

    bool AutomationRunner::startFromText( string_view xmlText, const AbsolutePath& reportPath )
    {
        markWallStart();
        _reportWriter.setReportPath( reportPath );
        if ( const expected<void> parsed = _scenario.parse( xmlText, "<text>" ); parsed.has_value() == false )
        {
            StringBuilder<constant::buffer::kMax256> reason;
            reason.appendFormat( "%#: %#", parsed.error().message(), parsed.error().detail() );
            finish( AutomationRunResult::failed( AutomationFailureKind::LoadError, reason.view(), {} ) );
            return false;
        }
        _outputDirectory  = AutomationRunnerInternal::makeOutputDirectory( _scenario.getName() );
        _wallLimitSeconds = computeWallLimitSeconds( _scenario );
        const bool bReady = skipIfThisBuildCannotRun() == false && prepareScratchFolders();
        if ( bReady )
        {
            _evaluator.startLogCapture(); // 시작을 기다리는 동안(시작 씬 로드)의 줄도 이 시나리오의 것이다
            startHangWatchdog();
        }
        return bReady;
    }

    bool AutomationRunner::prepareScratchFolders()
    {
        // 사본 id 는 시나리오가 적은 그대로다 — 작업 도메인이 이 프로세스의 실행 뿌리 아래라(`AssetPaths::getScratchFolderPath`) 나란히 도는 App 과 겹치지 않는다.
        _scenario.bindOutputDirectory( _outputDirectory.str() ); // `{out}` — 산출물 폴더도 프로세스마다다(두 시작 길 모두 여기를 지난다)
        for ( const AutomationScratchFolder& folder : _scenario.getTestOptions()._listScratchFolder )
        {
            const expected<void> prepared = AutomationScratchWorkspace::prepare( folder );
            if ( prepared.has_value() == false )
            {
                StringBuilder<constant::buffer::kMax256> error;
                error.appendFormat( "%#: %#", prepared.error().message(), prepared.error().detail() );
                SW_LOG_ERROR_ID( "Automation.ScratchFolderCouldNot", "[Scenario] %#: scratch folder %# could not be prepared: %#", _scenario.getName().c_str(), folder._scratchID.c_str(), error.view() );
                finish( AutomationRunResult::failed( AutomationFailureKind::LoadError, error.view(), {} ) );
                return false;
            }
            SW_LOG_INFO_ID( "Automation.CopiedFreshRun", "[Scenario] %#: %# copied to %# (fresh for this run)", _scenario.getName().c_str(), folder._sourceID.c_str(), folder._scratchID.c_str() );
        }
        acquireWriteFilter(); // 사본을 만든 뒤부터 `scratch/` 밖의 에셋 원본 쓰기를 오류로 만든다
        return true;
    }

    bool AutomationRunner::skipIfThisBuildCannotRun()
    {
        // 키트 · 에디터 확장에 기대는 시나리오는 그 모듈이 없는 빌드(그 키트를 쓰지 않는 활성 게임)에서 건너뛴다 — 단계 검사가 "없는 감시 값" 으로 읽기 오류를 내기 전에 본다.
        const ModuleLoaderSubsystem* const pModuleLoader = engine::findSubsystem<ModuleLoaderSubsystem>(); // 선택: 호스트 없는 하니스(단위 테스트)에는 없다 — 그때는 모듈 선언을 건너뜀으로 본다
        for ( const string& moduleName : _scenario.getTestOptions()._listRequiredModule )
        {
            if ( pModuleLoader != nullptr && pModuleLoader->isModuleActive( moduleName ) )
                continue;
            StringBuilder<constant::buffer::kMax256> reason;
            reason.appendFormat( "requiresModule: %# is not loaded in this build", moduleName );
            finish( AutomationRunResult::skipped( reason.view(), true ) );
            return true;
        }
        const AutomationStep* pMissingStep = AutomationRunnerInternal::findStepMissingFromThisBuild( _scenario );
        if ( pMissingStep == nullptr )
            return false;
        StringBuilder<constant::buffer::kMax256> reason;
        reason.appendFormat( "%#: dev commands are compiled out of this build", pMissingStep->describe() );
        finish( AutomationRunResult::skipped( reason.view(), true ) );
        return true;
    }

    void AutomationRunner::storeText( string_view name, string text )
    {
        _storedText.set( name, std::move( text ) );
    }

    const string* AutomationRunner::findStoredText( string_view name ) const
    {
        return _storedText.find( name );
    }

    void AutomationRunner::restoreFileAtEnd( const AbsolutePath& absolutePath, string originalText )
    {
        for ( const std::pair<AbsolutePath, string>& entry : _listFileRestore )
        {
            if ( PathText::isSameDiskPath( entry.first.str(), absolutePath.str() ) )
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
        if ( _pObjectManagerOverride != nullptr )
            return _pObjectManagerOverride;
        return engine::findActiveObjectManager();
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
            // 씬 플레이 중이란 활성 씬이 플레이를 시작했고 시작 차단 조건이 모두 풀렸다는 뜻이다(UI 의 로딩 화면은 게임 입력을 막으므로, 그동안 넣은 입력은 폰에 닿지 않는다).
            // `Immediately` 는 씬이 플레이 중일 필요만 없앤다 — 차단 조건(로딩 화면 · 감시 울타리)은 어느 시작 조건이든 풀려야 시작한다.
            const GameObjectManager* pManager    = findActiveObjectManager();
            const bool               bBlocked    = AutomationBlocker::isStartBlocked();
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
            const bool bForegroundMissing = _scenario.getTestOptions()._bRequiresForeground && bringToForeground() == false;
            // 앞 시나리오(체인)가 남긴 백그라운드 작업이 끝나야 시작한다 — 그 결과 줄이 이 시나리오 창에 떨어지지 않게. 시작 시한은 세지 않는다(벽시계 시한이 본다).
            if ( holdClockForBackgroundJobs( input ) )
                return;
            // 시작 씬이 서기 전에는 시작 조건(씬 플레이)을 보지 않는다 — 앞 단계의 씬이 플레이 중이어도 그 씬으로 시작하지 않게.
            if ( holdForStartScene() )
            {
                if ( isActive() && ++_run._waitFrameCount > _scenario.getStartTimeoutFrames() )
                    finish( AutomationRunResult::failed( AutomationFailureKind::WaitTimeout, "the start scene did not become active within startTimeoutFrames", {} ) );
                return;
            }
            if ( bReady == false || bForegroundMissing )
            {
                if ( ++_run._waitFrameCount <= _scenario.getStartTimeoutFrames() )
                    return;
                if ( bReady )
                    finish( AutomationRunResult::skipped( "the window could not become the foreground window in this session", false ) );
                else if ( bBlocked )
                    finish( AutomationRunResult::failed( AutomationFailureKind::WaitTimeout, "a start blocker (loading screen, content watch fence) never cleared within startTimeoutFrames", {} ) );
                else
                    finish( AutomationRunResult::failed( AutomationFailureKind::WaitTimeout, "the start condition never became true", {} ) );
                return;
            }
            _pInputManager                        = &input;
            const expected<void, string> prepared = prepare();
            if ( prepared.has_value() == false )
            {
                finish( AutomationRunResult::failed( AutomationFailureKind::LoadError, prepared.error(), {} ) );
                return;
            }
            _bStarted = SW_TRUE;
            _startPause.reset(); // 시작 프레임부터 게임 시간이 흐른다
            // 상한을 다시 구한다 — 에디터 단계(CaptureEditorUI …)는 에디터 모듈이 실리며 등록돼, 시나리오를 읽던 때의 계산에는 그 단계 예산이 빠져 150 초로 남았다.
            // 행 감시도 같은 상한을 본다 — 바꿨으면 새 상한으로 다시 건다(옛 상한의 감시가 실행기보다 먼저 프로세스를 끝냈다).
            const float32 limitAtStart = computeWallLimitSeconds( _scenario );
            if ( limitAtStart != _wallLimitSeconds )
            {
                _wallLimitSeconds = limitAtStart;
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
            if ( GenericWindow* const pWindow = MainWindowSubsystem::findMainWindow(); pWindow != nullptr )
                (void)pWindow->requestInputFocus(); // 청하지 않는 창 시스템(Windows · Wayland · 웹)은 OS 가 초점을 맡는다
            SW_LOG_INFO_ID( "Automation.StartedAfterFrame", "[Scenario] %# started after %# frame(s)", _scenario.getName().c_str(), _run._waitFrameCount );
            updateCrashContext( "started" );
            startLoadWindow();
        }
        else if ( holdClockForBackgroundJobs( input ) || holdClockForScreenshot( input ) )
        {
            return; // 이 프레임은 단계를 돌리지 않는다(`onFrameEnd` 도 `_run._bClockHeld` 를 본다)
        }
        _evaluator.setFrameIndex( _run._frameIndex );
        if ( _run._holdFrameCount == 0 )
        {
            if ( const uint32 advanceFrames = _scenario.findAdvanceSimulationFramesStartingAt( _run._frameIndex ); advanceFrames > 0 )
                advanceSimulation( advanceFrames );
        }
        // 액션 계층 단계(레지스트리의 `_bBeforeInput`)는 그 프레임의 입력 재생과 게임 틱 전에 넣는다.
        const vector<AutomationStep>& listStep = _scenario.getSteps();
        for ( size_t stepIndex = _run._nextStepIndex; stepIndex < listStep.size() && listStep[stepIndex]._frameIndex == _run._frameIndex; ++stepIndex )
        {
            const AutomationStepRegistration* pRegistration    = AutomationStepRegistry::find( listStep[stepIndex]._kind );
            const bool                        bRunsBeforeInput = pRegistration != nullptr && pRegistration->_bBeforeInput && pRegistration->_pRun != nullptr;
            if ( bRunsBeforeInput && pRegistration->_pRun( *this, listStep[stepIndex] ) == false )
                finish( AutomationRunResult::failed( AutomationFailureKind::LoadError, "the step could not run", listStep[stepIndex].describe() ) );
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
        // 차례를 묻는 단계(`_pHold`)는 렌더 스레드가 올린 값(정착 조건 · 남은 PSO · 감시 값)으로 정한다 — 방금 제출한 패킷까지 그린 값을 읽어야 놓는 프레임이 실행마다 같다.
        const vector<AutomationStep>& listStep = _scenario.getSteps();
        for ( size_t stepIndex = _run._nextStepIndex; stepIndex < listStep.size() && listStep[stepIndex]._frameIndex <= _run._frameIndex; ++stepIndex )
        {
            const AutomationStepRegistration* pRegistration = AutomationStepRegistry::find( listStep[stepIndex]._kind );
            if ( pRegistration != nullptr && pRegistration->_pHold != nullptr )
                return true;
        }
        return false;
    }

    AutomationResult AutomationRunner::onFrameEnd( InputSubsystem& input )
    {
        // 붙잡힌 프레임도 센다 — 시계를 붙잡는 동안에도 크래시 자리와 벽시계 감시가 갱신돼야 한다.
        ++_run._seenFrameCount;
        _frameStats.onFrameEnd(); // 벤치마크 구간이면 이 프레임의 벽시계 시간을 쌓는다
        const size_t stepIndexBefore = _run._nextStepIndex;
        finishIfWallClockExceeded();
        const bool bRefreshCrashContext = _bStarted == SW_TRUE && isActive() && _run._seenFrameCount % AutomationRunTitleInput::kTitleRefreshFrames == 0;
        if ( bRefreshCrashContext )
            updateCrashContext();
        const bool bRunsSteps = isActive() && _bStarted == SW_TRUE && _run._bClockHeld == SW_FALSE; // 시계 잡기 조건이 붙잡은 프레임은 단계를 돌리지 않는다
        if ( bRunsSteps )
        {
            _evaluator.sampleWatches( *this );
            const vector<AutomationStep>& listStep = _scenario.getSteps();
            // `<=` 이므로 스크린샷을 기다리느라 밀린 단계는 다음 프레임에 이어서 돈다.
            while ( true )
            {
                const bool bNextStepDue = _run._nextStepIndex < listStep.size() && listStep[_run._nextStepIndex]._frameIndex <= _run._frameIndex && isActive();
                if ( bNextStepDue == false )
                    break;
                const AutomationStep&             step          = listStep[_run._nextStepIndex];
                const AutomationStepRegistration* pRegistration = AutomationStepRegistry::find( step._kind );
                const AutomationStepHold          hold          = pRegistration != nullptr && pRegistration->_pHold != nullptr ? pRegistration->_pHold( *this, step, input )
                                                                                                                               : AutomationStepHold::Run;
                if ( hold == AutomationStepHold::Hold )
                {
                    // 붙잡은 단계가 지금 자리다 — 시한 초과 줄 · 크래시 문맥이 앞서 돈 단계가 아니라 기다리는 단계를 가리키게 한다.
                    _run._currentStepKind   = step._kind;
                    _run._currentStepNumber = step._orderInFile;
                    break;
                }
                ++_run._nextStepIndex;
                _wallProfile.closeWait( step._kind, step._orderInFile, _run._frameIndex ); // 앞서 쌓인 고정 대기 · 조건 대기를 이 단계 앞의 대기로 닫는다
                if ( hold == AutomationStepHold::Skip )
                    continue;
                // 등록이 없으면 검사 뒤에 그 단계를 등록한 모듈이 내려갔다(핫 리로드). 실행 함수가 없는 단계(입력)는 준비에서 이미 끝났다.
                const bool   bRunsNow        = pRegistration != nullptr && pRegistration->_bBeforeInput == false && pRegistration->_pRun != nullptr;
                const uint32 requestedBefore = _run._screenshotRequestedCount;
                // 단계 전환 한 줄: 실행 함수가 있는 단계만 남긴다(입력 단계는 가상 입력으로 한꺼번에 넘어가 프레임마다 수십 줄이 되므로 뺀다).
                const bool bHasRunFunction = pRegistration != nullptr && pRegistration->_pRun != nullptr;
                if ( bHasRunFunction )
                {
                    _run._currentStepKind   = step._kind;
                    _run._currentStepNumber = step._orderInFile;
                    const string stepLine   = AutomationRunTitleInput::makeStepLogLine( _scenario.getName(), _run._currentStepNumber, _run._currentStepKind, _run._frameIndex );
                    SW_LOG_INFO_ID( "Automation.Step", "%#", stepLine.c_str() );
                    engine::getSubsystem<CrashHandler>().addBreadcrumb( stepLine ); // 크래시 보고에 최근 단계 전환이 남는다
                    updateCrashContext();
                }
                if ( pRegistration == nullptr || ( bRunsNow && pRegistration->_pRun( *this, step ) == false ) )
                    finish( AutomationRunResult::failed( AutomationFailureKind::LoadError, "the step could not run", step.describe() ) );
                // 사진은 다음 렌더 패킷이 찍는다 — 같은 프레임에 뒤 단계가 돌면 그 변화가 사진에 들어간다. 사진을 요청한 프레임은 여기서 닫고 뒤 단계는 다음 프레임에 돈다.
                if ( _run._screenshotRequestedCount != requestedBefore )
                    break;
            }
            const bool bExitDeadlineExceeded = isActive() && _run._exitDeadlineSeconds > 0.0 &&
                                               _run._exitDeadlineSeconds < MonotonicClock::nowSeconds();
            if ( bExitDeadlineExceeded )
                finish( AutomationRunResult::failed( AutomationFailureKind::Assertion, "the window was asked to close but the loop kept running past ExpectExitWithin", {} ) );
            // 단계 시점(`_frameIndex`)은 붙잡은 프레임(`WaitUntil` · 입력 대상 자리 잡기 · 씬 로드 …)에 서 있다(뒤 단계가 그만큼 밀린다). 프레임 시한도 이 축으로 본다 —
            // 붙잡기마다 제 시한(`holdUntilReady` 의 `timeoutFrames`)이 있어 늦게 선 조건은 그 단계의 이름으로 지고, 바깥 시한은 시나리오에 적은 프레임(고정 대기 · 단계)만의 예산이다.
            // 예전에는 붙잡힌 프레임까지 세어, 대기 시한의 합보다 작게 잡은 바깥 시한(45 편)이 늦게 선 조건을 "timeoutFrames reached" 로만 지게 했다.
            // 언리얼 latent 명령 · 유니티 WaitUntil 도 대기마다 제 시한이고, 전체를 묶는 것은 벽시계(언리얼 Functional Test 의 TimeLimit, 여기서는 `wallTimeoutSeconds`)다.
            // 시나리오 끝(`<Pass/>`)이 뒤의 일(캡처 파일 쓰기)을 기다리는 프레임은 세지 않는다 - 단계는 이미 다 돌았고 그 대기는 따로 묶인다.
            const bool bScenarioClockRuns = isActive() && _run._bFinishWaiting == false && _run._holdFrameCount == 0;
            if ( bScenarioClockRuns )
                ++_run._frameIndex;
            // 창 닫기를 기다리는 동안은 프레임 시한을 보지 않는다(벽시계 시한이 본다). 부하 시나리오는 측정 창이 끝을 정하므로(아래) 벽시계 시한 · 행 감시만 본다.
            const bool bLoad                = _scenario.getTestOptions()._load._bDeclared;
            const bool bFrameTimeoutReached = isActive() && _run._exitDeadlineSeconds <= 0.0 && bLoad == false && _run._frameIndex > _scenario.getTimeoutFrames();
            if ( bFrameTimeoutReached )
                finish( AutomationRunResult::failed( AutomationFailureKind::WaitTimeout, "timeoutFrames reached without <Pass/>", {} ) );
            // 부하 시나리오의 끝 — 측정 창이 닫혔고(보고를 냈다) 단계가 다 돌았다. 어느 쪽이 먼저 끝나도 된다(창이 먼저면 남은 대기는 제 시한이 묶는다).
            // 창이 닫히지 않거나(`-gv_profileFrames` 를 함께 줬다) 판정이 멈추면 다른 시나리오와 같은 벽시계 시한 · 행 감시가 끝낸다(측정 창 길이는 상한에 든다 — `computeWallLimitSeconds`).
            const FrameProfileSessionSubsystem* const pProfileSession = bLoad ? engine::findSubsystem<FrameProfileSessionSubsystem>() : nullptr;
            const bool                                bLoadMeasured   = pProfileSession != nullptr && pProfileSession->isCompleted();
            if ( isActive() && bLoadMeasured && _run._nextStepIndex >= listStep.size() )
                finish( AutomationRunResult::passed() );
        }
        if ( _bEnded == SW_FALSE )
        {
            recordTimelineFrame( stepIndexBefore );
            reportOngoingWait();
        }
        if ( isActive() == false )
            endRun();
        return getResult();
    }

    void AutomationRunner::startLoadWindow()
    {
        const AutomationLoad& load = _scenario.getTestOptions()._load;
        if ( load._bDeclared == false )
            return;
        // 측정 창은 시나리오가 시작한 프레임부터다(로딩을 빼고 측정한다 — `FrameProfileSessionSubsystem` 이 늦게 건 목표를 읽는다). 끝은 실행기가 정한다: 측정 창(벽시계)과
        // 판정 단계(시뮬레이션 시계)가 둘 다 끝나야 통과다. 예전에는 측정 보고가 종료를 요청해, 부하에 느려진 실행은 판정이 돌기 전에 창이 닫혀 졌다.
        FrameProfileSessionSubsystem* const pProfileSession = engine::findSubsystem<FrameProfileSessionSubsystem>();
        if ( pProfileSession == nullptr )
        {
            finish( AutomationRunResult::failed( AutomationFailureKind::LoadError, "<Load> needs the frame profile session (DevTools host did not register it)", {} ) );
            return;
        }
        pProfileSession->setExitOnCompletion( false );
        const int32 seconds = static_cast<int32>( MathUtil::ceil( load._durationSeconds ) );
        if ( engine::getSubsystem<GlobalVariableManager>().setValueFromString( "gv_profileSeconds", to_string( seconds ) ) == false )
        {
            finish( AutomationRunResult::failed( AutomationFailureKind::LoadError, "<Load> could not set gv_profileSeconds (a build without the frame profiler?)", {} ) );
            return;
        }
        // 측정 창의 기계 판독 보고(`profile.report.json`)를 산출물 폴더에 — 기준선과 견주는 스크립트가 로그 글 대신 칸으로 읽는다. 명령줄로 경로를 이미 줬으면 그것을 둔다.
        GlobalVariableManager&    variables        = engine::getSubsystem<GlobalVariableManager>();
        const GlobalVariableInfo* pReportPath      = variables.findVariable( "gv_profileReportPath" );
        const bool                bReportPathGiven = pReportPath != nullptr && pReportPath->getValueAsString().empty() == false;
        if ( bReportPathGiven == false && variables.setValueFromString( "gv_profileReportPath", _outputDirectory.join( "profile.report.json" ).str() ) == false )
        {
            finish( AutomationRunResult::failed( AutomationFailureKind::LoadError, "<Load> could not set gv_profileReportPath", {} ) );
            return;
        }
        SW_LOG_INFO_ID( "Automation.LoadWindowClientsMeshes", "[Scenario] load window %# s (clients %#, meshes %#, movers %#, network '%#')", seconds, load._clientCount, load._meshCount, load._moverCount,
                        load._network.c_str() );
    }

    void AutomationRunner::markWallStart()
    {
        _run._wallStartSeconds    = MonotonicClock::nowSeconds();
        _run._lastFrameEndSeconds = _run._wallStartSeconds;
        // 셰이더 컴파일(빈 캐시의 첫 실행)은 일하는 시간이다 — 시한에 세지 않는다(언리얼 자동화도 셰이더 컴파일을 기다린다). 행 감시도 같은 값을 뺀다.
        const ShaderCacheSubsystem* const pShaderCache = engine::findSubsystem<ShaderCacheSubsystem>();
        _run._pCompileBusy                             = pShaderCache != nullptr ? &pShaderCache->getCompileBusyTimeAccumulator() : nullptr;
        _run._compileBusyAtStartNanoseconds            = _run._pCompileBusy != nullptr ? _run._pCompileBusy->getBusyNanoseconds( MonotonicClock::nowNanoseconds() ) : 0;
        _startedUnixMs                                 = WallClock::nowUnixMilliseconds().count();
        LocalCalendarTime calendar{};
        if ( WallClock::toLocalCalendar( _startedUnixMs / 1000, calendar ) == false )
            return; // 달력으로 못 바꾸는 플랫폼이면 지역 시각 글은 비운다(유닉스 밀리초는 남는다)
        StringBuilder<constant::buffer::kMax64> text;
        text.appendFormat( "%04d-%02d-%02d %02d:%02d:%02d", calendar._year, calendar._month, calendar._day, calendar._hour, calendar._minute, calendar._second );
        _startedAt = text.c_str();
    }

    void AutomationRunner::recordTimelineFrame( size_t stepIndexBefore )
    {
        AutomationFrameKind kind = AutomationFrameKind::Start;
        if ( _bStarted == SW_TRUE )
        {
            const bool                                       bStepRan        = _run._nextStepIndex != stepIndexBefore;
            const SimulationOnlyFrameCounterSubsystem* const pSimulationOnly = engine::findSubsystem<SimulationOnlyFrameCounterSubsystem>();
            // 그리지 않고 진행한 프레임은 따로 센다 — 고정 대기를 얼마나 줄였는지 보고(`timeline` 의 simulationOnly)에 남는다.
            if ( pSimulationOnly != nullptr && pSimulationOnly->wasLastFrameSimulationOnly() )
                kind = AutomationFrameKind::SimulationOnly;
            else if ( _run._bClockHeld == SW_TRUE )
                kind = AutomationFrameKind::BackgroundHold;
            else if ( _run._holdFrameCount > 0 )
                kind = AutomationFrameKind::ConditionHold;
            else
                kind = bStepRan ? AutomationFrameKind::StepRan : AutomationFrameKind::ScheduledWait;
        }
        const float64 nowSeconds = MonotonicClock::nowSeconds();
        _wallProfile.recordFrame( kind, nowSeconds - _run._lastFrameEndSeconds );
        if ( kind == AutomationFrameKind::StepRan )
            _wallProfile.recordStepFrame( _run._currentStepKind, nowSeconds - _run._lastFrameEndSeconds );
        _run._lastFrameEndSeconds = nowSeconds;
    }

    void AutomationRunner::advanceSimulation( uint32 frameCount )
    {
        // 그리지 않고 고정 걸음만 진행한다 — 결과(게임 상태)는 그리며 진행한 것과 같아야 한다(`game.playground.advancesimulation` 이 두 길의 변환 해시를 견준다).
        // 마지막 몇 프레임은 그린다 — 렌더 프레임에 묶인 기록(TAA · 노출 적응 · GPU 입자)이 사진 전에 자리 잡게. 수는 정책 파일의 칸이고 없으면 멈춘다(기본값이 없다).
        const expected<AutomationGoldenPolicy>& policy = _evaluator.getGoldenPolicy();
        if ( policy.has_value() == false )
        {
            StringBuilder<constant::buffer::kMax256> reason;
            reason.appendFormat( "<AdvanceSimulation> needs _advanceDrawnFrames from the golden policy: %#", AutomationStep::describeReason( policy.error() ) );
            finish( AutomationRunResult::failed( AutomationFailureKind::LoadError, reason.view(), {} ) );
            return;
        }
        if ( frameCount <= policy->_advanceDrawnFrames )
            return; // 모두 그린다
        frameCount -= policy->_advanceDrawnFrames;
        const Duration                             fixedFrameDelta = FrameTimeMode::current().getFixedFrameDelta();
        SimulationOnlyFrameCounterSubsystem* const pQueue          = engine::findSubsystem<SimulationOnlyFrameCounterSubsystem>(); // 클라이언트 호스트 전용 서비스(HostOnly)다 — 없으면 이 단계를 받을 수 없다
        if ( pQueue == nullptr || pQueue->request( frameCount, fixedFrameDelta ) == false )
        {
            finish( AutomationRunResult::failed( AutomationFailureKind::Assertion, "<AdvanceSimulation> could not hand its frames to the simulation-only frame queue", {} ) );
            return;
        }
        _run._advanceSimulationFrameCount += frameCount;
    }

    void AutomationRunner::reportOngoingWait()
    {
        // 시계 잡기 조건이 붙잡은 대기만 시작 시각이 있다. 사진을 패킷에 싣는 한 프레임(`holdClockForScreenshot`)은 시각을 적지 않아 보고하지 않는다.
        const bool bClockHeld = _run._bClockHeld == SW_TRUE && _run._clockHoldFrameCount > 0;
        if ( bClockHeld == false && _run._holdFrameCount == 0 )
        {
            _run._waitReportedSeconds = 0.0;
            return;
        }
        const float64 nowSeconds   = readNowSecondsWithoutCompile();
        const float64 startSeconds = bClockHeld ? _run._clockHoldStartSeconds : _run._holdStartSeconds;
        const float64 dueSeconds   = _run._waitReportedSeconds == 0.0 ? startSeconds + AutomationTimeLimits::kWaitReportFirstSeconds
                                                                      : _run._waitReportedSeconds + AutomationTimeLimits::kWaitReportIntervalSeconds;
        if ( nowSeconds < dueSeconds )
            return;
        _run._waitReportedSeconds  = nowSeconds;
        const uint32 waitedSeconds = static_cast<uint32>( nowSeconds - startSeconds );
        if ( bClockHeld )
            SW_LOG_INFO_ID( "Automation.StillWaiting", "[Scenario] %# has held the clock for %# s (%# frame(s)) - active blockers: %#", _run._clockHolderName.c_str(), waitedSeconds,
                            _run._clockHoldFrameCount, AutomationBlocker::describeActiveBlockers().c_str() );
        else
            SW_LOG_INFO_ID( "Automation.StillWaiting", "[Scenario] step %# %# has waited %# s (%# frame(s)) for %# - active blockers: %#", _run._currentStepNumber,
                            _run._currentStepKind.c_str(), waitedSeconds, _run._holdFrameCount, _run._waitingFor.c_str(), AutomationBlocker::describeActiveBlockers().c_str() );
    }

    float32 AutomationRunner::computeWallLimitSeconds( const AutomationScenario& scenario )
    {
        // 단계 하나가 몇 초씩 드는 종류(백엔드 교체 — 디바이스 · 모듈 · 씬을 다시 세운다)는 그 수만큼 상한을 늘린다. 고정 상한이면 교체가 많은 시나리오만
        // 부하가 걸린 기계에서 넘었고, 숫자를 올리면 교체가 없는 시나리오의 행 감지까지 늦어진다(언리얼 Gauntlet 도 테스트마다 MaxDuration 을 따로 둔다).
        // 조건 대기(`timeoutFrames` · `timeoutSeconds`)는 제 시한이 판정한다 — 그 시한만큼(시뮬레이션 초, 실시간 이상으로 도는 기준)을 더해 바깥 그물이 먼저 끝내지 않게 한다.
        // 더하지 않으면 정당하게 긴 대기(게임 상태를 기다리는 시나리오)가 부하 걸린 기계에서 "wall-clock limit" 으로만 졌다(프레임 시한의 "바깥 < 안쪽 대기 합" 과 같은 모양).
        float32 limitSeconds = scenario.getWallTimeoutSeconds();
        // 부하 시나리오의 측정 창(워밍업 포함)도 같은 상한에 든다 — 예전에는 따로 둔 배율 없는 그물이 프레임 끝에서만 봐서, 게임 스레드가 측정 뒤 대기에서 멈추면 행 감시 없이 ctest 시한까지 갔다.
        const AutomationLoad& load = scenario.getTestOptions()._load;
        if ( load._bDeclared )
            limitSeconds += static_cast<float32>( 2.0 * static_cast<float64>( MathUtil::ceil( load._durationSeconds ) ) + AutomationTimeLimits::kLoadDeadlineSlackSeconds );
        for ( const AutomationStep& step : scenario.getSteps() )
        {
            const AutomationStepRegistration* pRegistration = AutomationStepRegistry::find( step._kind );
            if ( pRegistration != nullptr )
                limitSeconds += pRegistration->_wallSeconds;
            // 사진 앞 렌더 정착(`stability="Render"`, 기본)은 제 벽시계 상한을 든다 — 옛 사진 앞 정착 대기(`<WaitUntil … timeoutWallSeconds="30">`)가 더하던 몫이다.
            // 종류 이름을 보는 자리는 여기 하나다(등록의 고정 몫 `withWallBudget` 이면 정착을 기다리지 않는 사진 수십 장이 프로세스 시한을 넘겼다).
            // 속성 글은 열거로 읽어 견준다(글로 견주면 철자가 `Render` 와 다른 비교 하나가 정착 몫을 빠뜨렸다). 기본값은 인자 구조체의 것 하나다.
            // 읽지 못한 값은 시작 때 검사가 읽기 오류로 멈춘다 — 여기서는 로그 없이 넘긴다(`tryParseEnum`).
            const string*                                 pStability = step.findAttribute( "stability" );
            const optional<AutomationScreenshotStability> stability =
                pStability != nullptr ? tryParseEnum<AutomationScreenshotStability>( *pStability ) : optional<AutomationScreenshotStability>{ AutomationScreenshotParams{}._stability };
            if ( string_view{ step._kind } == "Screenshot" && stability == AutomationScreenshotStability::Render )
                limitSeconds += AutomationTimeLimits::kMaxRenderStableWallSeconds;
            const bool bDeclaresWait = step.findAttribute( "timeoutFrames" ) != nullptr || step.findAttribute( "timeoutSeconds" ) != nullptr ||
                                       step.findAttribute( "timeoutWallSeconds" ) != nullptr;
            const expected<AutomationStepArgsUtil::WaitTimeoutArgs> timeout =
                bDeclaresWait ? AutomationStepArgsUtil::parseWaitTimeout( step ) : expected<AutomationStepArgsUtil::WaitTimeoutArgs>( unexpected( Error{ ErrorKind::NotFound, "declares no wait" } ) );
            if ( timeout.has_value() ) // 틀린 시한은 시작 때 검사가 읽기 오류로 멈춘다 — 여기서는 더하지 않는다
                limitSeconds += timeout->_bWallSeconds ? timeout->_timeoutWallSeconds
                              : timeout->_bSeconds     ? timeout->_timeoutSeconds
                                                       : static_cast<float32>( timeout->_timeoutFrames ) * scenario.getFixedDelta();
        }
        return static_cast<float32>( scaleWallSeconds( limitSeconds ) ); // 기계가 느린 만큼(소프트웨어 렌더러) 데이터로 늘린다 — 시나리오마다 시한을 고치지 않는다
    }

    float64 AutomationRunner::scaleWallSeconds( float32 seconds )
    {
        return static_cast<float64>( seconds ) * static_cast<float64>( gv_scenarioWallScale );
    }

    float64 AutomationRunner::readNowSecondsWithoutCompile() const
    {
        const float64 nowSeconds = MonotonicClock::nowSeconds();
        if ( _run._pCompileBusy == nullptr )
            return nowSeconds;
        return nowSeconds - _run._pCompileBusy->getBusySecondsSince( 0, MonotonicClock::nowNanoseconds() );
    }

    float64 AutomationRunner::readElapsedSecondsWithoutCompile() const
    {
        const float64 elapsedSeconds = MonotonicClock::nowSeconds() - _run._wallStartSeconds;
        if ( _run._pCompileBusy == nullptr )
            return elapsedSeconds;
        return elapsedSeconds - _run._pCompileBusy->getBusySecondsSince( _run._compileBusyAtStartNanoseconds, MonotonicClock::nowNanoseconds() );
    }

    void AutomationRunner::finishIfWallClockExceeded()
    {
        const bool bWatches = isActive();
        if ( bWatches == false )
            return;
        const float64 elapsedSeconds = readElapsedSecondsWithoutCompile();
        if ( elapsedSeconds <= static_cast<float64>( _wallLimitSeconds ) )
            return;
        StringBuilder<constant::buffer::kMax512> reason;
        reason.appendFormat( "the wall-clock limit of %# s (wallTimeoutSeconds %# + step budgets) was exceeded at %#", _wallLimitSeconds, _scenario.getWallTimeoutSeconds(), describeRunPosition() );
        if ( _bStarted == SW_FALSE )
            reason.appendFormat( ", the scenario never started (%# frame(s) spent waiting for the start condition)", _run._waitFrameCount );
        if ( _run._holdFrameCount > 0 )
            reason.appendFormat( ", the current step has held the scenario clock for %# frame(s), waiting for %#", _run._holdFrameCount, _run._waitingFor );
        if ( _run._clockHoldFrameCount > 0 )
            reason.appendFormat( ", %# has held the scenario clock for %# frame(s)", _run._clockHolderName, _run._clockHoldFrameCount );
        finish( AutomationRunResult::failed( AutomationFailureKind::WaitTimeout, reason.view(), {} ) );
    }

    string AutomationRunner::findBackendName()
    {
        // 창이 없는 호스트는 디바이스를 만들지 않아 `gv_rhiBackend` 가 설정 기본값일 뿐이다 — 그때는 적지 않는다.
        if ( engine::areEngineSubsystemsBound() == false )
            return string{};
        if ( MainWindowSubsystem::findMainWindow() == nullptr )
            return string{};
        // 엔진 전역 칸은 Engine 이미지 밖에서 링크할 수 없다 — 이름으로 찾아 읽는다(RHIBackendSwitchSubsystem 와 같은 길).
        const GlobalVariableInfo* const pBackend = engine::getSubsystem<GlobalVariableManager>().findVariable( "gv_rhiBackend" );
        if ( pBackend == nullptr )
            return string{};
        return string{ RHI::getBackendTypeName( static_cast<RHIBackend>( pBackend->getValue<int32>() ) ) }; // 저장소 주소를 형식으로 바꿔 읽지 않는다 — enum 값은 변수 정보가 읽는다
    }

    string AutomationRunner::describeRunPosition() const
    {
        const string backendName = findBackendName();
        // 이름이 없으면(읽기 오류) 요약이 벤치 실행으로 읽힌다 — 자리표시 이름을 쓴다.
        const string            scenarioName = _scenario.getName().empty() ? string( "(scenario not loaded)" ) : _scenario.getName();
        AutomationRunTitleInput input;
        input._scenarioName = scenarioName;
        input._backendName  = backendName;
        input._stepKind     = _run._currentStepKind;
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
        // 키 하나가 시나리오 · 백엔드 · 단계 · 프레임을 든다. 값 길이를 넘으면 글자 경계에서 자른다(저장소가 조용히 자르면 UTF-8 중간이 깨진다).
        engine::getSubsystem<CrashHandler>().setContextValue( "Scenario", AutomationRunTitleInput::truncateUTF8( text.view(), CrashContextStore::kMaxValueLength - 1 ) );
        publishHangSnapshot( position ); // 행 감시 스레드가 읽을 같은 자리(단계 전환 때와 30 프레임마다)
    }

    string AutomationRunner::makeReproduceCommand() const
    {
        AutomationReproduceInput reproduceInput = _reproduceInput;
        for ( const AutomationAttribute& variable : _scenario.getTestOptions()._listLaunchVariable )
        {
            // `<Launch>` 변수는 명령줄에 있어야 시작한다
            StringBuilder<constant::buffer::kMax256> argument;
            argument.appendFormat( "-%#=%#", variable._name, variable._value );
            reproduceInput._listExtraArgument.emplace_back( argument.view() );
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
        AutomationHangPayload::assign( _hangPayload._reportPath, AutomationHangPayload::kReportPathBytes, _reportWriter.getReportPath().str() );
        AutomationHangPayload::assign( _hangPayload._result, AutomationHangPayload::kResultBytes, getEnumName( AutomationResult::TimedOut ) );
        AutomationHangPayload::assign( _hangPayload._failureKind, AutomationHangPayload::kResultBytes, getEnumName( AutomationFailureKind::Hang ) );
        _hangPayload._startedUnixMs         = _startedUnixMs;
        _hangPayload._wallLimitMilliseconds = static_cast<uint32>( static_cast<float64>( _wallLimitSeconds ) * static_cast<float64>( constant::time::kMillisecondsPerSecond ) );
        // 행에서는 보고 폴더를 만들 수 없다(할당 · 잠금 없이 쓴다) — 미리 만들어 둔다.
        const AbsolutePath reportDirectory = _reportWriter.getReportPath().getParent();
        if ( reportDirectory.empty() == false )
            (void)FileUtil::ensureDirectoryExists( reportDirectory ); // 못 만들면 행 보고만 못 쓴다 — 정상 종료의 보고는 자기 쓰기가 알린다
        _hangWatchdog.publish( _hangPayload );                        // 감시가 뜨기 전에 한 번 채운다
        AutomationHangWatchdog::Settings settings;
        settings._startSeconds                   = _run._wallStartSeconds;
        settings._pExcludedBusy                  = _run._pCompileBusy;
        settings._excludedBusyAtStartNanoseconds = _run._compileBusyAtStartNanoseconds;
        settings._limitSeconds                   = _wallLimitSeconds;
        settings._graceSeconds                   = AutomationTimeLimits::kHangGraceSeconds;
        settings._exitCode                       = getAutomationExitStatus( AutomationResult::TimedOut );
        settings._pCrashHandler                  = &engine::getSubsystem<CrashHandler>();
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
            if ( _run._exitDeadlineSeconds > 0.0 )
            {
                const float64               nowSeconds   = MonotonicClock::nowSeconds();
                const QuitRequestSubsystem* pQuitRequest = engine::findSubsystem<QuitRequestSubsystem>();
                const int32                 quitExitCode = pQuitRequest != nullptr && pQuitRequest->isRequested() ? static_cast<int32>( pQuitRequest->getExitCode() ) : 0;
                if ( quitExitCode != _run._expectedExitCode )
                {
                    StringBuilder<constant::buffer::kMax256> failure;
                    failure.appendFormat( "the engine ended with exit code %#, not the ExpectExitWithin exitCode %#", quitExitCode, _run._expectedExitCode );
                    finish( AutomationRunResult::failed( AutomationFailureKind::Assertion, failure.view(), {} ) );
                }
                else if ( nowSeconds <= _run._exitDeadlineSeconds )
                    finish( AutomationRunResult::passed() );
                else
                    finish( AutomationRunResult::failed( AutomationFailureKind::Assertion, "the window closed after the ExpectExitWithin deadline", {} ) );
            }
            else
            {
                finish( AutomationRunResult::failed( AutomationFailureKind::Assertion, "the window closed before the scenario ended", {} ) );
            }
        }
        endRun();
        return getResult();
    }

    void AutomationRunner::stop( string_view reason )
    {
        if ( isActive() == false )
            return;
        finish( AutomationRunResult::skipped( reason, false ) );
        endRun();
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
                finish( AutomationRunResult::failed( AutomationFailureKind::Assertion, reason, {} ) );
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
        // 통과로 끝맺었는데 적힌 실패가 있으면 첫 실패 줄이 까닭이다 — 끝 단계 이름(`<Pass/>`)이 실패의 까닭으로 남지 않는다.
        const vector<string>& listFailure = _evaluator.getFailures();
        _runResult                        = runResult.concludeWithFailures( listFailure.empty() ? string_view{} : string_view{ listFailure.front() }, _evaluator.getFirstFailureKind() );
    }

    expected<void, string> AutomationRunner::prepare()
    {
        // 기동 때 정해지는 값(첫 씬 · 렌더 파이프라인)은 시나리오가 바꿀 수 없다 — 띄운 명령줄이 선언과 다르면 다른 화면을 단언하게 되므로 멈춘다.
        for ( const AutomationAttribute& variable : _scenario.getTestOptions()._listLaunchVariable )
        {
            const GlobalVariableInfo* pInfo           = engine::areEngineSubsystemsBound() ? engine::getSubsystem<GlobalVariableManager>().findVariable( variable._name ) : nullptr;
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
                return unexpected( string( reason.view() ) );
            }
        }
        const expected<void> scenarioChecked = AutomationStepValidation::validateDesktopSteps( _scenario )
                                                   .and_then( [&]()
        { return AutomationStepValidation::validateScreenshotFiles( _scenario ); } )
                                                   .and_then( [&]()
        { return AutomationStepValidation::validateStepPhaseOrder( _scenario ); } )
                                                   .and_then( [&]()
        { return AutomationStepValidation::validateComparedScreenshotStability( _scenario ); } );
        if ( scenarioChecked.has_value() == false )
            return unexpected( AutomationStep::describeReason( scenarioChecked.error() ) );
        for ( const AutomationStep& step : _scenario.getSteps() )
        {
            const AutomationStepRegistration* pRegistration = AutomationStepRegistry::find( step._kind );
            if ( pRegistration == nullptr )
            {
                StringBuilder<constant::buffer::kMax256> reason;
                reason.appendFormat( "%#: unknown step (nothing registered under that name)", step.describe() );
                return unexpected( string( reason.view() ) );
            }
            const expected<void> validated = pRegistration->_pValidate != nullptr ? pRegistration->_pValidate( step ) : expected<void>{};
            const expected<void> prepared  = validated.has_value() && pRegistration->_pPrepare != nullptr ? pRegistration->_pPrepare( *this, step ) : validated;
            if ( prepared.has_value() == false )
                return unexpected( step.describeError( prepared.error() ) );
        }
        _evaluator.prepare( _scenario );
        return {};
    }

    AutomationStepHold AutomationRunner::holdUntilReady( [[maybe_unused]] const AutomationStep& step, InputSubsystem& input, bool bReady, uint32 timeoutFrames, string_view waitingFor )
    {
        if ( bReady || _run._holdFrameCount >= timeoutFrames )
        {
            if ( bReady && _run._holdFrameCount > 0 )
                SW_LOG_INFO_ID( "Automation.HeldClockFrame", "[Scenario] %# held the clock for %# frame(s), last waiting for %#", step.describe().c_str(), _run._holdFrameCount, _run._waitingFor.c_str() );
            _run._holdFrameCount = 0;
            _run.clearHeldStepState(); // 놓인 단계의 상태는 이번 붙잡기의 것이다
            return AutomationStepHold::Run;
        }
        if ( _run._holdFrameCount == 0 )
            _run._holdStartSeconds = readNowSecondsWithoutCompile(); // 대기 보고(`reportOngoingWait`)의 기준 — 벽시계 시한 판(`holdUntilReadyWithin`)은 먼저 같은 값을 적었다
        ++_run._holdFrameCount;
        _run._waitingFor = waitingFor;
        // 이 프레임은 시나리오 프레임으로 세지 않는다. 다음 프레임에 낼 입력 이벤트부터 한 프레임씩 밀어 시나리오 프레임과 맞춘다.
        _inputScript.delayEventsFrom( input.getVirtualFrameIndex( _inputScript ), 1 );
        return AutomationStepHold::Hold;
    }

    AutomationStepHold AutomationRunner::holdUntilReadyWithin( const AutomationStep& step, InputSubsystem& input, bool bReady, float32 wallSeconds, string_view waitingFor )
    {
        const float64 nowSeconds = readNowSecondsWithoutCompile(); // 컴파일(빈 캐시 · GL 링크)로 멈춘 프레임은 대기 시간이 아니다 — 전체 시한과 같은 시계
        if ( _run._holdFrameCount == 0 )
            _run._holdStartSeconds = nowSeconds;
        const bool bExpired = _run._holdFrameCount > 0 && nowSeconds - _run._holdStartSeconds >= scaleWallSeconds( wallSeconds );
        // 프레임 판(`holdUntilReady`)이 붙잡기 · 놓기 · 입력 밀기를 한 곳에서 한다 — 시한만 벽시계로 정해 넘긴다.
        return holdUntilReady( step, input, bReady, bExpired ? _run._holdFrameCount : UINT32_MAX, waitingFor );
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

    bool AutomationRunner::holdClockForScreenshot( InputSubsystem& input )
    {
        const ScreenshotRequestQueueSubsystem* const pMailbox        = engine::findSubsystem<ScreenshotRequestQueueSubsystem>();
        const bool                                   bWaitsForPacket = _run.hasQueuedScreenshot() || ( pMailbox != nullptr && pMailbox->isPacketSlotFree() == false );
        // 정착을 기다린 사진은 패킷에 실릴 때까지 늘 붙잡는다. 이 프레임은 게임 시간이 멈춘 채 돌므로, 세면 그 시나리오 프레임의 입력 · 틱이 경과 0 으로 지나간다.
        const bool bRenderStableShot = _renderStablePause.isActive();
        if ( bWaitsForPacket == false || ( bRenderStableShot == false && _scenario.hasFrameStartJobAt( _run._nextStepIndex, _run._frameIndex ) == false ) )
            return false;
        _run._bClockHeld = SW_TRUE; // 다음 프레임의 `holdClockForBackgroundJobs` 가 푼다
        // 이 프레임에 낼 입력 이벤트를 한 프레임 밀어 시나리오 프레임과 맞춘다(`holdClockForBackgroundJobs` 와 같다).
        _inputScript.delayEventsFrom( input.getVirtualFrameIndex( _inputScript ), 1 );
        return true;
    }

    bool AutomationRunner::holdClockForBackgroundJobs( InputSubsystem& input )
    {
        const utf8* pHolder = AutomationBlocker::findClockHolder()._pName;
        if ( pHolder == nullptr )
        {
            if ( _run._clockHoldFrameCount > 0 )
                SW_LOG_INFO_ID( "Automation.HeldClockFrame", "[Scenario] %# held the clock for %# frame(s)", _run._clockHolderName.c_str(), _run._clockHoldFrameCount );
            _run._clockHoldFrameCount = 0;
            _run._bClockHeld          = SW_FALSE;
            return false;
        }
        const float64 nowSeconds = readNowSecondsWithoutCompile();
        if ( _run._clockHoldFrameCount == 0 )
        {
            _run._clockHoldStartSeconds = nowSeconds;
            _run._clockHolderName       = pHolder;
        }
        ++_run._clockHoldFrameCount;
        _run._bClockHeld = SW_TRUE;
        // 시작한 시나리오는 이 프레임을 세지 않는다. 이 프레임에 낼 입력 이벤트부터 한 프레임씩 밀어 시나리오 프레임과 맞춘다(`holdUntilReady` 와 같다).
        if ( _bStarted == SW_TRUE )
            _inputScript.delayEventsFrom( input.getVirtualFrameIndex( _inputScript ), 1 );
        // 시한은 `AutomationTimeLimits` 한 곳에 있다(저장 검증은 쉬는 기계에서 몇 초, 빌드가 겹치면 30 초를 넘긴다).
        if ( nowSeconds - _run._clockHoldStartSeconds > AutomationTimeLimits::kClockHoldTimeoutSeconds )
        {
            StringBuilder<constant::buffer::kMax256> textBuilder;
            textBuilder.appendFormat( "%# held the scenario clock for more than %# s", _run._clockHolderName, static_cast<uint32>( AutomationTimeLimits::kClockHoldTimeoutSeconds ) );
            finish( AutomationRunResult::failed( AutomationFailureKind::WaitTimeout, textBuilder.view(), {} ) );
        }
        return true;
    }

    bool AutomationRunner::shouldHoldForCondition( const AutomationStep& step, InputSubsystem& input )
    {
        bool                                                    bMatched = false;
        string                                                  message;
        const bool                                              bHasValue     = _evaluator.compareWatch( *this, step, bMatched, message );
        const bool                                              bReady        = bHasValue && bMatched;
        const expected<AutomationStepArgsUtil::WaitTimeoutArgs> parsedTimeout = AutomationStepArgsUtil::parseWaitTimeout( step );
        if ( parsedTimeout.has_value() == false )
        {
            recordFailure( step, AutomationStep::describeReason( parsedTimeout.error() ) ); // 검사 뒤 단계가 바뀌었다(핫 리로드) — 기다리지 않고 실패로 적는다
            _run._bSimulationOnlyWait = SW_FALSE;
            return false;
        }
        const AutomationStepArgsUtil::WaitTimeoutArgs& timeout        = *parsedTimeout;
        const uint32                                   heldFrameCount = _run._holdFrameCount;
        const uint32                                   timeoutFrames  = timeout._bSeconds ? convertSecondsToFrames( timeout._timeoutSeconds ) : timeout._timeoutFrames;
        StringBuilder<constant::buffer::kMax256>       waitingForText;
        waitingForText.appendFormat( "%# (%#)", step.describe(), message );
        const string_view waitingFor = waitingForText.view();
        const string*     pWatch     = step.findAttribute( "watch" );
        const string_view watchName  = pWatch != nullptr ? string_view{ *pWatch } : string_view{};
        // 감시 값의 지금 글이다. 그려 보기 판정에만 읽는다(실패 길 전용이라 통과하는 대기는 읽지 않는다).
        const auto readValueText = [&]()
        {
            AutomationWatchValue value{};
            string               reason;
            return _evaluator.readWatchValue( *this, step, value, reason ) ? AutomationStepArgsUtil::makeValueText( value ) : string{};
        };
        if ( _run._bDrawnProbe )
        {
            const uint32                             heldFrames = _run._drawnProbeHeldFrames;
            const AutomationFailureKind              kind       = _run.finishDrawnProbe( bReady, readValueText() );
            StringBuilder<constant::buffer::kMax256> textBuilder;
            if ( kind == AutomationFailureKind::WatchSourceMismatch )
                textBuilder.appendFormat( "watch '%#' is registered as Simulation but only changed after a drawn frame - register it as Render", watchName );
            else
                textBuilder.appendFormat( "WaitUntil gave up after %# frame(s): %#", heldFrames, message );
            StringBuilder<constant::buffer::kMax256> repeatKey;
            repeatKey.appendFormat( "WaitUntil %#", watchName );
            giveUpWait( step, kind, textBuilder.view(), repeatKey.view() );
            return false;
        }
        const bool               bWasSimulationOnly = _run._bSimulationOnlyWait;
        const AutomationStepHold hold               = timeout._bWallSeconds ? holdUntilReadyWithin( step, input, bReady, timeout._timeoutWallSeconds, waitingFor )
                                                                            : holdUntilReady( step, input, bReady, timeoutFrames, waitingFor );
        if ( hold == AutomationStepHold::Run && bReady == false && bWasSimulationOnly )
        {
            // 그리지 않는 프레임만으로 시한에 닿았다. 한 프레임을 그려(패킷을 비운 뒤 읽는다 — `needsRenderedFrame`) 렌더 스레드가 쓰는 값인지 가린다.
            _run.startDrawnProbe( readValueText(), heldFrameCount );
            (void)holdUntilReady( step, input, false, UINT32_MAX, waitingFor ); // 시한에서 놓인 붙잡기를 한 프레임 더 잇는다
            return true;
        }
        if ( hold == AutomationStepHold::Hold )
        {
            if ( holdWhileWallWatchActive( step ) == false )
            {
                _run._bSimulationOnlyWait = SW_FALSE;
                return false;
            }
            if ( _run._holdFrameCount == 1 )
                _run._bSimulationOnlyWait = canWaitWithoutDrawing( step ) ? SW_TRUE : SW_FALSE;
            // 다음 프레임 하나를 그리지 않게 맡긴다. 사진이 아직 렌더 패킷을 기다리면 그 프레임은 그린다(사진은 그린 패킷이 찍는다).
            const bool                                 bScreenshotInFlight = hasPendingScreenshot() || _run._screenshotRequestedCount != _run._screenshotCompletedCount;
            SimulationOnlyFrameCounterSubsystem* const pQueue              = _run._bSimulationOnlyWait ? engine::findSubsystem<SimulationOnlyFrameCounterSubsystem>() : nullptr;
            if ( pQueue != nullptr && bScreenshotInFlight == false && pQueue->getRemainingCount() == 0 )
                (void)pQueue->request( 1, FrameTimeMode::current().getFixedFrameDelta() ); // 고정 델타는 `canWaitWithoutDrawing` 이 봤다 — 거절하지 않는다
            return true;
        }
        _run._bSimulationOnlyWait = SW_FALSE;
        // 처음부터 참이던 조건도 남긴다 - 고정 대기를 조건 대기로 바꿀 때 "기다리지 않고 지나간" 단언(일어나지 않음을 보는 부정형일 수 있다)을 가려낸다.
        if ( bReady && heldFrameCount == 0 )
            SW_LOG_INFO_ID( "Automation.AlreadyTrue", "[Scenario] %# was already true", step.describe().c_str() );
        if ( bReady == false )
        {
            StringBuilder<constant::buffer::kMax256> textBuilder;
            textBuilder.appendFormat( "WaitUntil gave up after %# frame(s): %#", heldFrameCount, message );
            StringBuilder<constant::buffer::kMax256> repeatKey;
            repeatKey.appendFormat( "WaitUntil %#", watchName );
            giveUpWait( step, AutomationFailureKind::WaitTimeout, textBuilder.view(), repeatKey.view() );
        }
        return false;
    }

    bool AutomationRunner::holdWhileWallWatchActive( const AutomationStep& step )
    {
        // 벽시계 감시 값만 활동 수를 낸다(`SW_AUTOMATION_WALL_WATCH`) — 프레임 감시 값의 대기는 시한만 본다.
        const string*                      pWatch        = step.findAttribute( "watch" );
        const AutomationWatchRegistration* pRegistration = pWatch != nullptr ? AutomationWatchRegistry::find( *pWatch ) : nullptr;
        if ( pRegistration == nullptr || pRegistration->_pActivityFunction == nullptr )
            return true;
        const AutomationRunPolicy* pPolicy = loadRunPolicy( step );
        if ( pPolicy == nullptr )
            return false;
        const uint64  activity         = pRegistration->_pActivityFunction( findActiveObjectManager() );
        const float64 unchangedSeconds = _run._wallStallClock.advance( pRegistration->_pName, activity, readNowSecondsWithoutCompile() ); // 시한(`holdUntilReadyWithin`)과 같은 시계
        if ( unchangedSeconds < scaleWallSeconds( static_cast<float32>( pPolicy->_stallWallSeconds ) ) )
            return true;
        StringBuilder<constant::buffer::kMax256> textBuilder;
        textBuilder.appendFormat( "WaitUntil stalled - %# made no progress (activity %#) for %# s", pRegistration->_pName, activity, static_cast<uint32>( unchangedSeconds ) );
        StringBuilder<constant::buffer::kMax256> repeatKey;
        repeatKey.appendFormat( "WaitUntil %#", *pWatch );
        giveUpWait( step, AutomationFailureKind::WaitStalled, textBuilder.view(), repeatKey.view() );
        return false;
    }

    bool AutomationRunner::canWaitWithoutDrawing( const AutomationStep& step ) const
    {
        using Internal                                   = AutomationRunnerInternal;
        const string*                      pWatch        = step.findAttribute( "watch" );
        const AutomationWatchRegistration* pRegistration = pWatch != nullptr ? AutomationWatchRegistry::find( *pWatch ) : nullptr;
        const bool                         bReadsState   = pRegistration != nullptr && pRegistration->_source == AutomationReadSource::Simulation;
        // 벽시계 실행(고정 델타 없음)에서 그리기를 건너뛰면 프레임 시간이 바뀌어 결과가 달라진다. 부하 시나리오는 그린 프레임의 시간을 잰다.
        if ( bReadsState == false || FrameTimeMode::current().getFixedFrameDelta() <= Duration::zero() || _scenario.getTestOptions()._load._bDeclared )
            return false;
        const vector<AutomationStep>& listStep = _scenario.getSteps();
        bool                          bStable  = false;
        for ( size_t index = _run._nextStepIndex + 1; index < listStep.size(); ++index )
        {
            const AutomationStep& later = listStep[index];
            const string_view     kind  = later._kind;
            // 측정 구간과 값 이력은 이 대기의 프레임까지 담는다 — 렌더 정착 뒤에 있어도 그린다.
            if ( kind == "EndFrameStats" || ( kind == "ExpectVisited" && Internal::usesRenderWatch( later ) ) )
                return false;
            if ( bStable )
                continue;
            if ( kind == "WaitRenderStable" )
            {
                bStable = true;
            }
            else if ( kind == "Screenshot" )
            {
                // 렌더 정착 사진은 뷰 기록을 새로 쌓고 그린 프레임으로 정착을 센다(`holdForRenderStable`). `Assets` · `None` 은 앞에 그린 기록을 그대로 찍는다.
                if ( later.readValidatedProperties<AutomationScreenshotParams>()._stability != AutomationScreenshotStability::Render )
                    return false;
                bStable = true;
            }
            else if ( Internal::isRenderStep( later ) || Internal::usesRenderWatch( later ) )
            {
                return false;
            }
        }
        return true;
    }

    const AutomationRunPolicy* AutomationRunner::loadRunPolicy( const AutomationStep& step )
    {
        if ( _runPolicy.has_value() == false )
        {
            const expected<AutomationRunPolicy> runPolicy = AutomationRunPolicy::load();
            if ( runPolicy.has_value() == false )
            {
                finish( AutomationRunResult::failed( AutomationFailureKind::LoadError, AutomationStep::describeReason( runPolicy.error() ), step.describe() ) );
                return nullptr;
            }
            _runPolicy = *runPolicy;
        }
        return &*_runPolicy;
    }

    void AutomationRunner::giveUpWait( const AutomationStep& step, AutomationFailureKind kind, string_view reason, string_view repeatKey )
    {
        _evaluator.addFailure( step, reason, kind );
        _run._holdFrameCount = 0;
        _run.clearHeldStepState();
        _run.clearScreenshotStability();
        _renderStablePause.reset();
        finish( AutomationRunResult::failed( kind, reason, step.describe() ).withRepeatKey( repeatKey ) );
    }

    uint32 AutomationRunner::convertSecondsToFrames( float32 seconds ) const
    {
        return static_cast<uint32>( seconds / _scenario.getFixedDelta() + 0.5f );
    }

    AbsolutePath AutomationRunner::resolveOutputPath( string_view file ) const
    {
        return PathText::isAbsolutePath( file ) ? FileUtil::toDiskPath( file ) : _outputDirectory.join( file );
    }

    void AutomationRunner::endRun()
    {
        if ( _bEnded == SW_TRUE )
            return;
        _bEnded              = SW_TRUE;
        _run._wallEndSeconds = MonotonicClock::nowSeconds();
        _run.clearHeldStepState(); // 붙잡힌 채 끝난 단계의 상태(요청한 씬 로드 …)를 이 실행과 함께 걷는다
        (void)restoreFilesNow();   // 쓰기 게이트를 놓기 전에 — 되돌리는 쓰기도 같은 규칙을 받는다. 못 쓴 파일은 오류로 남는다
        releaseWriteFilter();
        _hangWatchdog.stop();  // 정상 끝맺음이 보고를 쓴다 — 감시가 같은 보고를 덮거나 프로세스를 끝내지 못하게 먼저 내린다
        _virtualInput.reset(); // 이 실행이 부른 입력 재생(`bugreport.replay` …)도 함께 떨어진다
        _evaluator.stopLogCapture();
        if ( _runResult.has_value() == false )
            _runResult = AutomationRunResult::failed( AutomationFailureKind::Assertion, "the run ended without a result", describeRunPosition() ); // 끝맺는 길은 모두 판정을 정한다 — 남은 틈을 통과로 두지 않는다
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
            SW_LOG_ERROR_ID( "Automation.Finished", "[Scenario] %# %# at frame %#: %#", getEnumName( result ), _scenario.getName().c_str(), _run._frameIndex, detail.c_str() );
        }
        // 결과마다 말씨가 다른 위 줄과 별개로, 시작 줄(`started after`)과 짝이 되는 같은 모양의 끝 줄을 남긴다(grep 한 번으로 시작 · 끝을 묶는다).
        SW_LOG_INFO_ID( "Automation.FinishedFrames", "[Scenario] %# finished %# frames %#", _scenario.getName().c_str(), getEnumName( result ), _run._frameIndex );
        SW_LOG_INFO_ID( "Automation.Timeline", "[Scenario] %# timeline: %#", _scenario.getName().c_str(), _wallProfile.describe().c_str() );
        AutomationReportParams report{};
        report._scenarioName         = _scenario.getName();
        report._pResultName          = getEnumName( result );
        report._exitCode             = getAutomationExitStatus( result );
        report._frameCount           = _run._frameIndex;
        report._pRunResult           = &runResult;
        report._pListFailure         = &_evaluator.getFailures();
        report._pListUpdatedGolden   = &_evaluator.getUpdatedGoldens();
        report._pListNearLimitGolden = &_evaluator.getNearLimitGoldens();
        report._pListGoldenSample    = &_evaluator.getGoldenSamples();
        report._pListUnhandledLog    = &_evaluator.getUnhandledLogs();
        report._pListAllowedLog      = &_evaluator.getAllowedLogIDs();
        report._pListMetric          = &_evaluator.getMetricLines();
        report._pListRecord          = &_evaluator.getRecordLines();
        // 실행 환경 — 이 보고만으로 어디서 어떻게 돌았고 어떻게 다시 돌리는지 알게 한다.
        const string  backendName     = findBackendName();
        const string  lastStep        = describeRunPosition();
        const string  reproduce       = makeReproduceCommand();
        const float64 wallSeconds     = _run._wallEndSeconds > _run._wallStartSeconds ? _run._wallEndSeconds - _run._wallStartSeconds : 0.0;
        report._backendName           = backendName;
        report._gameName              = _reproduceInput._game;
        report._startedAt             = _startedAt;
        report._startedUnixMs         = _startedUnixMs;
        report._wallMilliseconds      = static_cast<uint32>( wallSeconds * static_cast<float64>( constant::time::kMillisecondsPerSecond ) );
        report._wallLimitMilliseconds = static_cast<uint32>( static_cast<float64>( _wallLimitSeconds ) * static_cast<float64>( constant::time::kMillisecondsPerSecond ) );
        report._lastStep              = lastStep;
        report._reproduce             = reproduce;
        report._pTimeline             = &_wallProfile;
        _reportWriter.write( report );
        StringBuilder<constant::buffer::kMax64> endNote;
        endNote.appendFormat( "ended %#", getEnumName( result ) );
        updateCrashContext( endNote.view() );
    }
} // namespace sw
