#include "pch.h"

#include "Host/GameHost/HostLaunch.h"

#include "Core/Base/BuildConfig.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/System/Module/IHostModule.h"

#include "Host/GameHost/GameHostLoop.h"

namespace sw
{
    namespace
    {
        /**
         * @brief 모르는 `-gv_*` 키를 경고합니다. 파서는 모듈이 선언하기 전이라 모르는 키를 보류 테이블에 남긴다 — 모두 선 뒤에도 가져간 곳이 없으면 오타다.
         * @details 보류 키를 남겨 둬 핫 리로드로 추가된 모듈도 등록 뒤 값을 가져갈 수 있게 한다.
         */
        void warnUnknownGlobalOverrides( const CommandLine& commandLine )
        {
            const vector<string> listPendingName = commandLine.collectPendingGlobalNames();
            for ( const string& pendingName : listPendingName )
            {
                if ( engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>().findVariable( pendingName ) == nullptr )
                    SW_LOG_WARNING_ID( "HostSubsystems.NoSuchGlobalVariable", "%#: no such global variable. Ignored", pendingName.c_str() );
            }
        }
    } // namespace

    HostLaunch::HostLaunch()
        : _host{}
        , _pModuleLoader{ nullptr }
        , _stateStore{}
        , _pDevToolsModule{ nullptr }
        , _engine{}
        , _hostLoop{ nullptr }
        , _moduleCatalog{}
        , _moduleResolution{}
        , _hostSubsystems{}
    {
    }

    HostLaunch::~HostLaunch() = default;

    bool HostLaunch::initializeHostScope( ModuleTypeLoaderDelegate moduleTypeLoader, const utf8* pHostName, unique_ptr<IDevToolsModule> pDevToolsModule )
    {
        // 개발 도구(엔진 기동 확장 · 콘텐츠 폴더 감시)와 모듈 라이브러리 창구 · 맡김 칸을 걸고 범위를 초기화한다.
        // 개발 계층은 개발 구성에만 있고 배포에는 없다 — 어긋나면 폴백 없이 멈춘다(개발 구성인데 핫 리로드 · 개발 도구 없이 서지 않는다).
        if ( ( pDevToolsModule != nullptr ) == build::kShipping )
        {
            SW_LOW_LEVEL_ERROR_ID( "HostLaunch.DevLayerMismatch", "[%s] the dev layer must be given in development builds and absent in shipping (given: %d)", pHostName, pDevToolsModule != nullptr ? 1 : 0 ); // 로거 앞이다
            return false;
        }
        _pDevToolsModule = std::move( pDevToolsModule );
        if ( _pDevToolsModule != nullptr )
            _pDevToolsModule->addToHostScope( _host, _engine );
        {
            const ScopedMemoryTag memoryScope{ ModuleLoaderSubsystem::kSubsystemMemoryTag };
            _pModuleLoader = &_host.emplaceSubsystem<ModuleLoaderSubsystem>( std::move( moduleTypeLoader ) );
        }
        [[maybe_unused]] const bool bBound = _host.registerBorrowed<IModuleStateTable>( &_stateStore );
        SW_ASSERT( bBound );
        // 이 범위의 서브시스템은 초기화할 일이 없다(창구는 델리게이트만 들고, 자동화 실행기는 엔진이 선 뒤 `begin` 으로 시작한다) — 로거 앞이라 낮은 층 보고(stderr 에 동기로)로 알린다.
        if ( _host.initializeAll( SubsystemHostMask::All ) == false )
        {
            SW_LOW_LEVEL_ERROR_ID( "HostLaunch.HostScopeFailed", "[%s] host scope failed: %s", pHostName, _host.getError().c_str() );
            _pModuleLoader = nullptr;
            return false;
        }
        return true;
    }

    void ModuleStateTable::store( string_view key, vector<uint8>&& bytes )
    {
        _mapStored[string{ key }] = std::move( bytes );
    }

    bool ModuleStateTable::take( string_view key, vector<uint8>& outBytes )
    {
        const auto it = _mapStored.find( key );
        if ( it == _mapStored.end() )
            return false;
        outBytes = std::move( it->second );
        _mapStored.erase( it );
        return true;
    }

