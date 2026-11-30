#include "pch.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/Diagnostics/PhaseTimings.h"
#include "Core/File/PlatformFileUtil.h"
#include "Core/Foundation/BuildConfig.h"
#include "Core/Foundation/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/Time/MonotonicClock.h"

#include "DevTools/FileWatch/FileWatchService.h"
#include "DevTools/Host/DevToolsHostBinding.h"
#include "DevTools/Host/EditorModuleHeadlessSession.h"
#include "DevTools/IDevToolsClientPart.h"

#include "Engine/Automation/IAutomationRuntime.h"
#include "Engine/Engine.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Input/DebugKeyActionsSubsystem.h"
#include "Engine/Input/InputSubsystem.h"

#include "ModuleManager/GameModuleManager.h"
#include "ModuleManager/Host/HostLaunch.h"
#include "ModuleManager/Host/IHostDevLayer.h"

#if SW_WITH_DYNAMIC_MODULES
    #include "DevTools/ModuleReload/DynamicGameModuleManager.h"
    #include "DevTools/ModuleReload/HotReload/ModuleHotReloadManager.h"
    #include "DevTools/ModuleReload/ModuleReloadDriver.h"
#endif

namespace sw
{
    /** @brief 전용 서버의 개발 조종을 만듭니다. 정의는 같은 DevTools 의 `ServerDebugControl.cpp` 이고 내보내지 않는다(호스트는 `IHostDevLayer` 로 만든다). */
    unique_ptr<IServerDebugControl> createServerDebugControl( const ServerTickCountDelegate& tickCount );

    namespace
    {
        /** @brief 개발 콘솔(게임 창 콘솔과 표준 입력 채널)입니다. 명령이 게임이 올린 개발 명령 · 변수를 부른다 — 게임 뒤에 서고 게임보다 먼저 내려간다. */
        class DevConsoleHostSubsystem final : public Subsystem
        {
        public:
            static constexpr const utf8* kSubsystemName = "DevConsole";

            DevConsoleHostSubsystem( DevToolsHostBinding& devTools, const utf8* pGameServiceName, bool bEnableEditor )
                : _devTools{ devTools }
                , _arrDependency{ pGameServiceName }
                , _bEnableEditor{ bEnableEditor ? SW_TRUE : SW_FALSE }
                , _reserved{ 0 }
            {
            }

            SubsystemInitResult initializeSubsystem() override
            {
                _devTools.startConsole( _bEnableEditor == SW_TRUE );
                return SubsystemInitResult::Succeeded;
            }
            void                    shutdownSubsystem() override { _devTools.stopConsole(); }
            const utf8*             getSubsystemName() const override { return kSubsystemName; }
            span<const utf8* const> getSubsystemDependencies() const override { return _arrDependency; }

        private:
            DevToolsHostBinding&   _devTools;
            const utf8*            _arrDependency[1]; ///< 게임 호스트 서비스 이름(프로그램 내내 사는 글)
            uint8                  _bEnableEditor : 1;
            [[maybe_unused]] uint8 _reserved      : 7;
        };

        /**
         * @class HostDevLayer
         * @brief 개발 구성의 개발 계층입니다 — 개발 도구 연결(`DevToolsHostBinding`), 동적 모듈 구성이면 핫 리로드(`ModuleReloadDriver`), App 의 자동화 · 기동 측정을 듭니다.
         * @details 정적 모듈 구성(웹 · Android 개발 — `SW_STATIC_MODULES`)은 리로드 구동기(`ModuleReload/`)를 짓지 않는다 — 리로드 창구는 리로드가 없다고 답한다.
         *          기동 단계표는 이 계층을 만든 때(호스트 `initialize` 의 첫 줄)부터 잰다.
         */
        class HostDevLayer final : public IHostDevLayer
        {
        public:
            HostDevLayer()
                : _startMicro{ MonotonicClock::nowMicroseconds() }
            {
                _startupPhases.begin();
            }

            void addToHostScope( SubsystemCollection& host, Engine& engine ) override
            {
                _pHost   = &host;
                _pEngine = &engine;
                _devTools.addToHostScope( host, engine, _fileWatch );
            }

            void pollShellActions( float32 deltaTime, bool bEnableEditor ) override
            {
                // 디버그 키(개발 콘솔 키 · 리로드 단축키)는 구성과 상관없이 이번 프레임 것으로 갱신한다 — 리로드 단축키를 요청으로 바꾸는 것만 동적 모듈 구성의 일이다.
                DebugKeyActionsSubsystem& debugKeys = engine::getSubsystem<DebugKeyActionsSubsystem>();
                debugKeys.update( engine::getSubsystem<InputSubsystem>(), deltaTime );
#if SW_WITH_DYNAMIC_MODULES
                _moduleReload.pollReloadActions( debugKeys, bEnableEditor );
#else
                (void)bEnableEditor;
#endif
            }

#if SW_WITH_DYNAMIC_MODULES
            bool initializeModuleReload( uint8 targetMask, SubsystemCollection& host, ModuleLoaderSubsystem& moduleLibraryHost, ModuleCatalog& outCatalog,
                                         ModuleResolution& outResolution ) override
            {
                return _moduleReload.initialize( targetMask, host, moduleLibraryHost, _fileWatch, outCatalog, outResolution );
            }

