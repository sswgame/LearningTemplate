#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/Base/Constants.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Diagnostics/PhaseTimings.h"
#include "Core/File/PlatformFileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Tools/AssetReload/ContentFolderWatcher.h"
#include "Dev/Tools/Automation/IAutomationRuntime.h"
#include "Dev/Tools/Console/DebugKeyActionsSubsystem.h"
#include "Dev/Tools/DevToolsArguments.h"
#include "Dev/Tools/DevToolsHostSubsystem.h"
#include "Dev/Tools/FileWatch/FileChangeWatcher.h"
#include "Dev/Tools/Host/EditorModuleHeadlessSession.h"
#include "Dev/Tools/Host/ServerDebugControl.h"
#include "Dev/Tools/IDevToolsClientSubsystem.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Base/Module/IDevToolsModule.h"
#include "Engine/Base/Module/IGameModuleLoader.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/System/Config/DevOnlyArguments.h"
#include "Engine/System/Launch/Engine.h"
#include "Engine/System/Module/IHostModule.h"

#if SW_WITH_DYNAMIC_MODULES
    #include "Dev/Tools/Module/HotReload/DynamicGameModuleLoader.h"
    #include "Dev/Tools/Module/HotReload/ModuleHotReloadController.h"
    #include "Dev/Tools/Module/HotReload/ModuleHotReloadManager.h"
#endif

namespace sw
{
    namespace
    {
        // 시동 요약 로그가 읽는 엔진의 두 범위와 범위가 잰 초기화 시간.
        template <typename TName>
        constexpr UnboundPrivateField kStartupScopeField{};
        template <>
        constexpr PrivateField<&Engine::_sharedScope> kStartupScopeField<struct EngineSharedScope>{};
        template <>
        constexpr PrivateField<&Engine::_startup> kStartupScopeField<struct EngineStartupScope>{};
        template <>
        constexpr PrivateField<&SubsystemCollection::_listInitTiming> kStartupScopeField<struct ScopeInitTimings>{};

        /** @brief 시간 목록을 오래 걸린 순으로 `이름=ms` 로 잇습니다(1 ms 미만은 뺀다). */
        string describeInitTimings( vector<SubsystemCollection::SubsystemTiming> listTiming )
        {
            VectorUtil::sort( listTiming, []( const SubsystemCollection::SubsystemTiming& lhs, const SubsystemCollection::SubsystemTiming& rhs )
            { return lhs._micros > rhs._micros; } );
            StringBuilder text;
            for ( const SubsystemCollection::SubsystemTiming& timing : listTiming )
            {
                const int64 millis = timing._micros / constant::time::kMicrosecondsPerMillisecond;
                if ( millis < 1 )
                    break; // 오래 걸린 순이라 뒤는 모두 1 ms 미만이다
                if ( text.size() > 0 )
                    text.append( ", " );
                text.append( timing._pName ).append( '=' ).append( millis );
            }
            return text.toString();
        }

        /** @brief 개발 콘솔(게임 창 콘솔과 표준 입력 채널)입니다. 명령이 게임이 올린 개발 명령 · 변수를 부른다 — 게임 뒤에 서고 게임보다 먼저 내려간다. */
        class DevConsoleHostSubsystem final : public Subsystem
        {
        public:
            SW_SUBSYSTEM_NAME( "DevConsole", MemoryTag::EngineMisc );

            /** @brief @p pDevTools 는 개발 계층의 칸을 가리킨다 — 호스트 범위를 세울 때 채워지고, 이 서비스는 그 뒤에 선다. */
            DevConsoleHostSubsystem( DevToolsHostSubsystem* const& pDevTools, const utf8* pGameServiceName, HostType hostType )
                : _pDevTools{ pDevTools }
                , _arrDependency{ pGameServiceName }
                , _hostType{ hostType }
            {
            }

            SubsystemInitResult initializeSubsystem() override
            {
                _pDevTools->startConsole( _hostType );
                return SubsystemInitResult::Succeeded;
            }
            void                    shutdownSubsystem() override { _pDevTools->stopConsole(); }
            span<const utf8* const> getSubsystemDependencies() const override { return _arrDependency; }