    HostLaunch::EngineStart HostLaunch::initializeEngine( int32 argc, utf8* pArgv[], SubsystemHostMask host )
    {
        if ( _engine.initialize( argc, pArgv, host, &_host ) == false )
        {
            SW_LOG_ERROR_ID( "HostLaunch.EngineInitializationFailed", "Engine initialization failed" );
            return EngineStart::Failed;
        }
        // 엔진이 섰다 — 개발 도구의 프레임 훅을 붙인다(씬 틱 뒤 HUD · 콘솔, 프레임 끝에 셰이더 재컴파일 · 단축키 · 설정 리로드).
        // 코어 범위에서 끝난 실행(Core 자식 역할 · 크래시 보고)은 기동 단계가 없어 붙일 곳이 없다.
        if ( _pDevToolsModule != nullptr && _engine.getConfigSubsystem() != nullptr )
            _pDevToolsModule->attachFrameListener( _engine );
        // 작업이 실패했으면 기동 실패다. 그래야 종료 코드가 0 이 아니고, 이 프로세스를 실행하는 빌드(CookAssets 타깃) · `build_package.py` 가 "쿠킹하지 못했다" 는 사실을 알 수 있다.
        if ( _engine.isHeadless() )
            return _engine.hasCommandletFailed() ? EngineStart::Failed : EngineStart::Headless;
        return EngineStart::Ready;
    }

    bool HostLaunch::loadModuleLibraries( uint8 targetMask, HostType hostType, const ProgramModule* pProgram )
    {
        // 모듈 호스트 · 감시자 · 매니페스트는 엔진 기반의 일이다. 모듈 본체의 로드는 루프의 적재기가 그 모듈 종류의 태그로 건다.
        const ScopedMemoryTag memoryScope{ kMemoryTag };
        // 모듈 매니페스트 · 핫 리로드 컨트롤러는 개발 계층의 일이다 — 배포는 계층이 없고, 정적 모듈 구성(웹 · Android 개발)의 계층은 리로드 없이 답한다.
        if ( _pDevToolsModule != nullptr && _pDevToolsModule->initializeModuleReload( targetMask, hostType, pProgram, _host, *_pModuleLoader, _moduleCatalog, _moduleResolution ) == false )
            return false;
        // 루프를 만들지 못하면(이유는 개발 계층이 남긴다) 폴백 없이 멈춘다.
        _hostLoop = makeHostLoop( hostType );
        if ( _hostLoop == nullptr )
            return false;
        return _hostLoop->loadModuleLibraries( _moduleCatalog, _moduleResolution );
    }

    unique_ptr<GameHostLoop> HostLaunch::makeHostLoop( HostType hostType ) const
    {
        // 배포는 개발 계층이 없고 정적 적재기를 든 루프 하나다(에디터가 없어 @p hostType 를 보지 않는다).
        IDevToolsModule* const pDevToolsModule = findDevToolsModule();
        if ( pDevToolsModule == nullptr )
            return GameHostLoop::makeStatic();
        // 정적 모듈 구성(웹 · Android 개발)은 리로드 매니저가 없어 정적 적재기를 든다. 동적 구성의 적재기는 개발 계층이 만든다(DevTools 의 `DynamicGameModuleLoader`).
        unique_ptr<GameHostLoop> loop = build::kStaticModules ? GameHostLoop::makeStatic() : make_unique<GameHostLoop>( *pDevToolsModule );
        if ( hostType != HostType::Editor )
            return loop;
        // 에디터를 켜 달라는 실행을 에디터 없이 조용히 시작하지 않는다. 아직 아무것도 올리지 않은 루프라 그대로 놓아도 된다.
        unique_ptr<IHostModule> hostModule = pDevToolsModule->createEditorHostModule( *loop );
        if ( hostModule == nullptr )
            loop = nullptr;
        else
            loop->setHostModule( std::move( hostModule ) );
        return loop;
    }

    void HostLaunch::addDevConsoleHostSubsystem()
    {
        if ( IDevToolsModule* const pDevToolsModule = findDevToolsModule() )
            pDevToolsModule->addConsoleHostService( _hostSubsystems, kGameHostSubsystemName );
    }

