#include "pch.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Base/Constants.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Diagnostics/PhaseTimings.h"
#include "Core/File/PlatformFileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Engine/Automation/IAutomationRuntime.h"
#include "Dev/Tools/FileWatch/FileChangeWatcher.h"
#include "Dev/Tools/Host/DevToolsHostBinding.h"
#include "Dev/Tools/Host/EditorModuleHeadlessSession.h"
#include "Dev/Tools/IDevToolsClientPart.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Base/Module/IGameModuleLoader.h"
#include "Engine/Base/Module/IHostDevLayer.h"
#include "Engine/Input/DebugKeyActionsSubsystem.h"
#include "Engine/Input/InputSubsystem.h"
#include "Engine/Launch/Engine.h"
#include "Engine/Module/IHostModule.h"

#if SW_WITH_DYNAMIC_MODULES
    #include "Dev/Tools/ModuleReload/DynamicGameModuleLoader.h"
    #include "Dev/Tools/ModuleReload/HotReload/ModuleHotReloadManager.h"
    #include "Dev/Tools/ModuleReload/ModuleHotReloadController.h"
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

            DevConsoleHostSubsystem( DevToolsHostBinding& devTools, const utf8* pGameServiceName, HostKind hostKind )
                : _devTools{ devTools }
                , _arrDependency{ pGameServiceName }
                , _hostKind{ hostKind }
            {
            }

            SubsystemInitResult initializeSubsystem() override
            {
                _devTools.startConsole( _hostKind );
                return SubsystemInitResult::Succeeded;
            }
            void                    shutdownSubsystem() override { _devTools.stopConsole(); }
            const utf8*             getSubsystemName() const override { return kSubsystemName; }
            span<const utf8* const> getSubsystemDependencies() const override { return _arrDependency; }

        private:
            DevToolsHostBinding& _devTools;
            const utf8*          _arrDependency[1]; ///< 게임 호스트 서비스 이름(프로그램 내내 사는 글)
            HostKind             _hostKind;
        };

        /**
         * @class HostDevLayer
         * @brief 개발 구성의 개발 계층입니다 — 개발 도구 연결(`DevToolsHostBinding`), 동적 모듈 구성이면 핫 리로드(`ModuleHotReloadController`), App 의 자동화 · 기동 측정을 듭니다.
         * @details 정적 모듈 구성(웹 · Android 개발 — `SW_STATIC_MODULES`)은 핫 리로드 컨트롤러(`ModuleReload/`)를 짓지 않는다 — 리로드 창구는 리로드가 없다고 답한다.
         *          기동 단계표는 이 계층을 만든 때(호스트 `initialize` 의 첫 줄)부터 잰다.
         */
        class HostDevLayer final : public IHostDevLayer
        {
        public:
            HostDevLayer()
                : _start{ MonotonicClock::now() }
            {
                _startupPhases.begin();
            }

            void addToHostScope( SubsystemCollection& host, Engine& engine ) override
            {
                _pEngine = &engine;
                _devTools.addToHostScope( host, engine, _fileWatch );
            }

            void pollShellActions( RealSeconds deltaTime, HostKind hostKind ) override
            {
                // 디버그 키(개발 콘솔 키 · 리로드 단축키)는 구성과 상관없이 이번 프레임 것으로 갱신한다 — 리로드 단축키를 요청으로 바꾸는 것만 동적 모듈 구성의 일이다.
                DebugKeyActionsSubsystem& debugKeys = engine::getSubsystem<DebugKeyActionsSubsystem>();
                debugKeys.update( engine::getSubsystem<InputSubsystem>(), deltaTime );
#if SW_WITH_DYNAMIC_MODULES
                _moduleReload.pollReloadActions( debugKeys, hostKind );
#else
                (void)hostKind;
#endif
            }

#if SW_WITH_DYNAMIC_MODULES
            bool initializeModuleReload( uint8 targetMask, const ProgramModule* pProgram, SubsystemCollection& host, ModuleLoaderSubsystem& moduleLibraryHost, ModuleCatalog& outCatalog,
                                         ModuleResolution& outResolution ) override
            {
                return _moduleReload.initialize( targetMask, pProgram, host, moduleLibraryHost, _fileWatch, outCatalog, outResolution );
            }

            unique_ptr<IGameModuleLoader> makeGameModuleLoader( IHostLoop& loop ) override
            {
                return make_unique<DynamicGameModuleLoader>( loop, getReloadManager() );
            }
            unique_ptr<IHostModule> makeEditorHostModule( IHostLoop& loop ) override
            {
                // 에디터 호스트 모듈은 클라이언트 전용 소스에 있다(`Host/Client/`). 전용 서버에는 그 부분이 없다.
                IDevToolsClientPart* const pClientPart = IDevToolsClientPart::find();
                if ( pClientPart == nullptr )
                {
                    SW_LOG_ERROR_ID( "HostDevLayer.EnableEditorNeedsClient", "-EnableEditor needs the client part of the dev tools, which this host does not build" );
                    return nullptr;
                }
                return pClientPart->makeEditorHostModule( loop, *_pEngine, getReloadManager() );
            }
            Subscription addOnBeforeReloadBatch( BeforeReloadBatchDelegate onBeforeBatch ) override { return _moduleReload.addOnBeforeReloadBatch( onBeforeBatch ); }
            void         requestReload( const utf8* pModuleName ) override { _moduleReload.requestReload( pModuleName ); }
            void         updateModuleReload() override { _moduleReload.update(); }
#else
            // 정적 모듈 구성은 모듈을 한 실행 파일에 링크해 리로드할 것이 없다(`ModuleReload/` 를 짓지 않는다) — 루프는 정적 적재기로 링크된 표를 쓴다.
            bool                          initializeModuleReload( uint8, const ProgramModule*, SubsystemCollection&, ModuleLoaderSubsystem&, ModuleCatalog&, ModuleResolution& ) override { return true; }
            unique_ptr<IGameModuleLoader> makeGameModuleLoader( IHostLoop& /*loop*/ ) override
            {
                internal::reportContractViolation( SW_FUNCTION_SIGNATURE ); // 정적 구성의 루프는 정적 적재기를 직접 든다(`HostLaunch::makeHostLoop`)
                return nullptr;
            }
            unique_ptr<IHostModule> makeEditorHostModule( IHostLoop& /*loop*/ ) override
            {
                // 에디터를 켜 달라는 실행을 에디터 없이 조용히 시작하지 않는다.
                SW_LOG_ERROR_ID( "HostDevLayer.EnableEditorNeedsEditorModule",
                                 "-EnableEditor needs the editor module, which a build with statically linked modules (Web, Android) does not have - run it from a desktop Dev build." );
                return nullptr;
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
            void addConsoleHostService( SubsystemCollection& hostSubsystems, const utf8* pGameServiceName, HostKind hostKind ) override
            {
                // 호스트 서비스 목록은 이름 의존으로만 정렬한다(형식 조회 칸 없이 목록에만 더한다 — `HostLaunch::addHostSubsystem` 과 같은 길).
                const ScopedMemoryTag memoryScope{ DevConsoleHostSubsystem::kSubsystemMemoryTag };
                (void)hostSubsystems.add( make_unique<DevConsoleHostSubsystem>( _devTools, pGameServiceName, hostKind ) );
            }
            unique_ptr<IServerDebugControl> makeServerDebugControl( const ServerTickCountDelegate& tickCount ) override { return createServerDebugControl( tickCount ); }
            void                            detach() override
            {
                // 자동화 실행기는 엔진 범위와 함께 내려간다(스스로 프레임에서 뗀다) — 빌린 포인터만 놓는다.
                _pAutomation = nullptr;
                _devTools.detach();
            }

            bool startAutomation( const CommandLine& commandLine ) override
            {
                _pAutomation = engine::findSubsystem<IAutomationRuntime>();
                if ( _pAutomation != nullptr )
                    return _pAutomation->start( *_pEngine, commandLine );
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
                _mainLoopStart = MonotonicClock::now();
                SW_LOG_INFO_ID( "App.EnteringAppMainLoop", "Entering App Main Loop (Thin Launcher)... startup %# ms, %# file opens",
                                ( _mainLoopStart - _start ).toMilliseconds(), PlatformFileUtil::getFileOpenCount() );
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

            int64 getMainLoopElapsedMilliseconds() const { return ( MonotonicClock::now() - _mainLoopStart ).toMilliseconds(); }
#if SW_WITH_DYNAMIC_MODULES
            /** @brief 핫 리로드 매니저입니다. `initializeModuleReload` 가 성공한 뒤에만 부른다(호스트의 부팅 열 차례). 없으면 부른 쪽의 잘못이라 모든 구성에서 멈춘다. */
            ModuleHotReloadManager& getReloadManager()
            {
                ModuleHotReloadManager* const pReloadManager = _moduleReload.getModuleHotReloadManager();
                if ( pReloadManager == nullptr )
                    internal::reportContractViolation( SW_FUNCTION_SIGNATURE );
                return *pReloadManager;
            }
#endif

        private:
            FileChangeWatcher   _fileWatch; ///< 프로세스의 파일 감시 창구 — 아래 둘이 빌려 써 맨 앞에 둔다(마지막에 사라진다)
            DevToolsHostBinding _devTools;
#if SW_WITH_DYNAMIC_MODULES
            ModuleHotReloadController _moduleReload;
#endif
            Engine*              _pEngine     = nullptr; ///< 호스트의 엔진(`addToHostScope` — 호스트의 부팅 열 소유)
            IAutomationRuntime*  _pAutomation = nullptr; ///< 자동화 실행기(엔진 범위의 서브시스템 — 빌려 쓴다). 실행기를 짓지 않은 구성은 nullptr
            PhaseTimings         _startupPhases;         ///< 기동 단계표(만든 때부터)
            MonotonicNanoseconds _start;                 ///< 이 계층을 만든 시각(호스트 `initialize` 첫 줄 — 시작 시간의 기준)
            MonotonicNanoseconds _mainLoopStart{};       ///< 메인 루프에 들어간 시각 — 첫 그림까지 걸린 시간의 기준
            uint32               _startupFrameCount = 0; ///< 로그로 찍은 첫 프레임 수
        };
    } // namespace

    SW_DEV_TOOLS_API unique_ptr<IHostDevLayer> makeHostDevLayer()
    {
        return make_unique<HostDevLayer>();
    }
} // namespace sw