        private:
            DevToolsHostSubsystem* const& _pDevTools;
            const utf8*                   _arrDependency[1]; ///< 게임 호스트 서비스 이름(프로그램 내내 사는 글)
            HostType                      _hostType;
        };

        /**
         * @class DevToolsModule
         * @brief 개발 구성의 개발 계층입니다 — 개발 도구 호스트(`DevToolsHostSubsystem`) 연결, 동적 모듈 구성이면 핫 리로드(`ModuleHotReloadController`), App 의 자동화 · 기동 측정을 듭니다.
         * @details 호스트는 같은 순서로 부른다 — `addToHostScope`(호스트 범위를 세울 때) → `attachFrameListener`(엔진 기동 뒤) → 호스트 서비스 `DevConsole` 의 콘솔 세우기 · 내리기 → `detach`(엔진 종료 앞).
         * @details 정적 모듈 구성(웹 · Android 개발 — `SW_STATIC_MODULES`)은 핫 리로드 컨트롤러(`Module/HotReload/`)를 짓지 않는다 — 리로드 창구는 리로드가 없다고 답한다.
         *          기동 단계표는 이 계층을 만든 때(호스트 `initialize` 의 첫 줄)부터 잰다.
         */
        class DevToolsModule final : public IDevToolsModule
        {
        public:
            DevToolsModule()
                : _start{ MonotonicClock::now() }
            {
                _startupPhases.begin();
            }

            void addToHostScope( SubsystemCollection& host, Engine& engine ) override
            {
                _pEngine = &engine;
                // 개발 도구 — 엔진 기동 확장(델리게이트)으로 걸어, 엔진이 기동 단계 범위를 채울 때 자기 서브시스템을 더한다(엔진은 무엇인지 모른다).
                _pDevTools = &host.emplaceSubsystem<DevToolsHostSubsystem>( _fileWatch );
                engine.setStartupExtension( _pDevTools->makeStartupExtension() );
                // 콘텐츠 폴더 감시 — 기능 · 게임의 데이터 다시 읽기가 범위에서 찾는다(배포에는 없다).
                [[maybe_unused]] const bool bFolderWatchBound = host.exposeMember<IDirectoryWatcher>( *_pDevTools, _pDevTools->getContentFolderWatcher() ); // 주인은 `DevToolsHostSubsystem` — 함께 지워진다
                SW_ASSERT( bFolderWatchBound );
                // 파일 감시 창구 — 에디터의 에셋 리로드가 찾아 건다. 주인은 이 계층이라 개발 도구보다 오래 산다.
                [[maybe_unused]] const bool bFileWatchBound = host.exposeMember<FileChangeWatcher>( *_pDevTools, _fileWatch );
                SW_ASSERT( bFileWatchBound );
            }

            void pollShellActions( RealSeconds deltaTime ) override
            {
                // 디버그 키(개발 콘솔 키 · 리로드 단축키)는 구성과 상관없이 이번 프레임 것으로 갱신한다 — 리로드 단축키를 요청으로 바꾸는 것만 동적 모듈 구성의 일이다.
                DebugKeyActionsSubsystem& debugKeys = engine::EngineScopeUtil::getSubsystem<DebugKeyActionsSubsystem>();
                debugKeys.update( engine::EngineScopeUtil::getSubsystem<InputSubsystem>(), deltaTime );
#if SW_WITH_DYNAMIC_MODULES
                _moduleReload.pollReloadActions( debugKeys, _hostType );
#endif
            }

#if SW_WITH_DYNAMIC_MODULES
            bool initializeModuleReload( uint8 targetMask, HostType hostType, const ProgramModule* pProgram, SubsystemCollection& host, ModuleLoaderSubsystem& moduleLibraryHost,
                                         ModuleCatalog& outCatalog, ModuleResolution& outResolution ) override
            {
                _hostType = hostType;
                return _moduleReload.initialize( targetMask, pProgram, host, moduleLibraryHost, _fileWatch, outCatalog, outResolution );
            }