    void HostLaunch::addGameHostSubsystem( GenericWindow* pWindow, span<const utf8* const> listDependency )
    {
        // 게임(과 에디터) 인스턴스는 게임 호스트 루프가 만든다(라이브러리는 `loadModuleLibraries` 가 이미 올렸다).
        (void)_hostSubsystems.addStep(
            kGameHostSubsystemName, kMemoryTag, listDependency, [this, pWindow]()
        {
            const Engine& engine = getEngine();
            if ( _hostLoop == nullptr || _hostLoop->initialize( engine.getRHI(), pWindow, engine.getEngineRenderer() ) == false )
            {
                SW_LOG_ERROR_ID( "HostLaunch.GameModuleCouldNotStart", "The game module could not be started" );
                return false;
            }
            // 시나리오 체인이 단계마다 게임을 처음부터 다시 세운다(`AutomationSessionSubsystem::startStage` 가 `engine::EngineScopeUtil::findSubsystem<IHostLoop>()` 로 찾는다).
            return getHostScope().registerBorrowed<IHostLoop>( _hostLoop.get() );
        }, [this]()
        {
            getHostScope().unregisterBorrowed<IHostLoop>();
            // 에디터 shutdown 이 씬 뷰 · 게임 뷰 RT 를 놓을 때 렌더 스레드와 RHI 디바이스를 쓴다. 호스트 서비스는 엔진 종료 앞에서 내려간다.
            // 에디터 렌더 훅은 에디터 호스트 모듈이 스스로 뗀다(소멸자 — 렌더 스레드가 사라진 객체를 부르지 않는다).
            if ( _hostLoop != nullptr )
                _hostLoop->shutdown();
            _hostLoop.reset();
            // 되찾을 인스턴스가 더 없다. 에디터가 내려가며 맡긴 것(되돌리기 기록은 씬 크기를 따라 수십 MB)이 프로세스 끝까지 남지 않게 비운다.
            _stateStore = ModuleStateTable{};
        } );
    }

    bool HostLaunch::startHostSubsystems()
    {
        const CommandLine* pCommandLine = _engine.getCommandLine();
        if ( pCommandLine == nullptr )
            return false;
        if ( _hostSubsystems.initializeAll( SubsystemHostMask::All ) == false )
        {
            SW_LOG_ERROR_ID( "HostSubsystems.FailedStart", "Host subsystems failed to start: %#", _hostSubsystems.getError().c_str() );
            return false;
        }
        SW_LOG_INFO_ID( "HostSubsystems.Up", "Host subsystems up: %#", describeHostSubsystemOrder().c_str() );
        // 모듈 · 게임이 모두 선 지금까지 가져간 곳이 없는 `-gv_*` 는 오타다.
        warnUnknownGlobalOverrides( *pCommandLine );
        return true;
    }

    string HostLaunch::describeHostSubsystemOrder() const
    {
        string text;
        StringUtil::appendJoined( text, _hostSubsystems.getInitializedIndices(), " > ", [this]( const uint32 index )
        { return _hostSubsystems.getSubsystem( index ).getSubsystemName(); } );
        return text;
    }

    void HostLaunch::updateModuleReload()
    {
        if ( _pDevToolsModule != nullptr )
            _pDevToolsModule->updateModuleReload();
    }

    void HostLaunch::stopHostSubsystems()
    {
        _hostSubsystems.destroyAll();
        // 헤드리스 부팅은 라이브러리만 올리고 호스트 서브시스템(게임)을 세우지 않는다 — 라이브러리를 쥔 게임 호스트 루프는 엔진(모듈 라이브러리 종료 단계)보다 먼저 놓는다.
        _hostLoop.reset();
    }

    ProcessExitCode HostLaunch::shutdownEngine()
    {
        if ( _pDevToolsModule != nullptr )
            _pDevToolsModule->detach(); // 개발 도구는 엔진 서비스를 빌려 쓴다 — 엔진보다 먼저 뗀다
        const ProcessExitCode exitCode = _engine.getExitCode();
        _engine.shutdown( _host );
        _pModuleLoader = nullptr;
        return exitCode;
    }
} // namespace sw
