#include "pch.h"

#include "Dev/Tools/Module/HotReload/ModuleHotReloadManager.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/PlatformOSHeaders.h"
#include "Core/Base/StdHeaders.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Container/unordered_set.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Diagnostics/ShutdownPhaseLog.h"
#include "Core/Event/EventDispatcherSubsystem.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Module/DynamicLibrary.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Process/Process.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/MonotonicClock.h"
#include "Core/Time/Stopwatch.h"

#include "Dev/Tools/AssetReload/HotReloadTrackerSubsystem.h"
#include "Dev/Tools/FileWatch/FileChangeWatcher.h"
#include "Dev/Tools/Module/HotReload/IReloadableModuleClient.h"
#include "Dev/Tools/Module/HotReload/ModuleCallGuard.h"
#include "Dev/Tools/Module/HotReload/ModuleLibraryPatch.h"

#include "Engine/Base/CommandletRegistration.h"
#include "Engine/Base/Module/EngineABIUtil.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/System/Module/ModuleAutoRegisterHeads.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "sw/config/ConfigConstants.h"

#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    /** @brief 연쇄 리로드에서 준비를 마친 모듈 하나(기록과 로드해 둔 새 라이브러리)입니다. */
    struct ModuleHotReloadManager::PreparedEntry
    {
        ModuleRecord*  _pRecord{ nullptr };
        PreparedShadow _shadow;
    };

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
                    return DynamicLibrary::findLibraryBaseContaining( reinterpret_cast<const void*>( pThunk->u1.Function ) );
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
            static bool isBoundTo( [[maybe_unused]] DynamicLibraryView module, [[maybe_unused]] string_view dependencyName, [[maybe_unused]] string_view dependencyFileName, [[maybe_unused]] DynamicLibraryView expected, const void*& pOutActual,
                                   const void*& pOutExpected )
            {
#if defined( SW_PLATFORM_WINDOWS )
                pOutExpected = expected.getOSHandle();
                pOutActual   = findBoundImportLibrary( module, dependencyFileName );
                return pOutActual == nullptr || pOutActual == pOutExpected;
#elif defined( SW_PLATFORM_LINUX )
                fixed_string<constant::buffer::kMax256> digestSymbolName;
                pOutExpected = nullptr;
                pOutActual   = nullptr;
                // 기호 이름은 잘리면 다른 기호를 찾는다. 넘치면 결속을 가리지 못하니 어긋남으로 보고 다시 읽기를 막는다.
                if ( formatstring( digestSymbolName, "sw_moduleEngineABIDigest_%#", dependencyName ).isTruncated() )
                {
                    SW_LOG_ERROR_ID( "ModuleHotReloadManager.DigestSymbolNameTooLong", "의존 '%#' 의 다이제스트 기호 이름이 %# 바이트를 넘는다", dependencyName, constant::buffer::kMax256 );
                    return false;
                }
                pOutExpected = expected.findSymbol( digestSymbolName.view() );
                // 다이제스트가 없는 모듈(정적 링크 · 다이제스트를 박기 전 빌드)은 가릴 방법이 없다. 어긋남으로 보지 않는다.
                if ( pOutExpected == nullptr )
                    return true;
                pOutActual = module.findSymbol( digestSymbolName.view() );
                return pOutActual == nullptr || pOutActual == pOutExpected;
#else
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
                return ModuleShadowCopy::validateModuleBytes( moduleName, modulePath.str(), bytes, "rebuild the engine and its modules together" );
            }
        };
    } // namespace

    ModuleHotReloadManager::ModuleHotReloadManager( FileChangeWatcher& fileWatch, ModuleOpenMode openMode, unique_ptr<IModuleImageSource> pImageSource )
        : _mapModule{}
        , _listSharedModule{}
        , _pImageSource{ std::move( pImageSource ) }
        , _listFailedBuildName{}
        , _buildWatch{ fileWatch }
        , _onBeforeCommitBatch{}
        , _reloadHolds{}
        , _flushWorkers{}
        , _deferredUnloadQueue{ kMaxDeferredUnloadBatchCount }
        , _shadowCopySerials{}
        , _cascadePhases{}
        , _openMode{ openMode }
        , _completedReloadCount{ 0 }
        , _finishedReloadCount{ 0 }
        , _bReloadGraphBroken{ SW_FALSE }
        , _reserved{ 0 }
    {
        SW_ASSERT( _pImageSource != nullptr );
        // 지운 수일 뿐이다. 실행 뿌리를 물려받은 앞 프로세스가 같은 pid 로 남긴 사본이 있으면 여기서 지운다.
        (void)ModuleShadowCopy::removeCopies( ModuleShadowCopy::getCopyFolder() );
    }

    ModuleHotReloadManager::~ModuleHotReloadManager()
    {
        shutdown();
    }

    void ModuleHotReloadManager::shutdown()
    {
        // 아래 언로드가 콜백을 부르지 않도록 칸을 지금 비운다(매니저가 내려가는 중이라 다시 설 인스턴스가 없다).
        _flushWorkers = {};
        for ( auto& [name, pRecord] : _mapModule )
        {
            pRecord->_pClient = nullptr;
        }
        _onBeforeCommitBatch.removeAll();
        _reloadHolds.removeAll();

        // 단계가 끝날 때마다 한 줄을 남긴다(ModuleUnloadStage 의 몫은 줄의 시각 차이로 가른다). `SW_PROFILE_SCOPE` 는 쓰지 않는다 — 종료 뒤에는 프레임 표가 다시 접히지 않고,
        // 소멸자의 두 번째 호출 · 엔진 없는 테스트에서는 구간이 찾는 프로파일러 서비스가 없다. 모듈이 없는 호출(그 두 번째 호출)은 남기지 않는다.
        const bool bHasModules = _mapModule.empty() == false;
        const auto logPhase    = [bHasModules]( const utf8* pPhaseName )
        {
            if ( bHasModules )
                ShutdownPhaseLog::write( "ModuleHotReload", pPhaseName );
        };
        _buildWatch.stopWatching();
        logPhase( "stopWatching" );

        // 언로드를 미룬 옛 라이브러리를 먼저 언로드한다. 그것들은 같은 배치의 미룬 라이브러리나 지금 살아 있는 라이브러리에 바인딩돼 있으므로, 살아
        // 있는 모듈을 먼저 언로드하면 옛 라이브러리의 정적 소멸자가 언로드된 코드로 점프할 수 있다.
        _deferredUnloadQueue.unloadAll();
        logPhase( "deferredUnload" );

        vector<string> listName;
        listName.reserve( _mapModule.size() );
        for ( const auto& [name, pRecord] : _mapModule )
        {
            listName.push_back( name );
        }

        // 의존 순서의 역순으로 언로드한다 — 의존하는 모듈을 먼저, 기반 모듈을 나중에. 그래프가 깨졌거나 정렬이 지면 등록 표 순서(아무 순서) 그대로 내린다.
        vector<string> listOrder;
        const bool     bSorted = _bReloadGraphBroken == SW_FALSE && ModuleDependencyOrder::sortByDependency( makeDependsOnMap(), listName, listOrder );
        if ( bSorted == false && _bReloadGraphBroken == SW_FALSE )
            SW_LOG_ERROR_ID( "ModuleHotReloadManager.TopologicalSortFailedDuring", "Topological sort failed during shutdown — unloading in arbitrary order" );
        const vector<string>& listUnload = bSorted ? listOrder : listName;
        logPhase( "sortOrder" );
        for ( size_t index = 0; index < listUnload.size(); ++index )
        {
            const string& name = bSorted ? listUnload[listUnload.size() - 1 - index] : listUnload[index];
            if ( ModuleRecord* const pRecord = findRecord( name ) )
                unloadModule( *pRecord );
        }
        clearRecords();
        unloadSharedModules();
        logPhase( "sharedModules" );

        // 사본은 모두 내린 뒤 한 번 훑어 지운다. 내리기 전에 훑으면 Windows 는 매핑된 사본마다 지우기가 지고, 모듈마다 또 지웠다.
        // 공용 모듈은 원본을 바로 연다(`loadSharedModule`) — 이 폴더에 사본이 없다. 지운 수일 뿐이고, 못 지운 것(프로세스 끝까지 둔 라이브러리)은 실행 뿌리째 주인 정리(`OutputCleanup`)가 거둔다.
        (void)ModuleShadowCopy::removeCopies( ModuleShadowCopy::getCopyFolder() );
        logPhase( "removeCopies" );
    }

    bool ModuleHotReloadManager::loadSharedModule( string_view moduleName )
    {
        for ( [[maybe_unused]] const auto& [registeredName, pRegisteredRecord] : _mapModule )
        {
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

        const AbsolutePath moduleDir = _pImageSource->getModuleFolder();
        if ( FileUtil::isFolder( moduleDir ) == false )
        {
            SW_LOG_ERROR_ID( "ModuleHotReloadManager.ModuleDirectoryDoesNot", "Module directory does not exist: %#", moduleDir.str() );
            return false;
        }
        // 바깥 빌드의 신호는 모듈 폴더의 성공 스탬프다(`update`). 감시는 첫 등록이 한 번 건다 — 모듈이 없는 프로세스(테스트)는 감시 스레드를 띄우지 않는다.
        if ( _openMode == ModuleOpenMode::ShadowCopy && _buildWatch.isWatching() == false )
            _buildWatch.watchModuleFolder( moduleDir );

        // 의존의 의존도 제 의존이다 — 바탕 키트를 상속한 규칙 키트의 헤더를 쓰면 링커가 바탕 키트까지 import 에 적는데, 매니페스트는 직접 의존만 적는다.
        // 의존은 먼저 등록되므로 그 기록의 목록은 이미 전이까지 펼친 것이다.
        vector<string> listAllDependsOn;
        for ( const string& dependencyName : listDependsOn )
        {
            VectorUtil::addUnique( listAllDependsOn, dependencyName );
            const ModuleRecord* const pDependency = findRecord( dependencyName );
            if ( pDependency == nullptr )
                continue; // 이 매니저가 올리지 않은 의존(공용 GameFramework · Engine)
            for ( const string& indirectName : pDependency->_listDependsOn )
            {
                VectorUtil::addUnique( listAllDependsOn, indirectName );
            }
        }

        // 의존 목록은 로드 전에 둔다 — 섀도 복사본이 의존 모듈의 import 를 그 의존의 지금 이름으로 바꿀 때 읽는다.
        ModuleRecord& moduleRecord       = getOrCreateRecord( moduleName );
        moduleRecord._listDependsOn      = std::move( listAllDependsOn );
        moduleRecord._moduleName         = moduleName;
        moduleRecord._tempModulePath     = {};
        moduleRecord._originalModulePath = _pImageSource->findModulePath( moduleName );
        if ( loadShadowCopyModule( moduleRecord ) )
        {
            if ( validateBindings( moduleName, moduleRecord ) == false ) // 앞서 올린 모듈의 바인딩은 새 모듈이 바꾸지 못한다 — 새것만 본다
                markGraphBroken( "a module is bound to a stale dependency image after registration" );
            return true;
        }

        // commit 은 새 핸들을 컨텍스트에 넣은 뒤 등록이나 onAfterReload 가 지면 실패를 돌려준다. 그대로 지우면 라이브러리 · 등록한 타입 ·
        // 섀도 파일이 프로세스 끝까지 남으므로, 등록을 거두기 전에 평소처럼 내린다.
        if ( moduleRecord._library.isValid() )
        {
            unloadModule( moduleRecord );
            ModuleShadowCopy::removeArtifacts( span<const AbsolutePath>( &moduleRecord._tempModulePath, 1 ) );
        }
        const auto recordIt = ContainerUtil::find( _mapModule, moduleName );
        if ( recordIt != _mapModule.end() )
            _mapModule.erase( recordIt );
        return false;
    }

    void ModuleHotReloadManager::queueReload( string_view moduleName )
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

        ModuleRecord* const pRecord = findRecord( moduleName );
        if ( pRecord == nullptr )
            return;

        ModuleRecord& context = *pRecord;
        SW_LOG_INFO_ID( "HotReload.ManualQueued", "Manual hot reload queued for %# (debounce %#ms)...",
                        moduleName, kMtimeDebounce.toMilliseconds() );
        context._debounceStat = FileStat{};
        (void)FileUtil::tryGetFileStat( context._originalModulePath, context._debounceStat ); // 빌드 도중이라 없으면 빈 도장 - 다음 확인에서 도장이 달라 다시 기다린다
        context._debounceTimer.restart();
        context._bMtimeDebouncing = true;
        context._bForceReload     = true;
    }

    void ModuleHotReloadManager::applyFinishedBuild( const ModuleBuildPoll& build )
    {
        if ( build._bFinished == false )
            return;
        if ( build._bSucceeded == false )
        {
            // 빌드 실패도 모듈 리로드 실패다 — 옛 이미지로 계속 돈다(집계가 낡음으로 보인다). 이 프로세스가 시작한 빌드만 여기에 온다.
            if ( HotReloadTrackerSubsystem* const pTracker = engine::EngineScopeUtil::findSubsystem<HotReloadTrackerSubsystem>() )
                pTracker->record( HotReloadType::Module, build._finishedModuleName, ReloadResult::Failed, "the module build failed - the previous image runs" );
            _listFailedBuildName.push_back( build._finishedModuleName );
            // 실패한 빌드가 다시 쓴 모듈은 반쯤 완성된 집합일 수 있으므로 로드하지 않는다. 파일은 그대로라 다음에 성공한 빌드의 변경과 함께 로드된다.
            // 리로드 잡음(`addReloadLock`)에 막혀 대기로 남은 모듈도 같다 — 잡음이 풀릴 때 읽을 원본은 진 빌드가 쓴 것이다.
            const vector<string> listDropped = takeScheduledReloads();
            for ( [[maybe_unused]] const string& name : listDropped )
            {
                SW_LOG_WARNING_ID( "ModuleHotReloadManager.BuildFailedNotReloaded", "Build failed - %# is not reloaded from its partial output", name );
            }
            if ( listDropped.empty() == false )
                ++_finishedReloadCount; // 버린 예약도 끝난 것이다 — 세지 않으면 예약한 쪽(`ModuleHotReloadController::isReloadPending`)이 오지 않을 연쇄를 기다린다
            return;
        }
        // 성공: 다시 쓴 모듈은 `update` 가 바깥 빌드와 같은 길(`queueRebuiltModules`)로 올린다. 여기서는 빌드를 청한 모듈만 따로 예약한다 —
        // 바뀐 것이 없어도(할 일 없는 빌드) 한 번 다시 올려, 예약한 쪽(`ModuleHotReloadController::queueRebuild`)이 기다리는 연쇄가 끝난다.
        if ( build._finishedModuleName.empty() == false && ContainerUtil::contains( _mapModule, build._finishedModuleName ) )
            queueReload( build._finishedModuleName );
    }

    void ModuleHotReloadManager::queueRebuiltModules()
    {
        if ( _openMode == ModuleOpenMode::Direct )
            return; // 원본을 바로 연 실행은 갈아 끼우지 못한다(`queueReload` 가 같은 까닭으로 거절한다)
        for ( auto& [name, pContext] : _mapModule )
        {
            ModuleRecord& context = *pContext;
            FileStat      sourceStat{};
            if ( FileUtil::tryGetFileStat( context._originalModulePath, sourceStat ) == false || sourceStat == context._loadedSourceStat )
                continue; // 없으면(빌드가 아직 쓰는 중) 바뀐 것으로 보지 않는다
            SW_LOG_TRACE_ID( "ModuleHotReloadManager.ModuleBuildStampChanged", "Module build stamp changed — queuing reload for %#", context._moduleName );
            context._bPendingReload = true;
        }
    }

    void ModuleHotReloadManager::clearFailedBuilds()
    {
        HotReloadTrackerSubsystem* const               pTracker = engine::EngineScopeUtil::findSubsystem<HotReloadTrackerSubsystem>();
        vector<HotReloadTrackerSubsystem::BatchResult> listResult;
        VectorUtil::sortUnique( _listFailedBuildName ); // 거듭 진 이름은 같은 낡음이다. 집계는 이름마다 풀어 차례와 무관하다
        for ( string& name : _listFailedBuildName )
        {
            const ModuleRecord* const pRecord    = findRecord( name );
            const bool                bScheduled = pRecord != nullptr && ( pRecord->_bPendingReload || pRecord->_bMtimeDebouncing || pRecord->_bForceReload );
            if ( bScheduled == false )
                listResult.push_back( HotReloadTrackerSubsystem::BatchResult{ std::move( name ), string{}, ChangeResult::Unchanged } );
        }
        _listFailedBuildName.clear();
        if ( pTracker != nullptr )
            pTracker->recordBatch( HotReloadType::Module, listResult ); // `Unchanged` 는 낡은 이름만 풀고 갱신으로 세지 않는다
    }

    vector<string> ModuleHotReloadManager::takeScheduledReloads()
    {
        vector<string> listName;
        for ( auto& [name, pContext] : _mapModule )
        {
            ModuleRecord& context    = *pContext;
            const bool    bScheduled = context._bPendingReload || context._bMtimeDebouncing || context._bForceReload;
            if ( bScheduled == false )
                continue;
            listName.push_back( context._moduleName );
            context._bPendingReload   = false;
            context._bMtimeDebouncing = false;
            context._bForceReload     = false;
        }
        return listName;
    }

    void ModuleHotReloadManager::update()
    {
        // 바깥 빌드는 모듈 DLL 의 쓰기가 아니라 성공 스탬프로 본다(연쇄 빌드가 모듈을 하나씩 다시 쓰는 도중의 반쯤 링크된 집합을 올리지 않는다).
        // 이 프로세스가 시작한 빌드가 도는 동안은 변경을 모아 두기만 한다(`notifyBuildStarted`).
        const ModuleBuildPoll build = _buildWatch.poll();
        applyFinishedBuild( build );
        const bool bBuildInProgress = build._bInProgress;
        // 성공한 빌드의 끝은 누가 돌렸든 한 규칙이다 — 동적 모듈을 모두 지은 빌드이므로 로드한 도장과 다른 원본을 모두 올린다. 청한 이름 하나만 올리면
        // 모듈이 아닌 대상(`EditorAll`)은 아무것도 올리지 않고, 함께 다시 링크된 모듈(게임이 쓰는 키트)은 옛 이미지로 남는다.
        if ( build._bRebuiltModulesReady )
        {
            queueRebuiltModules();
            clearFailedBuilds();
        }
        for ( auto& [name, pContext] : _mapModule )
        {
            ModuleRecord& context = *pContext;
            if ( context._bMtimeDebouncing == false || bBuildInProgress )
                continue;

            if ( context._debounceTimer.getElapsed() < kMtimeDebounce )
                continue;

            FileStat   sourceStat{};
            const bool bReadable = FileUtil::tryGetFileStat( context._originalModulePath, sourceStat );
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

        // 리로드 잡음에 막혀 대기로 남은 모듈도 빌드가 도는 동안은 올리지 않는다 — 그 원본을 지금 다시 쓰고 있을 수 있다.
        if ( bBuildInProgress )
            return;
        if ( _bReloadGraphBroken == SW_TRUE )
        {
            // 막힌 그래프에서 온 변경은 올리지 못한다. 말없이 대기로 두면 새 코드가 돌고 있다고 여기므로 실패로 알리고 예약을 비운다.
            const vector<string>             listRefused = takeScheduledReloads();
            HotReloadTrackerSubsystem* const pTracker    = engine::EngineScopeUtil::findSubsystem<HotReloadTrackerSubsystem>();
            for ( const string& name : listRefused )
            {
                SW_LOG_ERROR_ID( "ModuleHotReloadManager.ReloadGraphBrokenRestart", "Reload graph is broken — restart the process (ignored %#)", name );
                if ( pTracker != nullptr )
                    pTracker->record( HotReloadType::Module, name, ReloadResult::Failed, "the reload graph is broken - restart the process" );
            }
            if ( listRefused.empty() == false )
                ++_finishedReloadCount;
            return;
        }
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

        if ( listPendingRoot.empty() )
            return; // 의존 표는 모듈 수만큼 이름 · 목록을 복사한다 — 리로드가 없는 프레임마다 짓지 않는다
        BLOCK( "Reload Cascade" )
        {
            vector<string>                            listSubgraph;
            const ModuleDependencyOrder::DependsOnMap mapDependsOn = makeDependsOnMap();
            for ( const string& root : listPendingRoot )
            {
                ModuleDependencyOrder::collectDependentClosure( mapDependsOn, root, listSubgraph );
            }
            // 이 연쇄가 대상 모듈을 지금 원본으로 다시 올린다 — 기다리던 예약(디바운스 · 강제)까지 치른 것이다. 남겨 두면 디바운스가 끝난 뒤 같은 원본을 한 번 더 올리고,
            // 준비에서 진 연쇄도 같은 원본으로 한 번 더 진다(빌드를 청한 모듈은 `applyFinishedBuild` 가 강제 예약도 건다).
            for ( const string& name : listSubgraph )
            {
                if ( ModuleRecord* const pRecord = findRecord( name ) )
                {
                    pRecord->_bMtimeDebouncing = false;
                    pRecord->_bForceReload     = false;
                }
            }
            if ( listSubgraph.empty() == false )
                reloadCascade( listSubgraph );
        }
    }

    void ModuleHotReloadManager::rebindModuleClient( string_view moduleName, IReloadableModuleClient& client )
    {
        getOrCreateRecord( moduleName )._pClient = &client;
    }

    void ModuleHotReloadManager::unregisterModuleClient( string_view moduleName, const IReloadableModuleClient& client )
    {
        ModuleRecord* const pRecord = findRecord( moduleName );
        if ( pRecord != nullptr && pRecord->_pClient == &client )
            pRecord->_pClient = nullptr;
    }

    Subscription ModuleHotReloadManager::addOnBeforeCommitBatch( const OnBeforeCommitBatchDelegate& delegate )
    {
        return _onBeforeCommitBatch.add( delegate );
    }

    Subscription ModuleHotReloadManager::addReloadLock( const ReloadLockDelegate& delegate )
    {
        return _reloadHolds.add( delegate );
    }

    void ModuleHotReloadManager::rebindFlushWorkers( FlushWorkersDelegate delegate )
    {
        _flushWorkers = std::move( delegate );
    }

    void ModuleHotReloadManager::markGraphBroken( string_view reason )
    {
        _bReloadGraphBroken = SW_TRUE;
        SW_LOG_ERROR_ID( "ModuleHotReloadManager.ReloadGraphBrokenRestart2", "Reload graph broken (%#) — restart the process; further hot reloads are disabled",
                         reason );
    }

    bool ModuleHotReloadManager::validateModuleBindings() const
    {
        bool bAllBound = true;
        for ( const auto& [moduleName, pModuleRecord] : _mapModule )
        {
            if ( validateBindings( moduleName, *pModuleRecord ) == false )
                bAllBound = false;
        }
        return bAllBound;
    }

    bool ModuleHotReloadManager::validateBindings( string_view moduleName, const ModuleRecord& moduleRecord ) const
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
        const ModuleRecord* const pRecord = findRecord( moduleName );
        return pRecord != nullptr ? pRecord->_library.getView() : DynamicLibraryView{};
    }

    bool ModuleHotReloadManager::registerModuleTypes( string_view moduleName )
    {
        ModuleRecord* const pRecord = findRecord( moduleName );
        return pRecord != nullptr && pRecord->_library.registerTypes();
    }

    void ModuleHotReloadManager::unregisterModuleTypes( string_view moduleName )
    {
        if ( ModuleRecord* const pRecord = findRecord( moduleName ) )
            pRecord->_library.unregisterTypes();
    }

    ModuleHotReloadManager::ModuleRecord* ModuleHotReloadManager::findRecord( string_view moduleName ) const
    {
        const auto it = ContainerUtil::find( _mapModule, moduleName );
        return it != _mapModule.end() ? it->second.get() : nullptr;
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

    ModuleDependencyOrder::DependsOnMap ModuleHotReloadManager::makeDependsOnMap() const
    {
        ModuleDependencyOrder::DependsOnMap mapDependsOn;
        mapDependsOn.reserve( _mapModule.size() );
        for ( const auto& [name, pRecord] : _mapModule )
        {
            mapDependsOn.emplace( name, pRecord->_listDependsOn );
        }
        return mapDependsOn;
    }

    void ModuleHotReloadManager::populateShadowCopyParams( const ModuleRecord& context, ShadowCopyParams& outParams ) const
    {
        outParams._moduleName              = context._moduleName;
        outParams._originalModulePath      = context._originalModulePath;
        outParams._bReplacingLoadedLibrary = context._library.isValid();
        // 자동화 실행은 프로세스마다 모듈 150 여 개의 PDB 를 복사하느라 기동이 0.6 초 길었다. 프로세스 안의 심볼 풀이는 `Bin/Symbols` 의 원본을 이름으로 찾아 복사본을 쓰지 않는다.
        const CommandLine* const pCommandLine = engine::EngineScopeUtil::findSubsystem<CommandLine>();
        outParams._bCopyDebugSymbols          = pCommandLine == nullptr || pCommandLine->isAutomatedRun() == false || Process::isDebuggerPresent();

        // 이 매니저가 올리지 않은 의존(공용 GameFramework · Engine)은 넣지 않는다 — 원래 이름 그대로 이미 올라온 라이브러리에 묶인다.
        for ( const string& dependencyName : context._listDependsOn )
        {
            const auto dependencyIt = _mapModule.find( dependencyName );
            if ( dependencyIt != _mapModule.end() )
                outParams._listDependencyLibrary.push_back( ShadowCopyParams::ModuleLibrary{ dependencyIt->first, &dependencyIt->second->_libraryName } );
        }

        outParams._listRegisteredLibrary.reserve( _mapModule.size() );
        for ( const auto& [registeredName, pRegisteredRecord] : _mapModule )
        {
            const ModuleRecord& registeredRecord = *pRegisteredRecord;
            outParams._listRegisteredLibrary.push_back( ShadowCopyParams::ModuleLibrary{ registeredName, &registeredRecord._libraryName } );
        }
    }

    bool ModuleHotReloadManager::loadShadowCopyModule( ModuleRecord& context )
    {
        PreparedShadow prepared;
        if ( prepareShadowCopy( context, prepared ).has_value() == false )
            return false; // 까닭은 준비가 이미 로그로 남겼다
        const expected<void> committed = commitShadowCopy( context, prepared );
        if ( committed.has_value() == false )
            SW_LOG_ERROR_ID( "ModuleHotReloadManager.ModuleNotStarted", "Module %# was loaded but could not start: %#", context._moduleName, committed.error() );
        retireImage( context, prepared ); // 같은 이름을 다시 등록했을 때만 옛 이미지가 있다
        return committed.has_value();
    }

    expected<void> ModuleHotReloadManager::prepareShadowCopy( ModuleRecord& context, PreparedShadow& outShadow )
    {
        outShadow = {};
        BLOCK( "Check Original Module" )
        {
            if ( FileUtil::exists( context._originalModulePath ) == false )
            {
                SW_LOG_ERROR_ID( "ModuleHotReloadManager.OriginalModuleNotFound", "Original module not found: %#", context._originalModulePath.c_str() );
                return unexpected( Error{ Error::Type::NotFound, "the built module file is missing", context._originalModulePath.str() } );
            }
        }

        outShadow._sourceStat = FileStat{};
        if ( FileUtil::tryGetFileStat( context._originalModulePath, outShadow._sourceStat ) == false )
            SW_LOG_WARNING_ID( "ModuleHotReloadManager.CannotReadTimeNext", "Cannot read the time of %# - the next build stamp check reloads it again", context._originalModulePath.str() );

        AbsolutePath libraryPath = context._originalModulePath;
        if ( _openMode == ModuleOpenMode::Direct )
        {
            if ( ModuleHotReloadManagerInternal::isLibraryFileUsable( context._moduleName, libraryPath ) == false )
                return unexpected( Error{ Error::Type::Unsupported, "the module file was rejected before loading (see the log)", context._moduleName } );
        }
        else
        {
            // 원본을 대조하고 세대 이름을 붙여 복사본으로 쓴다. 로드하기 전이라 대조에 걸린 모듈의 정적 초기화는 돌지 않는다.
            ShadowCopyParams params;
            populateShadowCopyParams( context, params );
            if ( _pImageSource->writeShadowCopy( params, _shadowCopySerials, context._libraryName, outShadow._tempPath ) == false )
                return unexpected( Error{ Error::Type::Unsupported, "the module file was rejected or could not be copied (see the log)", context._moduleName } );
            libraryPath = outShadow._tempPath;
        }
        outShadow._libraryName = context._libraryName._current;

        BLOCK( "Load Dynamic Library" )
        {
            // 불변 조건: 올릴 때마다 전역 헤드를 비우므로(`ModuleLibrary::open`) 여기에 들어올 때 헤드는 항상 비어 있다(연쇄 교체의 두 번째 모듈 이후도 마찬가지다).
            // abort 는 이 스냅샷을 되돌리므로, 정상 상태에서는 빈 값으로 되돌리는 것이 올바른 결과다.
            outShadow._previousHeads = engine::ModuleRegistrationUtil::peekGlobalAutoRegisterHeads();

            // 새 이미지의 정적 등록자는 옛 이미지가 도는 동안 만들어지지만 사슬에만 달리고(`ScopedModuleLibraryLoad`), 커밋이 옛 이미지를 뗀 뒤 붙인다 — 같은 이름이 겹치지 않는다.
            // 새 이미지의 등록자가 모두 이 모듈 것이어야 커밋이 그 이름으로 올리고 내린다. `open` 이 대조하고, 걸리면 적용 전에 거절한다(옛 라이브러리는 그대로).
            outShadow._library = _pImageSource->openLibrary( context._moduleName, libraryPath );
            if ( outShadow._library.isValid() == false )
            {
                SW_LOG_ERROR_ID( "ModuleHotReloadManager.FailedLoadDynamicLibrary", "Failed to load dynamic library (keeping old): %#", libraryPath.c_str() );
                abortShadowCopy( context, outShadow );
                outShadow = {};
                return unexpected( Error{ Error::Type::ExternalFailure, "the new module image could not be loaded (see the log)", context._moduleName } );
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
                    SW_DELEGATE_LAMBDA( Delegate<void()>, [&context, &bAccepted, &newLibrary]()
                {
                    bAccepted = context._pClient->isLibraryUsable( newLibrary );
                } ),
                    faultCode );
                if ( bCompleted == false || bAccepted == false )
                {
                    const utf8* pResult = context._library.isValid() ? "keeping the old module" : "it is not loaded";
                    if ( bCompleted == false )
                    {
                        SW_LOG_ERROR_ID( "ModuleHotReloadManager.ModuleFaultedCodeX", "Module %# faulted (code 0x%08x) while the host checked it — %#", context._moduleName,
                                         faultCode, pResult );
                    }
                    else
                    {
                        SW_LOG_ERROR_ID( "ModuleHotReloadManager.ModuleRejectedHostBefore", "Module %# was rejected by the host before it took over — %#", context._moduleName, pResult );
                    }
                    abortShadowCopy( context, outShadow );
                    outShadow = {};
                    return unexpected( Error{ Error::Type::Unsupported, bCompleted ? "the host rejected the new module image" : "the new module image faulted while the host checked it", context._moduleName } );
                }
            }
        }

        return {};
    }

    expected<void> ModuleHotReloadManager::commitShadowCopy( ModuleRecord& context, PreparedShadow& prepared )
    {
        if ( context._library.isValid() )
        {
            // onBeforeReload 가 모듈 자원을 건드리기 전에 워커가 옛 라이브러리에서 빠져나와 있어야 한다.
            flushTasksBeforeUnload();
            detachImage( context );
        }
        swapImage( context, prepared );
        const expected<void> started = startImage( context );
        if ( started.has_value() )
            SW_LOG_INFO_ID( "ModuleHotReloadManager.ModuleLoadedShadow", "Module loaded (%#)", context._tempModulePath.empty() ? context._originalModulePath.c_str() : context._tempModulePath.c_str() );
        return started;
    }

    void ModuleHotReloadManager::detachImage( ModuleRecord& context )
    {
        if ( context._pClient != nullptr )
            context._pClient->onBeforeReload();
        flushTasksBeforeUnload(); // onBeforeReload 가 내며 남긴 작업까지 비운다
        context._library.unregisterTypes();
    }

    expected<void> ModuleHotReloadManager::startImage( ModuleRecord& context )
    {
        // 등록이 지면(올린 것은 걷혔다) 그 타입이 없는 채 onAfterReload 로 인스턴스를 세우지 않는다.
        if ( context._library.registerTypes() == false )
            return unexpected( Error{ Error::Type::Conflict, "the module types could not be registered (see the log)", context._moduleName } );
        return invokeAfterReload( context );
    }

    void ModuleHotReloadManager::swapImage( ModuleRecord& inoutRecord, PreparedShadow& inoutShadow )
    {
        std::swap( inoutRecord._library, inoutShadow._library );
        std::swap( inoutRecord._tempModulePath, inoutShadow._tempPath );
        std::swap( inoutRecord._libraryName._loaded, inoutShadow._libraryName );
        std::swap( inoutRecord._loadedSourceStat, inoutShadow._sourceStat );
        inoutRecord._libraryName._current = inoutRecord._libraryName._loaded;
        inoutShadow._bSwapped             = inoutShadow._bSwapped == false;
    }

    void ModuleHotReloadManager::retireImage( const ModuleRecord& context, PreparedShadow& inoutShadow )
    {
        // 남은 이미지를 가리키는 것이 어딘가 있을 수 있어 바로 언로드하지 않는다. 그래프가 깨진 경우도 같다(핸들을 잃지 않는다).
        if ( inoutShadow._library.isValid() )
            _deferredUnloadQueue.deferUnload( context._moduleName, inoutShadow._library.releaseLibrary(), inoutShadow._tempPath );
    }

    expected<void> ModuleHotReloadManager::invokeAfterReload( ModuleRecord& context )
    {
        // 새 라이브러리의 코드가 처음 도는 지점이다. 여기서 죽으면 에디터째 종료되어 저장하지 않은 작업을 잃으므로 보호한다.
        if ( context._pClient == nullptr )
            return {};
        uint32         faultCode{ 0 };
        expected<void> started{};
        const bool     bCompleted = ModuleCallGuard::run(
            SW_DELEGATE_LAMBDA( Delegate<void()>, [&context, &started]()
        {
            started = context._pClient->onAfterReload( context._library.getView() );
        } ),
            faultCode );
        if ( bCompleted == false )
        {
            SW_LOG_ERROR_ID( "ModuleHotReloadManager.ModuleFaultedCodeX2", "Module %# faulted (code 0x%08x) while starting after the reload — dropping what it handed out; save your work and restart",
                             context._moduleName, faultCode );
            markGraphBroken( "a module faulted in onAfterReload" );
            if ( context._pClient != nullptr )
                context._pClient->onReloadFault( faultCode );
            return unexpected( Error{ Error::Type::ExternalFailure, "the module faulted while starting - restart the process", context._moduleName } );
        }
        if ( started.has_value() == false )
            started.error().prependDetail( ": " ).prependDetail( context._moduleName );
        return started;
    }

    bool ModuleHotReloadManager::runAfterReload( string_view moduleName )
    {
        ModuleRecord* const pRecord = findRecord( moduleName );
        if ( pRecord == nullptr || pRecord->_library.isValid() == false )
        {
            SW_LOG_ERROR_ID( "ModuleHotReloadManager.ModuleNotLoadedNothing", "Module %# is not loaded - nothing to start", moduleName );
            return false;
        }
        const expected<void> started = invokeAfterReload( *pRecord );
        if ( started.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ModuleHotReloadManager.ModuleNotStarted", "Module %# was loaded but could not start: %#", moduleName, started.error() );
            return false;
        }
        return _bReloadGraphBroken == SW_FALSE;
    }

    void ModuleHotReloadManager::abortShadowCopy( ModuleRecord& context, PreparedShadow& prepared )
    {
        context._libraryName._current = context._libraryName._loaded;
        // 로드에 실패한 라이브러리가 정적 등록자를 일부 달았을 수 있어 라이브러리가 없어도 머리를 되돌린다(로드 전 값이라 정상이면 빈 값).
        engine::ModuleRegistrationUtil::setGlobalAutoRegisterHeads( prepared._previousHeads );
        prepared._library.unload(); // 타입을 올리기 전이라 걷을 등록이 없다

        prepared._previousHeads = engine::ModuleAutoRegisterHeads{};
        ModuleShadowCopy::removeArtifacts( span<const AbsolutePath>( &prepared._tempPath, 1 ) );
        prepared._tempPath   = {};
        prepared._sourceStat = FileStat{};
    }

    void ModuleHotReloadManager::unloadModule( ModuleRecord& context )
    {
        if ( context._pClient != nullptr && context._library.isValid() )
            context._pClient->onBeforeReload();

        if ( context._library.isValid() == false )
            return;
        SW_LOG_INFO_ID( "ModuleHotReloadManager.UnloadingModuleHandle", "Unloading module %# (handle=%#)", context._moduleName.c_str(), context._library.getView().getOSHandle() );
        StringBuilder<constant::buffer::kMax128> owner;
        owner.append( "Module " ).append( context._moduleName.c_str() );
        flushTasksBeforeUnload();
        ShutdownPhaseLog::write( owner.c_str(), "flush" ); // onBeforeReload 도 이 칸에 든다
        // 등록 걷기와 이미지 내리기를 따로 남긴다. 서비스가 없으면 `ModuleLibrary::unload` 가 등록을 걷지 않고 라이브러리를 둔다 — 같은 조건에서만 먼저 걷는다.
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() )
        {
            context._library.unregisterTypes();
            ShutdownPhaseLog::write( owner.c_str(), "unregisterTypes" );
        }
        context._library.unload();
        ShutdownPhaseLog::write( owner.c_str(), "freeLibrary" );
    }

    void ModuleHotReloadManager::unloadSharedModules()
    {
        if ( _listSharedModule.empty() )
            return;
        // 서비스가 이미 내려갔으면 등록을 제 이름으로 해제할 곳이 없다. `ModuleLibrary::unload` 가 라이브러리를 프로세스 끝까지 둔다.
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() == false )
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

    void ModuleHotReloadManager::flushTasksBeforeUnload()
    {
        // App 경로에서는 _flushWorkers(= GameHostLoop::flushRenderWorkers)가 실제로 비우고, 아래 폴백은 헤드리스 · 테스트에서만
        // 돈다. 제한 시간 상수는 양쪽이 함께 쓴다.

        // onBeforeReload 는 모듈에서 시작된 작업을 멈춰야 한다. 실행 중인 태스크를 비워 콜백이 옛 라이브러리에 들어가지 못하게 한다.
        // clear() 는 부르지 않는다. 그러면 관계없는 GPUScene · 씬 로드 작업까지 버리고 onTaskFinished 정리를 건너뛴다.
        // 도는 씬 로드는 취소하지 않고 멈춰 둔다 — 지은 씬만 코드가 있을 때 없애고, 같은 약속으로 다시 띄운다. 약속을 쥔 모듈 코드(씬 흐름)는 값으로 물어보기만 하고
        // 이어 부르기(`then`)를 걸지 않으므로 내려간 코드를 부르지 않는다. 새로 선 쪽은 `replayPendingLoadRequests` 로 이어받는다.
        SceneSubsystem* const pScenes = engine::EngineScopeUtil::findSubsystem<SceneSubsystem>(); // 서비스가 없으면(묶이기 전 · 내려간 뒤) nullptr
        if ( pScenes != nullptr )
            pScenes->suspendPendingLoad();

        // 렌더 스레드는 TaskSubsystem 밖에서 돈다. Present 훅이 모듈 코드를 실행 중일 수 있으므로 먼저 비운다.
        TaskSubsystem* const pTasks = engine::EngineScopeUtil::findSubsystem<TaskSubsystem>();
        if ( _flushWorkers.isBound() )
            _flushWorkers();
        // 엔진 전체 대기가 맞다 — 모듈 코드는 어떤 태스크든 가상 함수 · 델리게이트로 들어올 수 있어 낸 쪽으로 가를 수 없다(`GameHostLoop::flushRenderWorkers` 의 같은 주석).
        else if ( pTasks != nullptr )
            pTasks->waitAll( "ModuleHotReloadManager::pollBeforeUnload" );

        // 큐에 든 이벤트는 그것을 넣은 모듈의 vtable(소멸자 · 타입)을 가진다 — 워커를 비운 지금 배달하고 비워, 내려간 코드를 가리키는 이벤트가 남지 않게 한다.
        // 그 모듈의 구독자는 인스턴스와 함께 이미 풀렸으므로 남은 구독자(엔진 · 다른 모듈)만 받는다.
        EventDispatcherSubsystem* const pEventDispatcher = engine::EngineScopeUtil::findSubsystem<EventDispatcherSubsystem>();
        if ( pEventDispatcher != nullptr )
            pEventDispatcher->processEvents();
    }

    expected<void> ModuleHotReloadManager::prepareCascade( const vector<string>& listOrder, vector<PreparedEntry>& outListPrepared )
    {
        outListPrepared.reserve( listOrder.size() );
        for ( const string& name : listOrder )
        {
            auto found = _mapModule.find( name );
            if ( found == _mapModule.end() )
                continue;
            PreparedEntry entry;
            entry._pRecord                = found->second.get();
            const expected<void> prepared = prepareShadowCopy( *entry._pRecord, entry._shadow );
            if ( prepared.has_value() == false )
            {
                SW_LOG_ERROR_ID( "ModuleHotReloadManager.CascadePrepareFailedAborting", "Cascade prepare failed for %# — aborting, previous modules kept", name );
                return prepared;
            }
            outListPrepared.push_back( std::move( entry ) );
        }
        return {};
    }

    void ModuleHotReloadManager::abortPrepared( vector<PreparedEntry>& inoutListPrepared )
    {
        for ( PreparedEntry& entry : inoutListPrepared )
        {
            if ( entry._shadow._bSwapped == false )
                abortShadowCopy( *entry._pRecord, entry._shadow );
        }
    }

    expected<void> ModuleHotReloadManager::commitCascade( vector<PreparedEntry>& inoutListPrepared )
    {
        expected<void> result{};
        for ( PreparedEntry& entry : inoutListPrepared )
        {
            result = commitShadowCopy( *entry._pRecord, entry._shadow );
            if ( result.has_value() == false )
                break;
        }
        // 의존하는 모듈이 옛 라이브러리에 바인딩돼 있으면, 옛 라이브러리를 언로드하는 순간 거기로 점프하는 코드가 죽는다.
        if ( result.has_value() && validateModuleBindings() == false )
            result = unexpected( Error{ Error::Type::Conflict, "a module is bound to a stale dependency image after the cascade (see the log)" } );

        if ( result.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ModuleHotReloadManager.CascadeCommitFailedAborting", "Cascade commit failed — aborting remaining commits: %#", result.error() );
            abortPrepared( inoutListPrepared );
            if ( _bReloadGraphBroken == SW_FALSE )
                rollBackCascade( inoutListPrepared );
        }
        for ( PreparedEntry& entry : inoutListPrepared )
        {
            retireImage( *entry._pRecord, entry._shadow );
        }
        return result;
    }

    void ModuleHotReloadManager::rollBackCascade( vector<PreparedEntry>& inoutListPrepared )
    {
        for ( size_t remaining = inoutListPrepared.size(); remaining > 0; --remaining )
        {
            PreparedEntry& entry = inoutListPrepared[remaining - 1];
            detachImage( *entry._pRecord );
            if ( entry._shadow._bSwapped )
                swapImage( *entry._pRecord, entry._shadow );
        }

        bool bRestored = true;
        for ( const PreparedEntry& entry : inoutListPrepared )
        {
            const expected<void> restored = startImage( *entry._pRecord );
            if ( restored.has_value() )
                continue;
            SW_LOG_ERROR_ID( "ModuleHotReloadManager.ModuleNotRestored", "The previous image of %# could not be started again: %#", entry._pRecord->_moduleName, restored.error() );
            bRestored = false; // 나머지도 세운다 — 에디터가 서 있어야 재시작 전에 작업을 저장한다
        }
        if ( bRestored && validateModuleBindings() )
        {
            SW_LOG_WARNING_ID( "ModuleHotReloadManager.CascadeRolledBack", "The reload was rolled back - %# module(s) run their previous images", inoutListPrepared.size() );
            return;
        }
        if ( _bReloadGraphBroken == SW_FALSE ) // 다시 세우다 난 결함은 이미 막았다
            markGraphBroken( "the previous modules could not be restored" );
    }

    void ModuleHotReloadManager::reloadCascade( const vector<string>& listSubgraphName )
    {
        const MonotonicNanoseconds start         = MonotonicClock::now();
        _cascadePhases                           = ModuleReloadPhases{};
        const MonotonicNanoseconds buildFinished = _buildWatch.takeBuildFinishedTime();
        _cascadePhases._wait                     = buildFinished != MonotonicNanoseconds::min() ? start - buildFinished : Duration::zero();
        const expected<void> result              = runCascade( listSubgraphName );
        ++_finishedReloadCount;
        if ( result.has_value() )
            ++_completedReloadCount;
        HotReloadTrackerSubsystem* const pTracker = engine::EngineScopeUtil::findSubsystem<HotReloadTrackerSubsystem>();
        if ( pTracker == nullptr )
            return;
        fixed_string<constant::buffer::kMax512> reason;
        if ( result.has_value() == false )
            (void)formatstring( reason, "%#", result.error() ); // 집계 표의 한 줄이라 넘치면 자른다
        for ( const string& moduleName : listSubgraphName )
        {
            pTracker->record( HotReloadType::Module, moduleName, result.has_value() ? ReloadResult::Reloaded : ReloadResult::Failed, reason.view() );
        }
        pTracker->recordElapsed( HotReloadType::Module, MonotonicClock::now() - start );
        pTracker->recordModulePhases( _cascadePhases );
        SW_LOG_INFO_ID( "ModuleHotReloadManager.CascadePhasesMs", "Module reload phases: wait %# ms, prepare %# ms, suspend %# ms, commit %# ms", _cascadePhases.getPhaseMilliseconds( &ModuleReloadPhases::_wait ),
                        _cascadePhases.getPhaseMilliseconds( &ModuleReloadPhases::_prepare ), _cascadePhases.getPhaseMilliseconds( &ModuleReloadPhases::_suspend ), _cascadePhases.getPhaseMilliseconds( &ModuleReloadPhases::_commit ) );
    }

    expected<void> ModuleHotReloadManager::runCascade( const vector<string>& listSubgraphName )
    {
        vector<string> listOrder;
        if ( ModuleDependencyOrder::sortByDependency( makeDependsOnMap(), listSubgraphName, listOrder ) == false )
        {
            markGraphBroken( "dependency cycle" );
            return unexpected( Error{ Error::Type::Cycle, "the module dependencies form a cycle - restart the process" } );
        }

        SW_LOG_TRACE_ID( "ModuleHotReloadManager.CascadeReloadCount", "Cascade reload count=%#", static_cast<uint32>( listOrder.size() ) );

        Stopwatch             phaseWatch;
        vector<PreparedEntry> listPrepared;
        expected<void>        prepared = prepareCascade( listOrder, listPrepared );
        _cascadePhases._prepare        = phaseWatch.getElapsed();
        if ( prepared.has_value() == false )
        {
            abortPrepared( listPrepared );
            return prepared;
        }

        // 배치 직전 콜백의 거절은 적용 전 실패다. 아무것도 언로드하지 않았으니 새 라이브러리만 버리고 옛 라이브러리로 계속 돈다.
        // 나중에 더한 것(바깥 층)부터 부르고 처음 거절에서 멈춘다. 콜백이 자기 구독을 놓아도 그 항목은 순회가 끝난 뒤 빠진다.
        phaseWatch.restart();
        const bool bCommitAccepted = _onBeforeCommitBatch.broadcastUntilReverse( []( bool bAccepted )
        { return bAccepted == false; }, listOrder ) == false;
        _cascadePhases._suspend    = phaseWatch.getElapsed();
        if ( bCommitAccepted == false )
        {
            SW_LOG_ERROR_ID( "ModuleHotReloadManager.CascadeReloadRefusedBefore", "Cascade reload refused before the first commit — keeping the previous modules" );
            abortPrepared( listPrepared );
            return unexpected( Error{ Error::Type::Conflict, "the host refused the swap before the first commit (see the log)" } );
        }

        _deferredUnloadQueue.beginBatch();
        phaseWatch.restart();
        const expected<void> committed = commitCascade( listPrepared );
        _cascadePhases._commit         = phaseWatch.getElapsed();
        return committed;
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