            unique_ptr<GameModuleManager> makeModuleManager( bool bEnableEditor ) override
            {
                ModuleHotReloadManager* const pReloadManager = _moduleReload.getModuleHotReloadManager();
                if ( pReloadManager == nullptr )
                {
                    SW_LOG_ERROR_ID( "HostDevLayer.ModuleReloadNotStarted", "The module manager needs the module reload manager - initializeModuleReload has not run" );
                    return nullptr;
                }
                if ( bEnableEditor == false )
                    return make_unique<DynamicGameModuleManager>( *pReloadManager );
                // 에디터 관리자는 클라이언트 전용 소스에 있다(`Host/Client/`). 전용 서버에는 그 부분이 없다.
                IDevToolsClientPart* const pClientPart = IDevToolsClientPart::find();
                if ( pClientPart == nullptr )
                {
                    SW_LOG_ERROR_ID( "HostDevLayer.EnableEditorNeedsClient", "-EnableEditor needs the client part of the dev tools, which this host does not build" );
                    return nullptr;
                }
                return pClientPart->makeEditorModuleManager( *_pEngine, *pReloadManager );
            }
            Subscription addOnBeforeReloadBatch( BeforeReloadBatchDelegate onBeforeBatch ) override { return _moduleReload.addOnBeforeReloadBatch( onBeforeBatch ); }
            void         requestReload( const utf8* pModuleName ) override { _moduleReload.requestReload( pModuleName ); }
            void         updateModuleReload() override { _moduleReload.update(); }
#else
            // 정적 모듈 구성은 모듈을 한 실행 파일에 링크해 리로드할 것이 없다(`ModuleReload/` 를 짓지 않는다) — 모듈 관리자는 공통 `GameModuleManager` 가 정적 표를 쓴다.
            bool                          initializeModuleReload( uint8, SubsystemCollection&, ModuleLoaderSubsystem&, ModuleCatalog&, ModuleResolution& ) override { return true; }
            unique_ptr<GameModuleManager> makeModuleManager( bool bEnableEditor ) override
            {
                // 에디터를 켜 달라는 실행을 에디터 없이 조용히 시작하지 않는다.
                if ( bEnableEditor )
                {
                    SW_LOG_ERROR_ID( "HostDevLayer.EnableEditorNeedsEditorModule",
                                     "-EnableEditor needs the editor module, which a build with statically linked modules (Web, Android) does not have - run it from a desktop Dev build." );
                    return nullptr;
                }
                return make_unique<GameModuleManager>();
            }
            Subscription addOnBeforeReloadBatch( BeforeReloadBatchDelegate ) override { return Subscription{}; }
            void         requestReload( const utf8* pModuleName ) override
            {
                SW_LOG_WARNING_ID( "HostDevLayer.ReloadStaticModules", "Module reload of %# is not available - this build links its modules statically", pModuleName != nullptr ? pModuleName : "" );
            }
            void updateModuleReload() override {}
#endif

            bool runEditorModuleCommandlets( const CommandLine& commandLine ) override { return EditorModuleCommandlet::runRequested( commandLine ); }
            void attachFrameHooks( Engine& engine ) override { _devTools.attachFrameHooks( engine ); }
            void addConsoleHostService( HostLaunch& launch, const utf8* pGameServiceName, bool bEnableEditor ) override
            {
                launch.addHostSubsystem<DevConsoleHostSubsystem>( _devTools, pGameServiceName, bEnableEditor );
            }
            unique_ptr<IServerDebugControl> makeServerDebugControl( const ServerTickCountDelegate& tickCount ) override { return createServerDebugControl( tickCount ); }
            void                            detach() override
            {
                // 자동화 실행기는 엔진 범위와 함께 내려간다(스스로 프레임 · 호스트 범위에서 뗀다) — 빌린 포인터만 놓는다.
                _pAutomation = nullptr;
                _devTools.detach();
            }

            bool startAutomation( const CommandLine& commandLine ) override
            {
                _pAutomation = engine::findSubsystem<IAutomationRuntime>();
                if ( _pAutomation != nullptr )
                    return _pAutomation->start( *_pEngine, *_pHost, commandLine );
                string     value;
                const bool bAsked = commandLine.getArgument( CommandLineArgument::SCENARIO, value ) || commandLine.getArgument( CommandLineArgument::SCENARIO_RECORD, value );
                if ( bAsked )
                    SW_LOG_ERROR_ID( "HostDevLayer.ScenarioNeedsRunner", "-scenario / -scenario-record need the automation runner, which this configuration does not build" );
                return bAsked == false;
            }
            bool                                 isAutomationBusy() const override { return _pAutomation != nullptr && _pAutomation->isBusy(); }
            unique_ptr<IAutomationShutdownWatch> watchAutomationShutdown() override { return _pAutomation != nullptr ? _pAutomation->watchShutdown() : nullptr; }