            unique_ptr<IGameModuleLoader> createGameModuleLoader( IHostLoop& loop ) override
            {
                return make_unique<DynamicGameModuleLoader>( loop, getReloadManager() );
            }
            unique_ptr<IHostModule> createEditorHostModule( IHostLoop& loop ) override
            {
                // 에디터 호스트 모듈은 클라이언트 전용 소스에 있다(`Host/Client/`). 전용 서버에는 그 부분이 없다.
                IDevToolsClientSubsystem* const pClientSubsystem = _pDevTools->findClientSubsystem();
                if ( pClientSubsystem == nullptr )
                {
                    SW_LOG_ERROR_ID( "DevToolsModule.EnableEditorNeedsClient", "-EnableEditor needs the client part of the dev tools, which this host does not build" );
                    return nullptr;
                }
                return pClientSubsystem->createEditorHostModule( loop, *_pEngine, getReloadManager() );
            }
            void updateModuleReload() override { _moduleReload.update(); }
#else
            // 정적 모듈 구성은 모듈을 한 실행 파일에 링크해 리로드할 것이 없다(`Module/HotReload/` 를 짓지 않는다) — 루프는 정적 적재기로 링크된 표를 쓴다.
            bool initializeModuleReload( uint8, HostType hostType, const ProgramModule*, SubsystemCollection&, ModuleLoaderSubsystem&, ModuleCatalog&, ModuleResolution& ) override
            {
                _hostType = hostType;
                return true;
            }
            unique_ptr<IGameModuleLoader> createGameModuleLoader( IHostLoop& /*loop*/ ) override
            {
                internal::LowLevelReportUtil::reportContractViolation( SW_FUNCTION_SIGNATURE ); // 정적 구성의 루프는 정적 적재기를 직접 든다(`HostLaunch::makeHostLoop`)
                return nullptr;
            }
            unique_ptr<IHostModule> createEditorHostModule( IHostLoop& /*loop*/ ) override
            {
                // 에디터를 켜 달라는 실행을 에디터 없이 조용히 시작하지 않는다.
                SW_LOG_ERROR_ID( "DevToolsModule.EnableEditorNeedsEditorModule",
                                 "-EnableEditor needs the editor module, which a build with statically linked modules (Web, Android) does not have - run it from a desktop Dev build." );
                return nullptr;
            }
            void updateModuleReload() override {}
#endif

            bool runEditorModuleCommandlets( const CommandLine& commandLine ) override { return EditorModuleCommandlet::runRequested( commandLine ); }
            void attachFrameListener( Engine& engine ) override
            {
                _frameSubscription = engine.getFrameListeners().add( _pDevTools->makeFrameListener() );
                _pDevTools->attachDevFeatures();
            }
            void addConsoleHostService( SubsystemCollection& hostSubsystems, const utf8* pGameServiceName ) override
            {
                // 호스트 서비스 목록은 이름 의존으로만 정렬한다(형식 조회 칸 없이 목록에만 더한다).
                const ScopedMemoryTag memoryScope{ DevConsoleHostSubsystem::kSubsystemMemoryTag };
                (void)hostSubsystems.add( make_unique<DevConsoleHostSubsystem>( _pDevTools, pGameServiceName, _hostType ) );
            }
            unique_ptr<IServerDebugControl> createServerDebugControl( const ServerTickCountDelegate& tickCount ) override { return make_unique<ServerDebugControl>( tickCount ); }
            void                            detach() override
            {
                // 자동화 실행기는 엔진 범위와 함께 내려간다(스스로 프레임에서 뗀다) — 빌린 포인터만 놓는다.
                _pAutomation = nullptr;
                if ( _pDevTools != nullptr ) // 호스트 범위를 세우기 전에 기동이 멈춘 길
                    _pDevTools->detachDevFeatures();
                _frameSubscription.reset();
            }

