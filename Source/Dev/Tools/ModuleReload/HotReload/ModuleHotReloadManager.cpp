#include "pch.h"

#include "Dev/Tools/ModuleReload/HotReload/ModuleHotReloadManager.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/PlatformOSHeaders.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Container/DependencyGraph.h"
#include "Core/Container/unordered_set.h"
#include "Core/Event/EventDispatcherSubsystem.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Module/DynamicLibrary.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Tools/AssetReload/HotReloadKind.h"
#include "Dev/Tools/AssetReload/HotReloadTrackerSubsystem.h"
#include "Dev/Tools/FileWatch/FileChangeWatcher.h"
#include "Dev/Tools/ModuleReload/HotReload/IReloadableModuleClient.h"
#include "Dev/Tools/ModuleReload/HotReload/ModuleCallGuard.h"
#include "Dev/Tools/ModuleReload/HotReload/ModuleCompiler.h"
#include "Dev/Tools/ModuleReload/HotReload/ModuleLibraryPatch.h"

#include "Engine/Base/CommandletRegistration.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Module/EngineABIDigest.h"
#include "Engine/Module/ModuleRegistrarHeads.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Scene/SceneSubsystem.h"

#include "sw/config/ConfigConstants.h"

#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct ModuleHotReloadManagerInternal
        {
#if defined( SW_PLATFORM_WINDOWS )
            /**
             * @brief 모듈 @p module 이 DLL @p dependencyFileName(예: `GameFramework.dll`)을 어느 라이브러리에 바인딩했는지 import 테이블에서 읽습니다.
             * @details import 는 로드할 때 해석되므로 IAT 첫 항목이 가리키는 주소의 모듈이 바인딩된 라이브러리다(모듈 라이브러리에는 지연 import 가 없다.
             *          이 매니저가 그런 라이브러리를 거절한다). 리눅스는 import 테이블에서 바인딩을 읽을 수 없어 심볼로 판단한다(`isBoundTo`).
             * @return 바인딩된 라이브러리의 OS 값입니다. 그 DLL 을 import 하지 않으면 nullptr 입니다.
             */
            static const void* findBoundImportLibrary( DynamicLibraryView module, string_view dependencyFileName )
            {
                const IMAGE_NT_HEADERS* pNt = static_cast<const IMAGE_NT_HEADERS*>( DynamicLibrary::findImageNtHeaders( module.getOSHandle() ) );
                if ( pNt == nullptr )
                    return nullptr;
                const uint8* pBase = static_cast<const uint8*>( module.getOSHandle() );

                const IMAGE_DATA_DIRECTORY& importDir = pNt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
                if ( importDir.VirtualAddress == 0 )
                    return nullptr;
                for ( const IMAGE_IMPORT_DESCRIPTOR* pDesc = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>( pBase + importDir.VirtualAddress ); pDesc->Name != 0; ++pDesc )
                {
                    const utf8* pName = reinterpret_cast<const utf8*>( pBase + pDesc->Name );
                    if ( StringUtil::equals( string_view{ pName }, dependencyFileName, TextCase::IgnoreCase ) == false )
                        continue;
                    const IMAGE_THUNK_DATA* pThunk = reinterpret_cast<const IMAGE_THUNK_DATA*>( pBase + pDesc->FirstThunk );
                    if ( pThunk->u1.Function == 0 )
                        return nullptr;
                    HMODULE hBound = nullptr;
                    GetModuleHandleExW( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>( pThunk->u1.Function ), &hBound );
                    return hBound;
                }
                return nullptr;
            }
#endif

            /**
             * @brief 두 모듈 이름이 같은 모듈 파일을 가리키는지 봅니다.
             * @details Windows 파일 시스템은 대소문자를 가리지 않아 'gameframework' 도 GameFramework.dll 을 엽니다. 그래서 거기서는 대소문자를
             *          무시하고 비교합니다. 그렇지 않으면 철자만 바꿔 공용 모듈 거절을 지나갑니다. 리눅스는 파일 이름이 대소문자를 가리므로 그대로 비교합니다.
             */
            static bool isSameModuleName( string_view lhs, string_view rhs )
            {
#if defined( SW_PLATFORM_WINDOWS )
                return StringUtil::equals( lhs, rhs, TextCase::IgnoreCase );
#else
                return lhs == rhs;
#endif
            }

            /**
             * @brief 모듈 @p module 이 의존 @p dependencyName 을 @p expected 라이브러리에 묶었는지 봅니다.
             * @param dependencyFileName (Windows) 모듈의 import 표가 그 의존을 부르는 이름입니다(세대 이름 — `ModuleShadowCopy::writeShadowCopy`).
             * @param pOutActual   모듈이 실제로 묶인 쪽입니다(로그용). 그 의존을 import 하지 않으면 nullptr 입니다.
             * @param pOutExpected 비교한 기준입니다(로그용).
             * @return 아직 묶이지 않았거나 @p expected 에 묶였으면 true 입니다.
             * @details 리눅스는 import 표에서 결속을 읽을 수 없어서, 의존 모듈마다 박힌 다이제스트 상수를 모듈의 검색 범위(자기 + 자기 의존)에서
             *          찾습니다. `dlsym( module, ... )` 이 돌려주는 주소는 그 모듈이 실제로 묶인 의존의 것입니다.
             */
            static bool isBoundTo( DynamicLibraryView module, string_view dependencyName, string_view dependencyFileName, DynamicLibraryView expected, const void*& pOutActual,
                                   const void*& pOutExpected )
            {
#if defined( SW_PLATFORM_WINDOWS )
                (void)dependencyName;
                pOutExpected = expected.getOSHandle();
                pOutActual   = findBoundImportLibrary( module, dependencyFileName );
                return pOutActual == nullptr || pOutActual == pOutExpected;
#elif defined( SW_PLATFORM_LINUX )
                (void)dependencyFileName;
                fixed_string<constant::buffer::kMax256> digestSymbolName;
                digestSymbolName.assignFormat( "sw_moduleEngineABIDigest_%#", dependencyName );
                pOutExpected = expected.findSymbol( digestSymbolName.view() );
                pOutActual   = nullptr;
                // 다이제스트가 없는 모듈(정적 링크 · 다이제스트를 박기 전 빌드)은 가릴 방법이 없다. 어긋남으로 보지 않는다.
                if ( pOutExpected == nullptr )
                    return true;
                pOutActual = module.findSymbol( digestSymbolName.view() );
                return pOutActual == nullptr || pOutActual == pOutExpected;
#else
                (void)module;
                (void)dependencyName;
                (void)dependencyFileName;
                (void)expected;
                pOutActual   = nullptr;
                pOutExpected = nullptr;
                return true;
#endif
            }

            /**
             * @brief 섀도 복사 없이 여는 라이브러리 파일 @p modulePath 를 열어도 되는지 봅니다(엔진 ABI 다이제스트 · 지연 import).
             * @details 섀도 복사본(`ModuleShadowCopy::writeShadowCopy`)과 같은 이유로 로드하기 전에 본다 — 다이제스트가 없거나 다르면 정적 초기화가 돌기 전에 거절한다.
             */
            [[nodiscard]] static bool isLibraryFileUsable( string_view moduleName, const AbsolutePath& modulePath )
            {
                vector<uint8> bytes;
                if ( ModuleShadowCopy::readModuleFile( modulePath, bytes ) == false )
                {
                    SW_LOG_ERROR_ID( "ModuleHotReloadManager.FailedReadModuleFile", "Failed to read the module %# (locked)", modulePath.str() );
                    return false;
                }
                string moduleDigest;
                if ( ModuleLibraryPatch::findEngineABIDigest( bytes, moduleDigest ) == false || moduleDigest != engine::getEngineABIDigest() )
                {
                    SW_LOG_ERROR_ID( "ModuleHotReloadManager.ModuleFileBuiltAgainstDifferent", "Module %# was built against different engine headers than the running engine (module '%#', engine %#) — rebuild them together",
                                     moduleName, moduleDigest, engine::getEngineABIDigest() );
                    return false;
                }
                return ModuleShadowCopy::shouldRejectDelayImports( moduleName, modulePath.str(), bytes ) == false;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    ModuleHotReloadManager::ModuleHotReloadManager( FileChangeWatcher& fileWatch, ModuleOpenMode openMode )
        : _mapModule{}
        , _listSharedModule{}
        , _fileWatch{ fileWatch }
        , _moduleFolderWatch{}
        , _buildMarkerPath{}
        , _seenBuildToken{}
        , _buildMutex{}
        , _buildEvent{}
        , _onBeforeCommitBatch{}
        , _reloadHolds{}
        , _flushWorkers{}
        , _listCallbackRegistration{}
        , _callbackIDAllocator{}
        , _deferredUnloadQueue{ kMaxDeferredUnloadBatchCount }
        , _shadowCopySerials{}
        , _cascadePhases{}
        , _buildFinished{ MonotonicNanoseconds::min() }
        , _openMode{ openMode }
        , _completedReloadCount{ 0 }
        , _finishedReloadCount{ 0 }
        , _bReloadGraphBroken{ SW_FALSE }
        , _bBuildMarkerPending{ SW_FALSE }
        , _bModuleFolderChanged{ SW_FALSE }
        , _reserved{ 0 }
    {
        // 지운 수일 뿐이다. 실행 뿌리를 물려받은 앞 프로세스가 같은 pid 로 남긴 사본이 있으면 여기서 지운다.
        (void)ModuleShadowCopy::removeCopies( ModuleShadowCopy::getCopyFolder() );
    }

    ModuleHotReloadManager::~ModuleHotReloadManager()
    {
        shutdown();
    }

    void ModuleHotReloadManager::shutdown()
    {
        // 남은 구독은 무효로 만든다 — 주인이 나중에 놓아도 아무것도 풀지 않는다(칸은 아래 기록 비우기와 함께 사라진다).
        // 아래 언로드가 콜백을 부르지 않도록 칸도 지금 비운다(매니저가 내려가는 중이라 다시 설 인스턴스가 없다).
        _subscriptions.detachAll();
        for ( const CallbackRegistration& registration : _listCallbackRegistration )
        {
            clearSlot( registration );
        }
        _listCallbackRegistration.clear();
        _onBeforeCommitBatch.removeAll();
        _reloadHolds.removeAll();

        // 지운 수일 뿐이다. 아직 매핑된 사본은 남고, 실행 뿌리째 주인 정리(`SavedCleanup`)가 거둔다.
        (void)ModuleShadowCopy::removeCopies( ModuleShadowCopy::getCopyFolder() );

        _moduleFolderWatch.reset();

        // 언로드를 미룬 옛 라이브러리를 먼저 언로드한다. 그것들은 같은 배치의 미룬 라이브러리나 지금 살아 있는 라이브러리에 바인딩돼 있으므로, 살아
        // 있는 모듈을 먼저 언로드하면 옛 라이브러리의 정적 소멸자가 언로드된 코드로 점프할 수 있다.
        _deferredUnloadQueue.unloadAll();

        if ( _bReloadGraphBroken == SW_TRUE )
        {
            for ( auto& [moduleName, pModuleRecord] : _mapModule )
            {
                ModuleRecord& moduleRecord = *pModuleRecord;
                unloadModule( moduleRecord );
            }
            clearRecords();
            unloadSharedModules();
            return;
        }

        vector<string> listName;
        listName.reserve( _mapModule.size() );
        for ( const auto& [name, pRecord] : _mapModule )
        {
            listName.push_back( name );
        }

        vector<string> listOrder;
        if ( sortByDependency( makeDependsOnMap(), listName, listOrder ) == false )
        {
            SW_LOG_ERROR_ID( "ModuleHotReloadManager.TopologicalSortFailedDuring", "Topological sort failed during shutdown — unloading in arbitrary order" );
            for ( auto& [name, pContext] : _mapModule )
            {
                ModuleRecord& context = *pContext;
                unloadModule( context );
            }
            clearRecords();
            unloadSharedModules();
            return;
        }

        // 역순으로 언로드한다. 의존하는 모듈을 먼저 언로드하고, 그다음 기반 모듈을 언로드한다.
        for ( auto it = listOrder.rbegin(); it != listOrder.rend(); ++it )
        {
            auto mapIt = _mapModule.find( *it );
            if ( mapIt != _mapModule.end() )
                unloadModule( *mapIt->second );
        }
        clearRecords();
        unloadSharedModules();
    }

    bool ModuleHotReloadManager::loadSharedModule( string_view moduleName )
    {
        for ( const auto& [registeredName, pRegisteredRecord] : _mapModule )
        {
            (void)pRegisteredRecord;
            if ( ModuleHotReloadManagerInternal::isSameModuleName( registeredName, moduleName ) )
            {
                SW_LOG_ERROR_ID( "ModuleHotReloadManager.ModuleAlreadyRegisteredReload", "Module %# is already registered for reload - it cannot also be a shared module that never unloads", moduleName );
                return false;
            }
        }
        for ( const ModuleLibrary& loaded : _listSharedModule )
        {
            if ( ModuleHotReloadManagerInternal::isSameModuleName( loaded.getName(), moduleName ) )
                return true;
        }

        const AbsolutePath modulePath = DynamicLibrary::findModuleLibraryPath( moduleName );
        if ( FileUtil::exists( modulePath ) == false )
        {
            SW_LOG_INFO_ID( "ModuleHotReloadManager.SharedModuleNotBuilt", "Shared module %# is not built (Bin/Modules · Bin) — nothing links it", moduleName );
            return true;
        }

        if ( ModuleHotReloadManagerInternal::isLibraryFileUsable( moduleName, modulePath ) == false )
            return false;

        // 파일은 위에서 대조했다. 올리는 길은 다른 모듈과 같은 `ModuleLibrary` 다(걸린 라이브러리는 그 안에서 내린다). 실패는 기동을 멈춘다.
        ModuleLibrary sharedModule = ModuleLibrary::open( moduleName, modulePath );
        if ( sharedModule.isValid() == false || sharedModule.registerTypes() == false )
        {
            SW_LOG_ERROR_ID( "ModuleHotReloadManager.FailedLoadSharedModule", "Failed to load the shared module %#", modulePath.str() );
            return false;
        }
        _listSharedModule.push_back( std::move( sharedModule ) );
        SW_LOG_INFO_ID( "ModuleHotReloadManager.SharedModuleLoaded", "Shared module loaded: %#", moduleName );
        return true;
    }

    bool ModuleHotReloadManager::registerModule( string_view moduleName, const vector<string>& listDependsOn )
    {
        // 공용 모듈(GameFramework)은 키트 · 게임보다 오래 산다는 전제가 그 함수 정적(데이터 표 캐시 · 카탈로그 · 서비스 표)의 근거다.
        // 리로드 대상(_mapModule)에 오르는 길은 여기 하나뿐이므로, 공용 모듈을 내리거나 다시 올리는 길을 여기서 막는다.
        for ( const ModuleLibrary& shared : _listSharedModule )
        {
            if ( ModuleHotReloadManagerInternal::isSameModuleName( shared.getName(), moduleName ) )
            {
                SW_LOG_ERROR_ID( "ModuleHotReloadManager.SharedModuleOutlivesModules", "Shared module %# outlives the modules that link it and cannot be registered for reload or unload", moduleName );
                return false;
            }
        }

        const AbsolutePath moduleDir = DynamicLibrary::getModuleFolder();
        if ( FileUtil::isFolder( moduleDir ) == false )
        {
            SW_LOG_ERROR_ID( "ModuleHotReloadManager.ModuleDirectoryDoesNot", "Module directory does not exist: %#", moduleDir.str() );
            return false;
        }
        // 바깥 빌드의 신호는 모듈 폴더의 성공 스탬프다(`update`). 감시는 첫 등록이 한 번 건다 — 모듈이 없는 프로세스(테스트)는 감시 스레드를 띄우지 않는다.
        if ( _openMode == ModuleOpenMode::ShadowCopy && _moduleFolderWatch.isActive() == false )
        {
            _buildMarkerPath = moduleDir.join( config::kFileModuleBuildMarker );
            if ( readBuildToken( _buildMarkerPath, _seenBuildToken ) == false )
                SW_LOG_WARNING_ID( "ModuleHotReloadManager.MissingOutsideBuildsNot", "%# is missing - outside builds are not reloaded until the build tree is configured (sw_add_module_build_stamp)", _buildMarkerPath.str() );
            _moduleFolderWatch = _fileWatch.watch( moduleDir, ScanDepth::TopOnly, {}, SW_DELEGATE_METHOD( FileChangeDelegate, &ModuleHotReloadManager::onModuleFolderChanged, this ) );
            if ( _moduleFolderWatch.isActive() == false )
                SW_LOG_ERROR_ID( "ModuleHotReloadManager.FailedWatchModuleDirectory", "Failed to watch the module directory %# - outside builds are not reloaded", moduleDir.str() );
        }

        // 의존 목록은 로드 전에 둔다 — 섀도 복사본이 의존 모듈의 import 를 그 의존의 지금 이름으로 바꿀 때 읽는다.
        ModuleRecord& moduleRecord       = getOrCreateRecord( moduleName );
        moduleRecord._listDependsOn      = listDependsOn;
        moduleRecord._moduleName         = moduleName;
        moduleRecord._tempModulePath     = {};
        moduleRecord._originalModulePath = DynamicLibrary::findModuleLibraryPath( moduleName );
        if ( loadShadowCopyModule( moduleRecord ) )
        {
            if ( verifyBindings( moduleName, moduleRecord ) == false ) // 앞서 올린 모듈의 바인딩은 새 모듈이 바꾸지 못한다 — 새것만 본다
                markGraphBroken( "a module is bound to a stale dependency image after registration" );
            return true;
        }

        // commit 은 새 핸들을 컨텍스트에 넣은 뒤 onAfterReload 가 그래프를 막아도 실패를 돌려준다. 그대로 지우면 라이브러리 · 등록한 타입 ·
        // 섀도 파일이 프로세스 끝까지 남으므로, 등록을 거두기 전에 평소처럼 내린다.
        if ( moduleRecord._library.isValid() )
            unloadModule( moduleRecord );
        _mapModule.erase( string( moduleName ) );
        return false;
    }

    void ModuleHotReloadManager::triggerReload( string_view moduleName )
    {
        if ( _openMode == ModuleOpenMode::Direct )
        {
            SW_LOG_ERROR_ID( "ModuleHotReloadManager.ReloadInDirectMode", "Headless runs open modules directly and cannot reload %#", moduleName );
            return;
        }
        if ( _bReloadGraphBroken == SW_TRUE )
        {
            SW_LOG_ERROR_ID( "ModuleHotReloadManager.ReloadGraphBrokenRestart", "Reload graph is broken — restart the process (ignored %#)", moduleName );
            return;
        }

        auto iter = _mapModule.find( string( moduleName ) );
        if ( iter == _mapModule.end() )
            return;

        ModuleRecord& context = *iter->second;
        SW_LOG_INFO_ID( "HotReload.ManualQueued", "Manual hot reload queued for %# (debounce %#ms)...",
                        moduleName, kMtimeDebounce.toMilliseconds() );
        context._debounceStat = FileStat{};
        (void)FileUtil::getFileStat( context._originalModulePath, context._debounceStat ); // 빌드 도중이라 없으면 빈 도장 - 다음 확인에서 도장이 달라 다시 기다린다
        context._debounceTimer.restart();
        context._bMtimeDebouncing = true;
        context._bForceReload     = true;
    }

    void ModuleHotReloadManager::notifyBuildStarted()
    {
        ScopedLock<mutex> lock{ _buildMutex };
        _buildEvent._bInProgress = true;
    }

    void ModuleHotReloadManager::notifyBuildFinished( bool bSucceeded, string_view moduleName )
    {
        ScopedLock<mutex> lock{ _buildMutex };
        _buildEvent._bInProgress      = false;
        _buildEvent._bFinishedPending = true;
        _buildEvent._bSucceeded       = bSucceeded;
        _buildEvent._moduleName       = string( moduleName );
    }

    bool ModuleHotReloadManager::consumeBuildEvent()
    {
        BuildEvent event;
        {
            ScopedLock<mutex> lock{ _buildMutex };
            event                         = _buildEvent;
            _buildEvent._bFinishedPending = false;
        }
        if ( event._bFinishedPending )
        {
            if ( event._bSucceeded == false )
            {
                // 빌드 실패도 모듈 리로드 실패다 — 옛 이미지로 계속 돈다(집계가 낡음으로 보인다). 이 프로세스가 시작한 빌드만 여기에 온다.
                if ( HotReloadTrackerSubsystem* const pTracker = engine::isEveryEngineSubsystemBound() ? engine::findSubsystem<HotReloadTrackerSubsystem>() : nullptr )
                    pTracker->record( HotReloadKind::Module, event._moduleName, ReloadResult::Failed, "the module build failed - the previous image runs" );
                // 실패한 빌드가 다시 쓴 모듈은 반쯤 완성된 집합일 수 있으므로 로드하지 않는다. 파일은 그대로라 다음에 성공한 빌드의 변경과 함께 로드된다.
                for ( auto& [name, pContext] : _mapModule )
                {
                    ModuleRecord& context = *pContext;
                    if ( context._bMtimeDebouncing || context._bForceReload )
                        SW_LOG_WARNING_ID( "ModuleHotReloadManager.BuildFailedNotReloaded", "Build failed - %# is not reloaded from its partial output", context._moduleName );
                    context._bMtimeDebouncing = false;
                    context._bForceReload     = false;
                }
            }
            else
            {
                if ( _buildFinished == MonotonicNanoseconds::min() )
                    _buildFinished = MonotonicClock::now(); // 대기 구간의 시작 — 디바운스 · 리로드 잡음을 지나 연쇄가 시작할 때까지
                if ( event._moduleName.empty() == false && _mapModule.find( event._moduleName ) != _mapModule.end() )
                    triggerReload( event._moduleName );
            }
        }
        return event._bInProgress;
    }

    void ModuleHotReloadManager::onModuleFolderChanged( const vector<FileChangeEvent>& /*listEvent*/ )
    {
        _bModuleFolderChanged = SW_TRUE; // 깨우기만 한다 — 새 빌드인지는 `update` 가 스탬프의 내용으로 본다
    }

    void ModuleHotReloadManager::update()
    {
        // 바깥 빌드는 모듈 DLL 의 쓰기가 아니라 성공 스탬프로 본다 — 연쇄 빌드가 모듈을 하나씩 다시 쓰는 도중의 반쯤 링크된 집합을 올리지 않는다.
        // 이벤트는 깨우는 데만 쓰고 스탬프의 내용을 비교한다(넘쳐서 합성 리스캔이 와도, 이름이 바뀌며 써도 같다). 스탬프는 빌드마다 새 시각 글을 쓰므로(`WriteModuleBuildStamp.cmake`)
        // 내용이 다르면 새 빌드다 — 쓰기 시각 비교는 같은 틱 · 같은 크기의 두 쓰기를 같다고 봤다.
        if ( _bModuleFolderChanged == SW_TRUE )
        {
            _bModuleFolderChanged = SW_FALSE;
            string     currentToken;
            const bool bMarkerChanged = readBuildToken( _buildMarkerPath, currentToken ) && currentToken != _seenBuildToken;
            if ( bMarkerChanged )
            {
                _seenBuildToken      = std::move( currentToken );
                _bBuildMarkerPending = SW_TRUE;
                if ( _buildFinished == MonotonicNanoseconds::min() )
                    _buildFinished = MonotonicClock::now(); // 바깥 빌드의 끝 — 연쇄 시작까지의 대기 구간을 잰다
            }
        }

        // 이 프로세스가 시작한 빌드가 도는 동안은 변경을 모아 두기만 한다. 연쇄 빌드의 반쯤 완성된 집합을 로드하지 않기 위해서다(`notifyBuildStarted`).
        const bool bBuildInProgress = consumeBuildEvent();
        if ( _bBuildMarkerPending == SW_TRUE && bBuildInProgress == false )
        {
            _bBuildMarkerPending = SW_FALSE;
            for ( auto& [name, pContext] : _mapModule )
            {
                ModuleRecord& context = *pContext;
                FileStat      sourceStat{};
                if ( FileUtil::getFileStat( context._originalModulePath, sourceStat ) == false || sourceStat == context._loadedSourceStat )
                    continue; // 없으면(빌드가 아직 쓰는 중) 바뀐 것으로 보지 않는다
                SW_LOG_TRACE_ID( "ModuleHotReloadManager.ModuleBuildStampChanged", "Module build stamp changed — queuing reload for %#", context._moduleName );
                context._bPendingReload = true;
            }
        }
        for ( auto& [name, pContext] : _mapModule )
        {
            ModuleRecord& context = *pContext;
            if ( context._bMtimeDebouncing == false || bBuildInProgress )
                continue;

            if ( context._debounceTimer.getElapsed() < kMtimeDebounce )
                continue;

            FileStat   sourceStat{};
            const bool bReadable = FileUtil::getFileStat( context._originalModulePath, sourceStat );
            // 바깥 링커가 쓰는 중인지는 알릴 길이 없어 조용해지기를 시간 창(`kMtimeDebounce`)으로 기다린다 — 바깥 도구의 쓰기만 시간으로 거르는 자리.
            if ( bReadable == false || sourceStat != context._debounceStat ) // 없으면(빌드가 쓰는 중) 더 기다린다
            {
                context._debounceStat = sourceStat;
                context._debounceTimer.restart();
                continue;
            }

            context._bMtimeDebouncing = false;
            const bool bForce         = context._bForceReload.exchange( false );
            if ( bForce || sourceStat != context._loadedSourceStat )
            {
                SW_LOG_TRACE_ID( "ModuleHotReloadManager.FileWatcherStableQueuingReload", "FileWatcher settled — queuing reload for %#", context._moduleName );
                context._bPendingReload = true;
            }
        }

        if ( _bReloadGraphBroken == SW_TRUE )
            return;
        // 잡혀 있으면 대기 표시(`_bPendingReload`)를 그대로 둔다 — 풀린 첫 갱신에서 리로드된다.
        if ( _reloadHolds.broadcastUntil( []( bool bHold )
        { return bHold; } ) )
            return;

        vector<string> listPendingRoot;
        BLOCK( "Collect Pending Reloads" )
        {
            for ( auto& [name, pContext] : _mapModule )
            {
                ModuleRecord& context = *pContext;
                if ( context._bPendingReload )
                {
                    context._bPendingReload = false;
                    listPendingRoot.push_back( context._moduleName );
                }
            }
        }

        BLOCK( "Reload Cascade" )
        {
            vector<string>     listSubgraph;
            const DependsOnMap mapDependsOn = makeDependsOnMap();
            for ( const string& root : listPendingRoot )
            {
                collectDependentClosure( mapDependsOn, root, listSubgraph );
            }
            if ( listSubgraph.empty() == false )
                reloadCascade( listSubgraph );
        }
    }

    Subscription ModuleHotReloadManager::registerModuleClient( string_view moduleName, IReloadableModuleClient& client )
    {
        getOrCreateRecord( moduleName )._pClient = &client;
        return issueSlotSubscription( moduleName, CallbackSlot::ModuleClient );
    }

    Subscription ModuleHotReloadManager::addOnBeforeCommitBatch( const OnBeforeCommitBatchDelegate& delegate )
    {
        return _onBeforeCommitBatch.add( delegate );
    }

    Subscription ModuleHotReloadManager::addReloadHold( const ReloadHoldDelegate& delegate )
    {
        return _reloadHolds.add( delegate );
    }

    Subscription ModuleHotReloadManager::registerFlushWorkers( FlushWorkersDelegate delegate )
    {
        _flushWorkers = std::move( delegate );
        return issueSlotSubscription( string_view{}, CallbackSlot::FlushWorkers );
    }

    Subscription ModuleHotReloadManager::issueSlotSubscription( string_view moduleName, CallbackSlot slot )
    {
        // 같은 칸을 다시 걸면 앞 등록은 표에서 빠진다 — 앞 구독이 나중에 풀려도 새로 건 것을 지우지 않는다.
        for ( size_t index = 0; index < _listCallbackRegistration.size(); ++index )
        {
            const CallbackRegistration& registration = _listCallbackRegistration[index];
            if ( registration._slot == slot && registration._moduleName == moduleName )
            {
                _listCallbackRegistration.erase( _listCallbackRegistration.begin() + static_cast<ptrdiff_t>( index ) );
                break;
            }
        }
        const uint64 id = _callbackIDAllocator.allocate();
        _listCallbackRegistration.push_back( { id, string( moduleName ), slot } );
        return _subscriptions.issue( id );
    }

    void ModuleHotReloadManager::releaseSubscription( uint64 id )
    {
        for ( size_t index = 0; index < _listCallbackRegistration.size(); ++index )
        {
            if ( _listCallbackRegistration[index]._id != id )
                continue;
            const CallbackRegistration registration = _listCallbackRegistration[index];
            _listCallbackRegistration.erase( _listCallbackRegistration.begin() + static_cast<ptrdiff_t>( index ) );
            // 마지막 구독이 풀리면 저장소도 놓는다 — 구독은 기동 뒤에 걸리므로 남은 저장소가 종료 누수 보고(엔진 종료)에 늘어난 블록으로 찍혔다(호스트가 관리자보다 먼저 내려간다).
            if ( _listCallbackRegistration.empty() )
                _listCallbackRegistration.shrink_to_fit(); // `= {}` 는 버퍼를 남긴다(initializer_list 대입)
            clearSlot( registration );
            return;
        }
    }

    void ModuleHotReloadManager::clearSlot( const CallbackRegistration& registration )
    {
        if ( registration._slot == CallbackSlot::FlushWorkers )
        {
            _flushWorkers = {};
            return;
        }
        // 기록이 이미 지워졌으면(그래프 비우기) 비울 칸도 없다.
        const auto recordIt = _mapModule.find( registration._moduleName );
        if ( recordIt == _mapModule.end() )
            return;
        ModuleRecord& record = *recordIt->second;
        switch ( registration._slot )
        {
            case CallbackSlot::ModuleClient:
            {
                record._pClient = nullptr;
                break;
            }
            case CallbackSlot::FlushWorkers:
            {
                break;
            }
        }
    }

    void ModuleHotReloadManager::markGraphBroken( string_view reason )
    {
        _bReloadGraphBroken = SW_TRUE;
        (void)reason;
        SW_LOG_ERROR_ID( "ModuleHotReloadManager.ReloadGraphBrokenRestart2", "Reload graph broken (%#) — restart the process; further hot reloads are disabled",
                         reason );
    }

    bool ModuleHotReloadManager::verifyModuleBindings() const
    {
        bool bAllBound = true;
        for ( const auto& [moduleName, pModuleRecord] : _mapModule )
        {
            if ( verifyBindings( moduleName, *pModuleRecord ) == false )
                bAllBound = false;
        }
        return bAllBound;
    }

    bool ModuleHotReloadManager::verifyBindings( string_view moduleName, const ModuleRecord& moduleRecord ) const
    {
        if ( moduleRecord._library.isValid() == false )
            return true;
        bool bAllBound = true;
        for ( const string& dependencyName : moduleRecord._listDependsOn )
        {
            // 이 매니저가 로드하지 않은 의존(Engine 처럼 처음부터 링크된 것)은 교체되지 않으므로 검사할 것이 없다.
            const auto dependencyIt = _mapModule.find( dependencyName );
            if ( dependencyIt == _mapModule.end() || dependencyIt->second->_library.isValid() == false )
                continue;

            const void*                   pActual{ nullptr };
            const void*                   pExpected{ nullptr };
            const ShadowLibraryNameState& dependencyLibraryName = dependencyIt->second->_libraryName;
            const string                  dependencyFileName    = dependencyLibraryName._loaded.empty() ? DynamicLibrary::formatSharedLibraryName( dependencyName ) : dependencyLibraryName._loaded;
            if ( ModuleHotReloadManagerInternal::isBoundTo( moduleRecord._library.getView(), dependencyName, dependencyFileName, dependencyIt->second->_library.getView(), pActual, pExpected ) )
                continue;

            SW_LOG_ERROR_ID( "ModuleHotReloadManager.ModuleBoundStaleImage", "Module %# is bound to a stale %# image (bound %#, current %#)", moduleName, dependencyName, pActual, pExpected );
            bAllBound = false;
        }
        return bAllBound;
    }

    DynamicLibraryView ModuleHotReloadManager::getModuleHandle( string_view moduleName ) const
    {
        auto it = _mapModule.find( string( moduleName ) );
        return it != _mapModule.end() ? it->second->_library.getView() : DynamicLibraryView{};
    }

    bool ModuleHotReloadManager::registerModuleTypes( string_view moduleName )
    {
        const auto it = _mapModule.find( string( moduleName ) );
        if ( it == _mapModule.end() )
            return false;
        return it->second->_library.registerTypes();
    }

    void ModuleHotReloadManager::unregisterModuleTypes( string_view moduleName )
    {
        const auto it = _mapModule.find( string( moduleName ) );
        if ( it != _mapModule.end() )
            it->second->_library.unregisterTypes();
    }

    unique_ptr<IModuleCompiler> ModuleHotReloadManager::createModuleCompiler()
    {
        return make_unique<ModuleCompiler>( this );
    }

    ModuleHotReloadManager::ModuleRecord& ModuleHotReloadManager::getOrCreateRecord( string_view moduleName )
    {
        unique_ptr<ModuleRecord>& pRecord = _mapModule[string( moduleName )];
        if ( pRecord == nullptr )
            pRecord = make_unique<ModuleRecord>();
        return *pRecord;
    }

    void ModuleHotReloadManager::clearRecords()
    {
        // `clear()` 는 용량을 남긴다. 이 관리자는 엔진의 종료 누수 보고 뒤에 사라지므로, 기준선 뒤 모듈 등록이 키운 표를 빈 표로 바꿔 놓는다(두 구성 모두 버퍼를 놓는다).
        _mapModule = decltype( _mapModule )(); // `= {}` 는 std 구성에서 initializer_list 대입을 골라 복사할 수 없는 값(unique_ptr)에서 막힌다
    }

    ModuleHotReloadManager::DependsOnMap ModuleHotReloadManager::makeDependsOnMap() const
    {
        DependsOnMap mapDependsOn;
        mapDependsOn.reserve( _mapModule.size() );
        for ( const auto& [name, pRecord] : _mapModule )
        {
            mapDependsOn.emplace( name, pRecord->_listDependsOn );
        }
        return mapDependsOn;
    }

    void ModuleHotReloadManager::collectDependentClosure( const DependsOnMap& mapDependsOn, string_view root, vector<string>& outListUnique )
    {
        unordered_set<string> uniqueVisited;
        for ( const string& existing : outListUnique )
        {
            uniqueVisited.insert( existing );
        }

        vector<string> listStack;
        listStack.push_back( string( root ) );
        while ( listStack.empty() == false )
        {
            const string stackTop = listStack.back();
            listStack.pop_back();
            if ( uniqueVisited.insert( stackTop ).second == false )
                continue;
            if ( mapDependsOn.find( stackTop ) == mapDependsOn.end() )
                continue;
            outListUnique.push_back( stackTop );
            for ( const auto& [moduleName, listDependsOn] : mapDependsOn )
            {
                for ( const string& dep : listDependsOn )
                {
                    if ( dep == stackTop )
                        listStack.push_back( moduleName );
                }
            }
        }
    }

    bool ModuleHotReloadManager::sortByDependency( const DependsOnMap& mapDependsOn, const vector<string>& listModuleName, vector<string>& outListOrdered )
    {
        outListOrdered.clear();
        // 고른 이름 가운데 표에 든 것만 중복 없이 노드가 된다. 정렬은 이름으로 동점을 깨므로 이 목록의 차례는 결과에 뜻이 없다.
        vector<string_view> listSubgraph;
        listSubgraph.reserve( listModuleName.size() );
        for ( const string& name : listModuleName )
        {
            if ( ContainerUtil::contains( mapDependsOn, name ) && VectorUtil::contains( listSubgraph, string_view{ name } ) == false )
                listSubgraph.push_back( name );
        }
        if ( listSubgraph.empty() )
            return true;

        DependencyGraph graph{ static_cast<uint32>( listSubgraph.size() ) };
        for ( uint32 nodeIndex = 0; nodeIndex < static_cast<uint32>( listSubgraph.size() ); ++nodeIndex )
        {
            for ( const string& dependency : mapDependsOn.find( string{ listSubgraph[nodeIndex] } )->second )
            {
                const optional<size_t> dependencyIndex = VectorUtil::findIndex( listSubgraph, string_view{ dependency } );
                if ( dependencyIndex.has_value() )
                    graph.addDependency( nodeIndex, static_cast<uint32>( *dependencyIndex ) );
            }
        }

        const DependencyOrder order = graph.sortByName( listSubgraph );
        if ( order.isSorted() == false )
        {
            StringBuilder<constant::buffer::kMax512> cycleModules;
            for ( const uint32 nodeIndex : order._listCycle )
            {
                if ( cycleModules.view().empty() == false )
                    cycleModules.append( " -> " );
                cycleModules.append( listSubgraph[nodeIndex] );
            }
            SW_LOG_ERROR_ID( "ModuleHotReloadManager.DependencyCycleModuleGraph", "Dependency cycle in module graph (%# of %# modules cannot be ordered): %#",
                             static_cast<uint32>( order._listUnsorted.size() ), static_cast<uint32>( listSubgraph.size() ), cycleModules.c_str() );
            return false;
        }

        outListOrdered.reserve( order._listOrder.size() );
        for ( const uint32 nodeIndex : order._listOrder )
        {
            outListOrdered.push_back( string{ listSubgraph[nodeIndex] } );
        }
        return true;
    }

    void ModuleHotReloadManager::populateShadowCopyParams( const ModuleRecord& context, ShadowCopyParams& outParams ) const
    {
        outParams._moduleName              = context._moduleName;
        outParams._originalModulePath      = context._originalModulePath;
        outParams._bReplacingLoadedLibrary = context._library.isValid();

        // 이 매니저가 올리지 않은 의존(공용 GameFramework · Engine)은 넣지 않는다 — 원래 이름 그대로 이미 올라온 라이브러리에 묶인다.
        for ( const string& dependencyName : context._listDependsOn )
        {
            const auto dependencyIt = _mapModule.find( dependencyName );
            if ( dependencyIt != _mapModule.end() )
                outParams._listDependencyLibrary.push_back( ShadowCopyModuleLibrary{ dependencyIt->first, &dependencyIt->second->_libraryName } );
        }

        outParams._listRegisteredLibrary.reserve( _mapModule.size() );
        for ( const auto& [registeredName, pRegisteredRecord] : _mapModule )
        {
            const ModuleRecord& registeredRecord = *pRegisteredRecord;
            outParams._listRegisteredLibrary.push_back( ShadowCopyModuleLibrary{ registeredName, &registeredRecord._libraryName } );
        }
    }

    bool ModuleHotReloadManager::loadShadowCopyModule( ModuleRecord& context )
    {
        PreparedShadow prepared;
        if ( prepareShadowCopy( context, prepared ) == false )
            return false;
        if ( commitShadowCopy( context, prepared ) )
            return true;
        abortShadowCopy( context, prepared );
        return false;
    }

    bool ModuleHotReloadManager::readBuildToken( const AbsolutePath& markerPath, string& outToken )
    {
        outToken.clear();
        return markerPath.empty() == false && FileUtil::readOptionalTextFile( markerPath, outToken ) == ReadResult::Read && outToken.empty() == false;
    }

    bool ModuleHotReloadManager::prepareShadowCopy( ModuleRecord& context, PreparedShadow& outShadow )
    {
        outShadow = {};
        BLOCK( "Check Original Module" )
        {
            if ( FileUtil::exists( context._originalModulePath ) == false )
            {
                SW_LOG_ERROR_ID( "ModuleHotReloadManager.OriginalModuleNotFound", "Original module not found: %#", context._originalModulePath.c_str() );
                return false;
            }
        }

        outShadow._sourceStat = FileStat{};
        if ( FileUtil::getFileStat( context._originalModulePath, outShadow._sourceStat ) == false )
            SW_LOG_WARNING_ID( "ModuleHotReloadManager.CannotReadTimeNext", "Cannot read the time of %# - the next build stamp check reloads it again", context._originalModulePath.str() );

        AbsolutePath libraryPath = context._originalModulePath;
        if ( _openMode == ModuleOpenMode::Direct )
        {
            if ( ModuleHotReloadManagerInternal::isLibraryFileUsable( context._moduleName, libraryPath ) == false )
                return false;
        }
        else
        {
            // 원본을 대조하고 세대 이름을 붙여 복사본으로 쓴다. 로드하기 전이라 대조에 걸린 모듈의 정적 초기화는 돌지 않는다.
            ShadowCopyParams params;
            populateShadowCopyParams( context, params );
            if ( ModuleShadowCopy::writeShadowCopy( params, _shadowCopySerials, context._libraryName, outShadow._tempPath ) == false )
                return false;
            libraryPath = outShadow._tempPath;
        }

        BLOCK( "Load Dynamic Library" )
        {
            // 불변 조건: 올릴 때마다 전역 헤드를 비우므로(`ModuleLibrary::open`) 여기에 들어올 때 헤드는 항상 비어 있다(연쇄 교체의 두 번째 모듈 이후도 마찬가지다).
            // abort 는 이 스냅샷을 되돌리므로, 정상 상태에서는 빈 값으로 되돌리는 것이 올바른 결과다.
            outShadow._previousHeads = engine::peekGlobalRegistrarHeads();

            // 교체 라이브러리의 정적 등록자는 옛 라이브러리가 도는 동안 돈다 — 같은 이름의 등록(개발 명령 · 감시 값 · 시나리오 단계 · 에디터 등록)을 거절하지 않고 대체하게 한다.
            // 첫 로드는 진짜 중복(두 모듈이 같은 이름을 정의)이 있을 수 있으니 거절을 그대로 둔다.
            // 새 이미지의 등록자가 모두 이 모듈 것이어야 커밋이 그 이름으로 올리고 내린다. `open` 이 대조하고, 걸리면 적용 전에 거절한다(옛 라이브러리는 그대로).
            if ( context._library.isValid() )
            {
                RegistrationReloadScope reloadScope;
                outShadow._library = ModuleLibrary::open( context._moduleName, libraryPath );
            }
            else
            {
                outShadow._library = ModuleLibrary::open( context._moduleName, libraryPath );
            }
            if ( outShadow._library.isValid() == false )
            {
                SW_LOG_ERROR_ID( "ModuleHotReloadManager.FailedLoadDynamicLibrary", "Failed to load dynamic library (keeping old): %#", libraryPath.c_str() );
                abortShadowCopy( context, outShadow );
                outShadow = {};
                return false;
            }
        }

        BLOCK( "Validate New Image" )
        {
            // 옛 라이브러리가 아직 도는 동안 호스트가 새 라이브러리를 거절할 수 있는 지점이다. 거절은 적용 전 실패라 옛 라이브러리를 두고 그래프를 막지 않는다.
            // 새 라이브러리의 코드가 불리므로 onAfterReload 와 같이 지킨다.
            if ( context._pClient != nullptr )
            {
                bool                     bAccepted{ false };
                uint32                   faultCode{ 0 };
                const DynamicLibraryView newLibrary = outShadow._library.getView();
                const bool               bCompleted = ModuleCallGuard::run(
                    SW_DELEGATE_LAMBDA( Delegate<void()>, [&context, &bAccepted, newLibrary]()
                              {
                    bAccepted = context._pClient->isLibraryUsable( newLibrary );
                } ),
                    faultCode );
                if ( bCompleted == false || bAccepted == false )
                {
                    const utf8* pResult = context._library.isValid() ? "keeping the old module" : "it is not loaded";
                    if ( bCompleted == false )
                    {
                        SW_LOG_ERROR_ID( "ModuleHotReloadManager.ModuleFaultedCodeX", "Module %# faulted (code 0x%#) while the host checked it — %#", context._moduleName,
                                         Fmt( faultCode, Format( 8, Format::Padding::Zero ).hex() ), pResult );
                    }
                    else
                    {
                        SW_LOG_ERROR_ID( "ModuleHotReloadManager.ModuleRejectedHostBefore", "Module %# was rejected by the host before it took over — %#", context._moduleName, pResult );
                    }
                    abortShadowCopy( context, outShadow );
                    outShadow = {};
                    return false;
                }
            }
        }

        return true;
    }

    bool ModuleHotReloadManager::commitShadowCopy( ModuleRecord& context, PreparedShadow& prepared )
    {
        if ( prepared._library.isValid() == false )
            return false;

        const AbsolutePath previousTempModule = context._tempModulePath;
        const bool         bReplacing         = context._library.isValid();

        BLOCK( "Swap Module Handles" )
        {
            // onBeforeReload 가 모듈 자원을 건드리기 전에 워커가 옛 라이브러리에서 빠져나와 있어야 한다.
            if ( bReplacing && flushTasksBeforeUnload() == false )
                return false;

            if ( context._pClient != nullptr && bReplacing )
                context._pClient->onBeforeReload();

            if ( bReplacing )
            {
                // onBefore 뒤에 남은 작업을 비운다. 이미 모듈을 내렸으면 교체를 계속하고, 제한 시간을 넘기면 그래프를 깨진 상태로 표시만 한다.
                flushTasksBeforeUnload();
                context._library.unregisterTypes();
            }

            ModuleLibrary previousLibrary = std::move( context._library ); // 아래 미룬 언로드가 넘겨받는다
            context._library              = std::move( prepared._library );
            context._tempModulePath       = prepared._tempPath;
            context._loadedSourceStat     = prepared._sourceStat;
            context._libraryName._loaded  = context._libraryName._current;
            prepared._tempPath            = {};

            // 새 이미지의 등록이 지면(올린 것은 걷혔다) 그 타입이 없는 채 onAfter 로 인스턴스를 세우지 않는다. 옛 이미지는 이미 걷어 그래프가 깨졌다.
            if ( context._library.registerTypes() == false )
            {
                SW_LOG_ERROR_ID( "ModuleHotReloadManager.ModuleTypesNotRegistered", "Module %# was swapped in but its registration failed (see above) - the reload graph is broken", context._moduleName );
                _bReloadGraphBroken = SW_TRUE;
                if ( previousLibrary.isValid() )
                    _deferredUnloadQueue.deferUnload( context._moduleName, previousLibrary.releaseLibrary(), previousTempModule );
                return false;
            }

            invokeAfterReload( context );

            // 옛 라이브러리는 바로 언로드하지 않고 언로드를 미룬다. 그래프가 깨진 경우도 같다(핸들을 잃지 않는다).
            if ( previousLibrary.isValid() )
                _deferredUnloadQueue.deferUnload( context._moduleName, previousLibrary.releaseLibrary(), previousTempModule );
        }

        if ( _bReloadGraphBroken == SW_TRUE )
        {
            SW_LOG_ERROR_ID( "ModuleHotReloadManager.ModuleCommittedButOnAfter", "Module %# committed but onAfter marked the graph broken",
                             context._moduleName );
            return false;
        }

        SW_LOG_INFO_ID( "ModuleHotReloadManager.ModuleLoadedShadow", "Module loaded (%#)", context._tempModulePath.empty() ? context._originalModulePath.c_str() : context._tempModulePath.c_str() );
        return true;
    }

    void ModuleHotReloadManager::invokeAfterReload( ModuleRecord& context )
    {
        // 새 라이브러리의 코드가 처음 도는 지점이다. 여기서 죽으면 에디터째 종료되어 저장하지 않은 작업을 잃으므로 보호한다.
        if ( context._pClient == nullptr )
            return;
        uint32     faultCode{ 0 };
        const bool bCompleted = ModuleCallGuard::run(
            SW_DELEGATE_LAMBDA( Delegate<void()>, [&context]()
        {
            context._pClient->onAfterReload( context._library.getView() );
        } ),
            faultCode );
        if ( bCompleted == false )
        {
            SW_LOG_ERROR_ID( "ModuleHotReloadManager.ModuleFaultedCodeX2", "Module %# faulted (code 0x%#) while starting after the reload — dropping what it handed out; save your work and restart",
                             context._moduleName, Fmt( faultCode, Format( 8, Format::Padding::Zero ).hex() ) );
            markGraphBroken( "a module faulted in onAfterReload" );
            if ( context._pClient != nullptr )
                context._pClient->onReloadFault( faultCode );
        }
    }

    bool ModuleHotReloadManager::runAfterReload( string_view moduleName )
    {
        const auto it = _mapModule.find( string( moduleName ) );
        if ( it == _mapModule.end() || it->second->_library.isValid() == false )
        {
            SW_LOG_ERROR_ID( "ModuleHotReloadManager.ModuleNotLoadedNothing", "Module %# is not loaded - nothing to start", moduleName );
            return false;
        }
        invokeAfterReload( *it->second );
        return _bReloadGraphBroken == SW_FALSE;
    }

    void ModuleHotReloadManager::abortShadowCopy( ModuleRecord& context, PreparedShadow& prepared )
    {
        context._libraryName._current = context._libraryName._loaded;
        // 로드에 실패한 라이브러리가 정적 등록자를 일부 달았을 수 있어 라이브러리가 없어도 머리를 되돌린다(로드 전 값이라 정상이면 빈 값).
        engine::setGlobalRegistrarHeads( prepared._previousHeads );
        prepared._library.unload(); // 타입을 올리기 전이라 걷을 등록이 없다

        prepared._previousHeads = engine::ModuleRegistrarHeads{};
        ModuleShadowCopy::removeArtifacts( prepared._tempPath );
        prepared._tempPath   = {};
        prepared._sourceStat = FileStat{};
    }

    void ModuleHotReloadManager::unloadModule( ModuleRecord& context )
    {
        if ( context._pClient != nullptr && context._library.isValid() )
            context._pClient->onBeforeReload();

        if ( context._library.isValid() )
        {
            SW_LOG_INFO_ID( "ModuleHotReloadManager.UnloadingModuleHandle", "Unloading module %# (handle=%#)", context._moduleName.c_str(), context._library.getView().getOSHandle() );
            flushTasksBeforeUnload();

            context._library.unload();
        }

        ModuleShadowCopy::removeArtifacts( context._tempModulePath );
        context._tempModulePath = {};
    }

    void ModuleHotReloadManager::unloadSharedModules()
    {
        if ( _listSharedModule.empty() )
            return;
        // 서비스가 이미 내려갔으면 등록을 제 이름으로 해제할 곳이 없다. `ModuleLibrary::unload` 가 라이브러리를 프로세스 끝까지 둔다.
        if ( engine::isEveryEngineSubsystemBound() == false )
        {
            _listSharedModule.clear();
            return;
        }
        flushTasksBeforeUnload();
        for ( auto it = _listSharedModule.rbegin(); it != _listSharedModule.rend(); ++it )
        {
            SW_LOG_INFO_ID( "ModuleHotReloadManager.UnloadingSharedModuleHandle", "Unloading shared module %# (handle=%#)", it->getName().c_str(), it->getView().getOSHandle() );
            it->unload();
        }
        _listSharedModule.clear();
    }

    bool ModuleHotReloadManager::flushTasksBeforeUnload()
    {
        const bool bFlushed = flushWorkersBeforeUnload();
        // 큐에 든 이벤트는 그것을 넣은 모듈의 vtable(소멸자 · 타입)을 가진다 — 워커를 비운 지금 배달하고 비워, 내려간 코드를 가리키는 이벤트가 남지 않게 한다.
        // 그 모듈의 구독자는 인스턴스와 함께 이미 풀렸으므로 남은 구독자(엔진 · 다른 모듈)만 받는다.
        if ( engine::isEveryEngineSubsystemBound() )
        {
            if ( EventDispatcherSubsystem* const pEventDispatcher = engine::findSubsystem<EventDispatcherSubsystem>() )
                pEventDispatcher->processEvents();
        }
        return bFlushed;
    }

    bool ModuleHotReloadManager::flushWorkersBeforeUnload()
    {
        // App 경로에서는 _flushWorkers(= GameModuleManager::flushRenderWorkers)가 실제로 비우고, 아래 폴백은 헤드리스 · 테스트에서만
        // 돈다. 제한 시간 상수는 양쪽이 함께 쓴다.

        // onBeforeReload 는 모듈에서 시작된 작업을 멈춰야 한다. 실행 중인 태스크를 비워 콜백이 옛 라이브러리에 들어가지 못하게 한다.
        // clear() 는 부르지 않는다. 그러면 관계없는 GPUScene · 씬 로드 작업까지 버리고 onTaskFinished 정리를 건너뛴다.
        // 도는 씬 로드는 취소하지 않고 멈춰 둔다 — 지은 씬만 코드가 있을 때 없애고, 같은 약속으로 다시 띄운다. 약속을 쥔 모듈 코드(씬 흐름)는 값으로 물어보기만 하고
        // 이어 부르기(`then`)를 걸지 않으므로 내려간 코드를 부르지 않는다. 새로 선 쪽은 `replayPendingLoadRequests` 로 이어받는다.
        if ( engine::isEveryEngineSubsystemBound() )
            engine::getSubsystem<SceneSubsystem>().suspendPendingLoad();

        // 렌더 스레드는 TaskSubsystem 밖에서 돈다. Present 훅이 모듈 코드를 실행 중일 수 있으므로 먼저 비운다.
        if ( _flushWorkers.isBound() )
        {
            _flushWorkers();
            if ( _bReloadGraphBroken == SW_TRUE )
                return false;
            return true;
        }

        // 엔진 전체 대기가 맞다 — 모듈 코드는 어떤 태스크든 가상 함수 · 델리게이트로 들어올 수 있어 낸 쪽으로 가를 수 없다(`GameModuleManager::flushRenderWorkers` 의 같은 주석).
        if ( engine::isEveryEngineSubsystemBound() )
            engine::getSubsystem<TaskSubsystem>().waitAll( "ModuleHotReloadManager::pollBeforeUnload" );
        return _bReloadGraphBroken == SW_FALSE;
    }

    bool ModuleHotReloadManager::prepareCascade( const vector<string>& listOrder, vector<PreparedEntry>& outListPrepared )
    {
        outListPrepared.reserve( listOrder.size() );
        for ( const string& name : listOrder )
        {
            auto found = _mapModule.find( name );
            if ( found == _mapModule.end() )
                continue;
            PreparedEntry entry;
            entry._pRecord = found->second.get();
            if ( prepareShadowCopy( *entry._pRecord, entry._shadow ) == false )
            {
                SW_LOG_ERROR_ID( "ModuleHotReloadManager.CascadePrepareFailedAborting", "Cascade prepare failed for %# — aborting, previous modules kept", name );
                return false;
            }
            outListPrepared.push_back( std::move( entry ) );
        }
        return true;
    }

    void ModuleHotReloadManager::abortPrepared( vector<PreparedEntry>& inoutListPrepared, size_t firstIndex )
    {
        for ( size_t moduleIndex = firstIndex; moduleIndex < inoutListPrepared.size(); ++moduleIndex )
        {
            abortShadowCopy( *inoutListPrepared[moduleIndex]._pRecord, inoutListPrepared[moduleIndex]._shadow );
        }
    }

    bool ModuleHotReloadManager::commitCascade( vector<PreparedEntry>& inoutListPrepared )
    {
        size_t committed{ 0 };
        for ( size_t moduleIndex = 0; moduleIndex < inoutListPrepared.size(); ++moduleIndex )
        {
            PreparedEntry& entry = inoutListPrepared[moduleIndex];
            if ( _bReloadGraphBroken == SW_TRUE )
            {
                SW_LOG_ERROR_ID( "ModuleHotReloadManager.CascadeAbortBeforeCommit", "Cascade abort before commit of %# — graph already broken", entry._pRecord->_moduleName );
                abortPrepared( inoutListPrepared, moduleIndex );
                if ( committed > 0 )
                    markGraphBroken( "partial cascade commit" );
                return false;
            }

            if ( commitShadowCopy( *entry._pRecord, entry._shadow ) )
            {
                ++committed;
                continue;
            }

            SW_LOG_ERROR_ID( "ModuleHotReloadManager.CascadeCommitFailedAborting", "Cascade commit failed for %# — aborting remaining commits", entry._pRecord->_moduleName );
            abortPrepared( inoutListPrepared, moduleIndex );
            if ( committed > 0 || _bReloadGraphBroken == SW_FALSE )
                markGraphBroken( "partial cascade commit" );
            return false;
        }
        return true;
    }

    void ModuleHotReloadManager::reloadCascade( const vector<string>& listSubgraphName )
    {
        const MonotonicNanoseconds start           = MonotonicClock::now();
        const uint32               completedBefore = _completedReloadCount;
        _cascadePhases                             = ModuleReloadPhases{};
        _cascadePhases._waitMs                     = _buildFinished != MonotonicNanoseconds::min() ? ( start - _buildFinished ).toSeconds() * static_cast<float64>( constant::time::kMillisecondsPerSecond ) : 0.0;
        _buildFinished                             = MonotonicNanoseconds::min();
        if ( runCascade( listSubgraphName ) == false )
            return;
        ++_finishedReloadCount;
        HotReloadTrackerSubsystem* const pTracker = engine::isEveryEngineSubsystemBound() ? engine::findSubsystem<HotReloadTrackerSubsystem>() : nullptr;
        if ( pTracker == nullptr )
            return;
        const bool bSucceeded = _completedReloadCount > completedBefore;
        for ( const string& moduleName : listSubgraphName )
        {
            pTracker->record( HotReloadKind::Module, moduleName, bSucceeded ? ReloadResult::Reloaded : ReloadResult::Failed, "the module swap failed - see the ModuleHotReloadManager log" );
        }
        pTracker->recordElapsed( HotReloadKind::Module, MonotonicClock::now() - start );
        pTracker->recordModulePhases( _cascadePhases );
        SW_LOG_INFO_ID( "ModuleHotReloadManager.CascadePhasesMs", "Module reload phases: wait %# ms, prepare %# ms, suspend %# ms, commit %# ms", _cascadePhases._waitMs, _cascadePhases._prepareMs,
                        _cascadePhases._suspendMs, _cascadePhases._commitMs );
    }

    bool ModuleHotReloadManager::runCascade( const vector<string>& listSubgraphName )
    {
        vector<string> listOrder;
        if ( sortByDependency( makeDependsOnMap(), listSubgraphName, listOrder ) == false )
        {
            markGraphBroken( "dependency cycle" );
            return true;
        }
        if ( listOrder.empty() )
            return false;

        SW_LOG_TRACE_ID( "ModuleHotReloadManager.CascadeReloadCount", "Cascade reload count=%#", static_cast<uint32>( listOrder.size() ) );

        const float64         msPerSecond = static_cast<float64>( constant::time::kMillisecondsPerSecond );
        Stopwatch             phaseWatch;
        vector<PreparedEntry> listPrepared;
        const bool            bPrepared = prepareCascade( listOrder, listPrepared );
        _cascadePhases._prepareMs       = phaseWatch.getElapsed().toSeconds() * msPerSecond;
        if ( bPrepared == false )
        {
            abortPrepared( listPrepared, 0 );
            return true;
        }

        // 배치 직전 콜백의 거절은 적용 전 실패다. 아무것도 언로드하지 않았으니 새 라이브러리만 버리고 옛 라이브러리로 계속 돈다.
        // 나중에 더한 것(바깥 층)부터 부르고 처음 거절에서 멈춘다. 콜백이 자기 구독을 놓아도 그 항목은 순회가 끝난 뒤 빠진다.
        phaseWatch.restart();
        const bool bCommitAccepted = _onBeforeCommitBatch.broadcastUntilReverse( []( bool bAccepted )
        { return bAccepted == false; }, listOrder ) == false;
        _cascadePhases._suspendMs  = phaseWatch.getElapsed().toSeconds() * msPerSecond;
        if ( bCommitAccepted == false )
        {
            SW_LOG_ERROR_ID( "ModuleHotReloadManager.CascadeReloadRefusedBefore", "Cascade reload refused before the first commit — keeping the previous modules" );
            abortPrepared( listPrepared, 0 );
            return true;
        }

        _deferredUnloadQueue.beginBatch();
        phaseWatch.restart();
        const bool bCommitted    = commitCascade( listPrepared );
        _cascadePhases._commitMs = phaseWatch.getElapsed().toSeconds() * msPerSecond;
        if ( bCommitted == false )
            return true;

        // 새 라이브러리가 모두 로드됐다. 의존 모듈이 옛 라이브러리에 바인딩돼 있으면, 옛 라이브러리를 언로드한 지금 거기로 점프하는 코드가 죽는다. 여기서 막는다.
        if ( verifyModuleBindings() == false )
        {
            markGraphBroken( "a module is bound to a stale dependency image after the cascade" );
            return true;
        }
        if ( _bReloadGraphBroken == SW_FALSE ) // 리로드 직후 콜백의 결함도 그래프를 막는다 — 그런 리로드는 성공으로 세지 않는다
            ++_completedReloadCount;
        return true;
    }

    ModuleHotReloadManager::ModuleRecord::ModuleRecord() noexcept
        : _pClient{ nullptr }
        , _moduleName{}
        , _listDependsOn{}
        , _originalModulePath{}
        , _tempModulePath{}
        , _libraryName{}
        , _library{}
        , _loadedSourceStat{}
        , _debounceStat{}
        , _debounceTimer{}
        , _bPendingReload{ false }
        , _bMtimeDebouncing{ false }
        , _bForceReload{ false }
    {
    }
} // namespace sw