            HostTaskResult runAfterHostSubsystems( const CommandLine& commandLine ) override
            {
                // 지금은 초상화 굽기 하나다. 렌더러가 없는 전용 서버에는 클라이언트 부분이 없다.
                IDevToolsClientPart* const pClientPart = IDevToolsClientPart::find();
                return pClientPart != nullptr ? pClientPart->runPortraitBake( *_pEngine, commandLine ) : HostTaskResult::NotRequested;
            }

            void markStartupPhase( const utf8* pPhaseName ) override { _startupPhases.mark( pPhaseName ); }
            void logStartupPhases() override
            {
                // 시동 요약 한 줄 — 단계별 ms 와 오래 걸린 서브시스템(`Test/Load/Baselines.json` 의 `startup_ms` 와 별개의 진단 값이다).
                SW_LOG_INFO_ID( "App.StartupPhasesHostScopeMs", "Startup phases: %# | subsystems: %#", _startupPhases.describe().c_str(), _pEngine->describeSubsystemInitTimings().c_str() );
            }
            void onMainLoopEntered() override
            {
                // 시작 시간은 개발 계층을 만든 때(호스트 `initialize` 첫 줄)부터 여기까지다. 표준 출력 로그는 에러가 아니면 버퍼에 머물러 있어 밖에서는 시각을 잴 수 없다.
                _mainLoopStartMicro = MonotonicClock::nowMicroseconds();
                SW_LOG_INFO_ID( "App.EnteringAppMainLoop", "Entering App Main Loop (Thin Launcher)... startup %# ms, %# file opens",
                                ( _mainLoopStartMicro - _startMicro ) / constant::time::kMicrosecondsPerMillisecond, PlatformFileUtil::getFileOpenCount() );
            }
            void onFrameEnded() override
            {
                // 메인 루프에 든 뒤 첫 프레임들이 끝난 시각 — 시작 씬을 받는 프레임이 길다(Debug 수 초).
                if ( _startupFrameCount >= kStartupFramesLogged )
                    return;
                ++_startupFrameCount;
                SW_LOG_INFO_ID( "App.StartupFrameEndMs", "Startup frame %# ended %# ms after entering the main loop", _startupFrameCount, getMainLoopElapsedMilliseconds() );
            }
            void onMainWindowShown() override
            {
                SW_LOG_INFO_ID( "App.MainWindowShownMs", "Main window shown %# ms after entering the main loop (first scene drawn)", getMainLoopElapsedMilliseconds() );
            }

        private:
            /** @brief 로그로 찍는 첫 프레임 수입니다. */
            static constexpr uint32 kStartupFramesLogged = 3;

            int64 getMainLoopElapsedMilliseconds() const { return ( MonotonicClock::nowMicroseconds() - _mainLoopStartMicro ) / constant::time::kMicrosecondsPerMillisecond; }

        private:
            FileWatchService    _fileWatch; ///< 프로세스의 파일 감시 창구 — 아래 둘이 빌려 써 맨 앞에 둔다(마지막에 사라진다)
            DevToolsHostBinding _devTools;
#if SW_WITH_DYNAMIC_MODULES
            ModuleReloadDriver _moduleReload;
#endif
            SubsystemCollection* _pHost       = nullptr;  ///< 호스트 범위(`addToHostScope` — 호스트의 부팅 열 소유)
            Engine*              _pEngine     = nullptr;  ///< 호스트의 엔진(`addToHostScope` — 호스트의 부팅 열 소유)
            IAutomationRuntime*  _pAutomation = nullptr;  ///< 자동화 실행기(엔진 범위의 서브시스템 — 빌려 쓴다). 실행기를 짓지 않은 구성은 nullptr
            PhaseTimings         _startupPhases;          ///< 기동 단계표(만든 때부터)
            int64                _startMicro;             ///< 이 계층을 만든 시각(호스트 `initialize` 첫 줄 — 시작 시간의 기준)
            int64                _mainLoopStartMicro = 0; ///< 메인 루프에 들어간 시각 — 첫 그림까지 걸린 시간의 기준
            uint32               _startupFrameCount  = 0; ///< 로그로 찍은 첫 프레임 수
        };
    } // namespace

    SW_HOST_DEV_API unique_ptr<IHostDevLayer> makeHostDevLayer()
    {
        return make_unique<HostDevLayer>();
    }
} // namespace sw
