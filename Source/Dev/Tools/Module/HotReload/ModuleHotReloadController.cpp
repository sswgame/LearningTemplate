#include "pch.h"

#include "Dev/Tools/Module/HotReload/ModuleHotReloadController.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/String/FormatString.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Dev/Tools/Automation/Interface/AutomationStepRegistry.h"
#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"
#include "Dev/Tools/Console/DebugKeyActionsSubsystem.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/DevToolsArguments.h"
#include "Dev/Tools/Module/HotReload/ModuleCompiler.h"
#include "Dev/Tools/Module/HotReload/ModuleHotReloadManager.h"
#include "Dev/Tools/Module/ModuleCatalogLoader.h"

#include "Engine/Base/CommandletRegistration.h"
#include "Engine/Base/Module/IModuleCompiler.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/System/Module/ModuleCatalog.h"
#include "Engine/System/Module/ModuleLoaderSubsystem.h"

#include "sw/config/ConfigConstants.h"
#include "sw/config/DefaultInputActions.gen.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

// 개발 도구(DevTools.dll)에만 있다 — 배포는 DevTools 를 짓지 않는다. 호스트는 개발 계층(`IDevToolsModule`)으로만 닿는다.
namespace sw
{
    namespace
    {
        /** @brief 개발 명령 `module.reload` 와 감시 값 `Module.*` 의 처리 함수입니다. 핫 리로드 컨트롤러는 호스트 범위에 걸려 있어 엔진 범위에서 올라가 찾습니다. */
        struct ModuleHotReloadControllerInternal
        {
            /** @brief 매니저가 살아 있는 컨트롤러입니다. 범위에 없거나(엔진 밖) 씬 뒤 훅이 매니저를 내렸으면 nullptr 입니다. */
            static const ModuleHotReloadController* findController()
            {
                const ModuleHotReloadController* pController = engine::EngineScopeUtil::findSubsystem<ModuleHotReloadController>();
                const bool                       bLive       = pController != nullptr && pController->findModuleHotReloadManager() != nullptr;
                return bLive ? pController : nullptr;
            }

            /** @brief `findController` 의 매니저입니다. */
            static const ModuleHotReloadManager* findManager()
            {
                const ModuleHotReloadController* pController = findController();
                return pController != nullptr ? pController->findModuleHotReloadManager() : nullptr;
            }

            /** @brief `module.reload <모듈>` — 그 모듈과 그것에 의존하는 모듈의 리로드를 예약합니다(리로드는 이후 프레임에서 끝납니다. 끝은 `Module.ReloadPending` 으로 봅니다). */
            static DevCommandResult runReloadModule( const vector<string>& listArgument )
            {
                ModuleHotReloadController* pController = engine::EngineScopeUtil::findSubsystem<ModuleHotReloadController>();
                const bool                 bQueued     = pController != nullptr && pController->queueReload( listArgument[0].c_str() );
                if ( bQueued == false )
                    return DevCommandFailure::makeFormat( "no loaded module '%#'", listArgument[0].c_str() );
                return DevCommandReply::okFormat( "reload of %# queued", listArgument[0].c_str() );
            }

            [[nodiscard]] static bool readReloadCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const ModuleHotReloadManager* pManager = findManager();
                if ( pManager == nullptr )
                    return false;
                outValue = static_cast<float64>( pManager->getCompletedReloadCount() );
                return true;
            }

            /** @brief 감시 값 `Module.ReloadPending` — `module.reload` 로 예약한 리로드가 아직 끝나지 않았으면 1 입니다(`WaitUntil … equals="0"` 으로 기다린다). */
            [[nodiscard]] static bool tryGetReloadPending( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const ModuleHotReloadController* pController = findController();
                if ( pController == nullptr )
                    return false;
                outValue = pController->isReloadPending() ? 1.0 : 0.0;
                return true;
            }

            /** @brief 예약한 리로드가 끝나지 않은 동안 시나리오 시계를 잡는다 — 리로드는 벽시계 디바운스(300 ms)와 빌드 · 복사를 거쳐 끝나 프레임 수로는 기다릴 수 없다(빠른 Release 는 600 프레임이 300 ms 안에 지나갔다). */
            static AutomationReadiness getReloadReadiness()
            {
                const ModuleHotReloadController* pController = findController();
                const bool                       bPending    = pController != nullptr && pController->isReloadPending();
                return bPending ? AutomationReadiness::waiting( 0, "a queued module reload has not finished" ) : AutomationReadiness::ready();
            }