            bool startAutomation( const CommandLine& commandLine ) override
            {
                _pAutomation = engine::EngineScopeUtil::findSubsystem<IAutomationRuntime>();
                if ( _pAutomation != nullptr )
                    return _pAutomation->start( *_pEngine, commandLine );
                string     value;
                const bool bAsked = commandLine.tryGetArgument( DevOnlyArguments::kScenario, value ) || commandLine.tryGetArgument( DevToolsArguments::kScenarioRecord, value );
                if ( bAsked )
                    SW_LOG_ERROR_ID( "DevToolsModule.ScenarioNeedsRunner", "-scenario / -scenario-record need the automation runner, which this configuration does not build" );
                return bAsked == false;
            }
            bool                                 isAutomationBusy() const override { return _pAutomation != nullptr && _pAutomation->isBusy(); }
            unique_ptr<IAutomationShutdownWatch> watchAutomationShutdown() override { return _pAutomation != nullptr ? _pAutomation->watchShutdown() : nullptr; }

            HostTaskResult runAfterHostSubsystems( const CommandLine& commandLine ) override
            {
                // 지금은 초상화 굽기 하나다. 렌더러가 없는 전용 서버에는 클라이언트 부분이 없다.
                IDevToolsClientSubsystem* const pClientSubsystem = _pDevTools->findClientSubsystem();
                return pClientSubsystem != nullptr ? pClientSubsystem->runPortraitBake( *_pEngine, commandLine ) : HostTaskResult::NotRequested;
            }

            void markStartupPhase( const utf8* pPhaseName ) override { _startupPhases.mark( pPhaseName ); }
            void logStartupPhases() override
            {
                // 시동 요약 한 줄 — 단계별 ms 와 오래 걸린 서브시스템(공용 범위 · 기동 범위).
                vector<SubsystemCollection::SubsystemTiming>        listTiming  = kStartupScopeField<ScopeInitTimings>.read( kStartupScopeField<EngineSharedScope>.read( *_pEngine ) );
                const vector<SubsystemCollection::SubsystemTiming>& listStartup = kStartupScopeField<ScopeInitTimings>.read( kStartupScopeField<EngineStartupScope>.read( *_pEngine ) );
                listTiming.insert( listTiming.end(), listStartup.begin(), listStartup.end() );
                SW_LOG_INFO_ID( "App.StartupPhasesHostScopeMs", "Startup phases: %# | subsystems: %#", _startupPhases.describe().c_str(), describeInitTimings( std::move( listTiming ) ).c_str() );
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
                return internal::LowLevelReportUtil::requireNonNull( _moduleReload.findModuleHotReloadManager(), SW_FUNCTION_SIGNATURE );
            }
#endif

        private:
            FileChangeWatcher      _fileWatch;           ///< 프로세스의 파일 감시 창구 — 개발 도구 · 핫 리로드가 빌려 써 맨 앞에 둔다(마지막에 사라진다)
            DevToolsHostSubsystem* _pDevTools = nullptr; ///< 호스트 범위의 개발 도구(`host` 소유 — 빌려 쓴다)
            Subscription           _frameSubscription;   ///< 개발 도구의 프레임 관찰 구독
#if SW_WITH_DYNAMIC_MODULES
            ModuleHotReloadController _moduleReload;
#endif
            Engine*              _pEngine     = nullptr;                 ///< 호스트의 엔진(`addToHostScope` — 호스트의 부팅 열 소유)
            IAutomationRuntime*  _pAutomation = nullptr;                 ///< 자동화 실행기(엔진 범위의 서브시스템 — 빌려 쓴다). 실행기를 짓지 않은 구성은 nullptr
            PhaseTimings         _startupPhases;                         ///< 기동 단계표(만든 때부터)
            MonotonicNanoseconds _start;                                 ///< 이 계층을 만든 시각(호스트 `initialize` 첫 줄 — 시작 시간의 기준)
            MonotonicNanoseconds _mainLoopStart{};                       ///< 메인 루프에 들어간 시각 — 첫 그림까지 걸린 시간의 기준
            uint32               _startupFrameCount = 0;                 ///< 로그로 찍은 첫 프레임 수
            HostType             _hostType          = HostType::Runtime; ///< 호스트 종류 — `initializeModuleReload` 가 받는다(셸 단축키 · 개발 콘솔보다 먼저 선다)
        };
    } // namespace

    SW_DEV_TOOLS_API unique_ptr<IDevToolsModule> createDevToolsModule()
    {
        return make_unique<DevToolsModule>();
    }
} // namespace sw