            [[nodiscard]] static bool readGraphBroken( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const ModuleHotReloadManager* pManager = findManager();
                if ( pManager == nullptr )
                    return false;
                outValue = pManager->isGraphBroken() ? 1.0 : 0.0;
                return true;
            }

            [[nodiscard]] static bool readBindingsOk( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const ModuleHotReloadManager* pManager = findManager();
                if ( pManager == nullptr )
                    return false;
                outValue = pManager->validateModuleBindings() ? 1.0 : 0.0;
                return true;
            }
        };

        /** @brief `ModuleHotReloadController` 가 예약한 일의 종류입니다(교체만 · 다시 지은 뒤 교체). */
        ENUM()
        enum class ReloadRequestType : uint8
        {
            Reload,  ///< `queueReload` — 이미 지은 이미지를 갈아 끼운다
            Rebuild, ///< `queueRebuild` — 다시 짓고, 빌드가 성공하면 갈아 끼운다
        };
    } // namespace

    SW_DEV_COMMAND( ReloadModule, "module.reload", "module.reload <module>", "Queue a hot reload of a loaded module and the modules that depend on it (e.g. SWGame)",
                    &ModuleHotReloadControllerInternal::runReloadModule );
    // 활동 수 없음(둘 다): 리로드는 원본이 조용해지기(디바운스)를 기다린 뒤 `update` 한 번에 섀도 복사 · 로드 · 재생성을 동기로 끝낸다 — 프레임 사이에 보일 중간 진척이 없다.
    SW_AUTOMATION_WALL_WATCH( moduleReloadCount, "Module.ReloadCount", "Hot reload cascades that finished successfully since the process started",
                              &ModuleHotReloadControllerInternal::readReloadCount, nullptr, Simulation );
    SW_AUTOMATION_WALL_WATCH( moduleReloadPending, "Module.ReloadPending", "1 while a reload queued by module.reload has not finished (0 once it succeeded or failed, or the graph broke - Module.ReloadCount rises only on success)",
                              &ModuleHotReloadControllerInternal::tryGetReloadPending, nullptr, Simulation );
    SW_STATIC_REGISTRATION( AutomationBlocker, moduleReloadPending, "ModuleReload", &ModuleHotReloadControllerInternal::getReloadReadiness, AutomationBlockScope::Clock );
    SW_AUTOMATION_WATCH( moduleGraphBroken, "Module.GraphBroken", "1 when a failed reload blocked the module graph (restart needed), else 0",
                         &ModuleHotReloadControllerInternal::readGraphBroken, Simulation );
    SW_AUTOMATION_WATCH( moduleBindingsOk, "Module.BindingsOk", "1 when every loaded module is bound to the dependency images the manager holds now, else 0",
                         &ModuleHotReloadControllerInternal::readBindingsOk, Simulation );

    struct ModuleHotReloadController::State
    {
        unique_ptr<ModuleHotReloadManager> _moduleHotReloadManager;
        /** @brief 자신을 건 호스트 범위입니다(소유하지 않는다). 씬 뒤 훅이 여기서 자신을 풉니다. */
        SubsystemCollection* _pHostScope = nullptr;
        /** @brief `queueRebuild` 가 처음 부를 때 만드는 컴파일러입니다(빌드 시작 · 끝을 매니저의 빌드 감시에 알린다). 매니저보다 먼저 놓는다(소멸이 도는 빌드를 기다린다). */
        unique_ptr<IModuleCompiler> _rebuildCompiler;
        /**
         * @brief 예약한 리로드가 끝났다고 볼 끝난 연쇄 수입니다(예약 때의 `getFinishedReloadCount` + 1). 0 이면 예약한 적이 없다.
         *        진 리로드도 센다 — 성공 수로 보면 준비 실패 · 배치 거절에서 `Module.ReloadPending` 이 1 로 남아 시나리오 시계가 멈춘다.
         */
        uint32 _reloadTargetCount = 0;
        /** @brief 마지막 예약의 종류입니다 — 다시 짓기(`queueRebuild`)면 컴파일러의 빌드 상태가 끝을 정한다. */
        ReloadRequestType _requestType = ReloadRequestType::Reload;
    };

    ModuleHotReloadController::ModuleHotReloadController()
        : _pState{ make_unique<State>() }
    {
    }

    ModuleHotReloadController::~ModuleHotReloadController() = default;

    bool ModuleHotReloadController::initialize( uint8 targetMask, const ProgramModule* pProgram, SubsystemCollection& hostScope, ModuleLoaderSubsystem& moduleLibraryHost, FileChangeWatcher& fileWatch,
                                                ModuleCatalog& outCatalog, ModuleResolution& outResolution )
    {
        // 무엇을 로드할지는 모듈 매니페스트가 정한다(App 은 빌드가 담은 모든 대상, 전용 서버는 Server 대상, 도구 프로그램은 그 대상 가운데 제 모듈과 의존).
        if ( ModuleCatalogLoader::loadAndResolve( targetMask, outCatalog, outResolution ) == false )
            return false;
        if ( pProgram != nullptr )
        {
            const expected<void> added = outCatalog.addProgramModule( *pProgram, outResolution );
            if ( added.has_value() == false )
            {
                SW_LOG_ERROR_ID( "ModuleHotReloadController.ProgramModuleUnresolved", "Program module %#: %#", pProgram->_pName, added.error() );
                return false;
            }
        }
        const CommandLine& commandLine = engine::EngineScopeUtil::getSubsystem<CommandLine>();
        // 테스트 자식(자식 역할 · 격리 케이스)은 그 케이스가 등록된 모듈과 그 의존만 연다 — 엔진 · 개발 도구의 케이스면 하나도 열지 않는다.
        string childModule;
        if ( commandLine.readText( DevToolsArguments::kTestChildModule, childModule ) )
            outResolution.keepOnly( outCatalog, childModule );
        moduleLibraryHost.setResolution( outResolution );

        // 여는 방법은 청해진 헤드리스 작업의 등록 줄이 정한다. 대개 리로드할 프레임이 없어 원본을 바로 열고, 자식 App 을 띄워 기다리는 작업은 자식의 다시 짓기를 막지 않게 복사본으로 연다.
        // 도구 프로그램은 언리얼 Program 타깃처럼 라이브 코딩이 없다 — 원본을 연다(프로그램 모듈이 이름으로 링크한 의존과 같은 이미지).
        const ModuleOpenMode openMode      = pProgram != nullptr ? ModuleOpenMode::Direct : CommandletRegistration::findModuleOpenMode( commandLine );
        _pState->_moduleHotReloadManager   = make_unique<ModuleHotReloadManager>( fileWatch, openMode, make_unique<BuiltModuleImageSource>() );
        _pState->_pHostScope               = &hostScope;
        [[maybe_unused]] const bool bBound = hostScope.registerBorrowed( this ); // 개발 명령 `module.reload` · 감시 값 `Module.*` 가 엔진 범위에서 올라가 찾는다
        SW_ASSERT( bBound );
        // 모듈 DLL 을 언로드할 수 있는 곳은 "씬은 사라졌고 서비스는 아직 있는" 좁은 구간뿐이다. 호스트 범위의 모듈 라이브러리 창구가 엔진 종료 안에서 그 자리를 부른다.
        moduleLibraryHost.registerScenesReleasedDelegate( SW_DELEGATE_LAMBDA( Delegate<void()>, [this]()
        {
            if ( _pState->_pHostScope != nullptr )
                _pState->_pHostScope->unregisterBorrowed<ModuleHotReloadController>();
            _pState->_pHostScope = nullptr;
            _pState->_rebuildCompiler.reset(); // 매니저에 빌드 끝을 알리는 컴파일러를 매니저보다 먼저 내린다
            if ( _pState->_moduleHotReloadManager != nullptr )
                _pState->_moduleHotReloadManager->shutdown();
        } ) );
        return true;
    }

    void ModuleHotReloadController::requestReload( const utf8* pModuleName )
    {
        if ( _pState->_moduleHotReloadManager != nullptr )
            _pState->_moduleHotReloadManager->queueReload( pModuleName );
    }

    void ModuleHotReloadController::pollReloadActions( const DebugKeyActionsSubsystem& debugKeys, HostType hostType )
    {
        // 디버그 키는 개발 계층(`DevToolsModule::pollShellActions`)이 이번 프레임 것으로 갱신했다. 모듈을 다시 로드하는 장치는 호스트에 있다. 디버그 키 맵에는 "이 액션이 눌렸나"만 묻는다.
        if ( debugKeys.wasActionTriggered( &DebugKeyActionNames::_pReloadGame ) )
        {
            requestReload( config::kTargetGameModule );
            SW_LOG_INFO_ID( "App.ForceSWGameReload", "%#: force SWGame reload", DefaultInputActions::kReloadGame );
        }
        if ( hostType == HostType::Editor && debugKeys.wasActionTriggered( &DebugKeyActionNames::_pReloadEditor ) ) // 에디터를 올리는 App 만 — 배포본엔 리로드가 없다
        {
            requestReload( config::kTargetEditorModule );
            SW_LOG_INFO_ID( "App.ForceEditorModuleReload", "%#: force EditorModule reload", DefaultInputActions::kReloadEditor );
        }
    }

    void ModuleHotReloadController::update()
    {
        if ( _pState->_moduleHotReloadManager != nullptr )
            _pState->_moduleHotReloadManager->update();
    }

    ModuleHotReloadManager* ModuleHotReloadController::findModuleHotReloadManager() const
    {
        return _pState->_moduleHotReloadManager.get();
    }

    bool ModuleHotReloadController::queueReload( const utf8* pModuleName )
    {
        ModuleHotReloadManager* const pManager = _pState->_moduleHotReloadManager.get();
        if ( pManager == nullptr || pManager->getModuleHandle( pModuleName ).isValid() == false )
            return false;
        _pState->_reloadTargetCount = pManager->getFinishedReloadCount() + 1;
        _pState->_requestType       = ReloadRequestType::Reload;
        pManager->queueReload( pModuleName );
        return true;
    }

    bool ModuleHotReloadController::queueRebuild( const utf8* pModuleName )
    {
        ModuleHotReloadManager* const pManager = _pState->_moduleHotReloadManager.get();
        if ( pManager == nullptr || pManager->getModuleHandle( pModuleName ).isValid() == false )
            return false;
        if ( _pState->_rebuildCompiler == nullptr )
            _pState->_rebuildCompiler = make_unique<ModuleCompiler>( pManager->getBuildWatch() );
        // 빌드 성공은 다음 `update` 에서 교체로 이어진다(매니저가 빌드 끝을 받아 그 모듈을 다시 올린다) — 끝을 볼 끝난 연쇄 수는 빌드를 시작한 때의 수 + 1 이다.
        const uint32 targetCount = pManager->getFinishedReloadCount() + 1;
        if ( _pState->_rebuildCompiler->compileModule( pModuleName ) == false )
            return false; // 이미 빌드 중이다 — 예약을 바꾸지 않는다
        _pState->_reloadTargetCount = targetCount;
        _pState->_requestType       = ReloadRequestType::Rebuild;
        return true;
    }

    bool ModuleHotReloadController::isReloadPending() const
    {
        const ModuleHotReloadManager* const pManager = _pState->_moduleHotReloadManager.get();
        if ( pManager == nullptr || _pState->_reloadTargetCount == 0 )
            return false;
        if ( _pState->_requestType == ReloadRequestType::Rebuild && _pState->_rebuildCompiler != nullptr )
        {
            if ( _pState->_rebuildCompiler->isCompiling() )
                return true;
            if ( _pState->_rebuildCompiler->getBuildState() != RunState::Succeeded )
                return false; // 다시 짓기가 실패했다(또는 취소) — 교체는 없고 옛 이미지로 돈다
        }
        return pManager->getFinishedReloadCount() < _pState->_reloadTargetCount && pManager->isGraphBroken() == false;
    }

    AbsolutePath BuiltModuleImageSource::getModuleFolder() const
    {
        return DynamicLibrary::getModuleFolder();
    }

    AbsolutePath BuiltModuleImageSource::findModulePath( string_view moduleName ) const
    {
        return DynamicLibrary::findModuleLibraryPath( moduleName );
    }

    bool BuiltModuleImageSource::writeShadowCopy( const ShadowCopyParams& params, ShadowCopySerials& inoutSerials, ShadowLibraryNameState& inoutLibraryName, AbsolutePath& outShadowPath )
    {
        return ModuleShadowCopy::writeShadowCopy( params, inoutSerials, inoutLibraryName, outShadowPath );
    }

    ModuleLibrary BuiltModuleImageSource::openLibrary( string_view moduleName, const AbsolutePath& libraryPath )
    {
        return ModuleLibrary::open( moduleName, libraryPath );
    }
} // namespace sw

#include "Core/Module/DynamicLibrary.h"
#include "Core/Path/AbsolutePath.h"

#include "Dev/Tools/Module/HotReload/ModuleShadowCopy.h"
#include "Dev/Tools/Module/ModuleLibrary.h"

#include "ModuleHotReloadController.cpp.gen.inl"
