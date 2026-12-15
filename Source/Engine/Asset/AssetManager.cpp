#include "pch.h"

#include "Engine/Asset/AssetManager.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Concurrency/DiskIOForbiddenScope.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/IClock.h"

#include "Engine/Asset/AssetPackIndex.h"
#include "Engine/Asset/AssetStreamingQueueSubsystem.h"
#include "Engine/Asset/Cache/AssetCacheBase.h"
#include "Engine/Asset/Cache/BuiltInAssetCacheRegistry.h"
#include "Engine/Base/CommandletRegistration.h"
#include "Engine/Base/EngineConstants.h"
#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Base/FrameTimeBudget.h"
#include "Engine/Config/ConfigSubsystem.h"
#include "Engine/Config/EngineConfig.h"
#include "Engine/Config/GameConfig.h"
#include "Engine/Content/AssetIndex.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Content/AssetScanCache.h"
#include "Engine/Content/IAssetKindSource.h"
#include "Engine/Content/Pack/PackManager.h"
#include "Engine/Content/Pack/PackPatchManifest.h"
#include "Engine/Serialization/Compose/AssetComposition.h"
#include "Engine/Serialization/Pack/ContentPackManifest.h"
#include "Engine/Serialization/Pack/PackManifestXML.h"
#include "Engine/Serialization/Reference/AssetDatabase.h"

#include "Foundation/Compression/CompressionCodecRegistrySubsystem.h"
#include "Foundation/File/AsyncFileIOSubsystem.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        /** @brief 내장 캐시 정렬 — 종류 이름 순(비우기 순서를 링크 순서와 떼어 고정한다). */
        bool isKindNameLess( const AssetCacheBase* pLeft, const AssetCacheBase* pRight )
        {
            return string_view{ pLeft->getAssetKindName() } < string_view{ pRight->getAssetKindName() };
        }

        /** @brief 캐시를 올릴 때 복사할 종류 이름입니다(`RegistrationList` 가 지금 복사한다 — 모듈이 내리지 않고 사라지면 나중에는 물어볼 수 없다). nullptr 이면 빈 글입니다. */
        string_view findKindName( const AssetCacheBase* pCache )
        {
            const utf8* const pKindName = pCache != nullptr ? pCache->getAssetKindName() : nullptr;
            return pKindName != nullptr ? string_view{ pKindName } : string_view{};
        }

        /** @brief 읽기가 싣는 설정 사본(데이터 상속 깊이 상한 — `AssetComposition::setInheritanceMaxDepth`)을 뜹니다. 게임 스레드(기동 · 다시 읽기 알림)만 부른다. */
        void publishLoadPolicy()
        {
            engine::getSubsystem<AssetComposition>().setInheritanceMaxDepth( engine::getSubsystem<EngineConfig>()._dataInheritanceMaxDepth );
        }
    } // namespace
} // namespace sw

namespace sw
{
    void AssetManager::addLoadTask( const TaskHandle& task )
    {
        const ScopedDeferredLog deferredLog;
        ScopedLock<mutex>       lock{ _loadStageMutex };
        engine::getSubsystem<TaskSubsystem>().addToStage( _loadStage, task, "AssetLoad" );
    }

    void AssetManager::launchLoadJob( string_view name, const TaskDelegate& job )
    {
        // 결정적 실행은 낸 자리에서 끝낸다. 프레임 경계 대기(`finishPendingAssetJobs`)는 늦은 도착만 막는다. 워커가 빠르면 같은 프레임 뒤 단계(도착 단계 · 넷 시뮬의 다음 월드)가
        // 먼저 보아 도착 프레임이 실행마다 갈린다. 언리얼 자동화의 FlushAsyncLoading 과 같은 자리이고, 군중 VAT 굽기(`AnimationCrowd`)도 같은 규칙이다.
        // shortcut: 한 프레임에 낸 로드를 나란히 읽지 않는다. 시나리오 벽시계가 문제 되면 도착을 프레임 경계에서만 드러내는 판으로 바꾼다.
        // 디스크 IO 를 금지한 스레드(렌더 스레드의 패킷 — 셰이더 요청)는 낸 자리에서 읽지 못한다. 태스크로 내도 아래 로드 단계에 올라 프레임 경계 대기가 기다린다.
        if ( FrameJobCompletion::current().shouldFinishThisFrame() && DiskIOForbiddenScope::isActive() == false )
        {
            job();
            return;
        }
        TaskHandle handle = engine::getSubsystem<TaskSubsystem>().emplaceTask( name, job );
        handle.setPriority( Priority::Low ); // 백그라운드 IO 큐에서 돌아 프레임 작업을 막지 않는다(AssetStreamingQueueSubsystem 와 같다)
        addLoadTask( handle );               // 제출 전에 — 결정적 실행의 프레임 경계 대기가 놓치지 않는다
        handle.submit();
    }

    void AssetManager::waitLoadTasks( const utf8* pOwner )
    {
        TaskStageHandle loadStage;
        {
            ScopedLock<mutex> lock{ _loadStageMutex };
            loadStage = _loadStage;
        }
        if ( loadStage.isValid() )
            engine::getSubsystem<TaskSubsystem>().waitStage( loadStage, pOwner );
    }

    void AssetManager::finishPendingAssetJobs()
    {
        constexpr string_view         kOwner      = "AssetManager::finishPendingAssetJobs";
        TaskSubsystem&                taskManager = engine::getSubsystem<TaskSubsystem>();
        AssetStreamingQueueSubsystem& streaming   = engine::getSubsystem<AssetStreamingQueueSubsystem>();
        AsyncFileIOSubsystem&         asyncIO     = engine::getSubsystem<AsyncFileIOSubsystem>();
        for ( ;; )
        {
            TaskStageHandle loadStage;
            {
                ScopedLock<mutex> lock{ _loadStageMutex };
                loadStage = _loadStage;
            }
            taskManager.waitStage( loadStage, kOwner );
            streaming.waitForOwnTasks( kOwner );
            asyncIO.waitIdle();
            const bool bTasksDone = taskManager.getStagePendingCount( loadStage ) == 0 && streaming.getOwnTaskPendingCount() == 0;
            if ( bTasksDone && asyncIO.getOutstandingCount() == 0 )
                return;
        }
    }

    AssetManager::AssetManager()
        : _listOwnedAssetCache{}
        , _pPackManager{ make_unique<PackManager>() }
        , _pPackChunks{}
        , _listBuiltInAssetCache{}
        , _registeredAssetCache{ "AssetManager.AssetCache", SW_DELEGATE_METHOD( RegistrationList<AssetCacheBase>::ReleaseFunction, &AssetManager::releaseAssetCache, this ) }
        , _listReloadEntry{}
        , _configReloadedSubscription{}
        , _diskDomainUnmountedSubscription{}
        , _listBaseIndexLayer{}
        , _bSourceIndexBaseReady{ SW_FALSE }
    {
        // 내장 캐시는 기능 폴더가 등록표에 올린 것이다 — Resource 는 그 타입을 모른다. 모두 여기서 만들어 소유한다(정적 창구는 `getAssetCache<T>()` 로 찾는다).
        // 등록 순서는 링크 순서라 종류 이름 순으로 늘어놓아 비우기 순서를 고정한다. 등록 · "내장인가" 판정이 모두 이 목록을 본다.
        for ( const BuiltInAssetCacheRegistration* pRegistration : BuiltInAssetCacheRegistry::getAll() )
        {
            _listOwnedAssetCache.push_back( pRegistration->_pCreate() );
            _listBuiltInAssetCache.push_back( _listOwnedAssetCache.back().get() );
            if ( pRegistration->_pReload != nullptr )
                _listReloadEntry.push_back( ReloadEntry{ _listBuiltInAssetCache.back(), pRegistration->_pReload } );
        }
        VectorUtil::sort( _listBuiltInAssetCache, isKindNameLess );
        for ( AssetCacheBase* pCache : _listBuiltInAssetCache )
        {
            (void)addAssetCache( pCache ); // 거절은 목록이 로그로 남겼다
        }
    }

    AssetManager::~AssetManager() = default;

    bool AssetManager::initialize()
    {
        // 루트는 경로 상태의 주인(코어 범위의 `ContentRootSubsystem`)이 이미 찾았다 — 여기서 다시 찾지 않고 찾았는지만 본다.
        if ( engine::getSubsystem<AssetPaths>().isInitialized() == false )
        {
            SW_LOG_ERROR_ID( "AssetManager.FailedInitializeAssetManagerContent", "Failed to initialize AssetManager - the content root was not found" );
            return false;
        }
        _diskDomainUnmountedSubscription =
            engine::getSubsystem<AssetPaths>().onDiskDomainUnmounted().add( SW_DELEGATE_METHOD( Delegate<void( string_view )>, &AssetManager::onDiskDomainUnmounted, this ) );
        return true;
    }

    bool AssetManager::mountContent( const vector<string>& listSearchPriority, ContentSource source )
    {
        // 우선순위 적용과 마운트를 여기서 붙여 둔다. 둘을 호출자에게 맡기면 순서를 뒤집거나
        // 사이에 다른 것을 끼워 넣을 수 있고, 실제로 그래서 팩이 게임 도메인 없이 실린 적이 있다.
        if ( listSearchPriority.empty() == false )
        {
            // 활성 게임 팩은 게임 프리셋이 정한다. 프리셋을 아직 읽지 않았으면 빈 글이고, 그때는 game/ 아래 팩만 순서에 든다.
            const GameConfig* const pGameConfig = engine::findSubsystem<GameConfig>();
            const string_view       activePack  = pGameConfig != nullptr && pGameConfig->_packRoot.isSet() ? string_view( pGameConfig->_packRoot.get() ) : string_view{};
            engine::getSubsystem<AssetPaths>().setSearchPriority( listSearchPriority, activePack );
        }

        // 소스를 읽는 실행(개발 · 쿠킹)은 팩을 올리지 않는다 — 팩은 쿠킹의 산출물이라 소스와 섞어 읽으면 어긋난 쿠킹본을 모르고 읽는다.
        _pPackManager->setContentSource( source );
        const bool bMounted = source == ContentSource::Cooked && mountStartupPacks();
        return bMounted;
    }

    bool AssetManager::mountStartupPacks()
    {
        if ( _pPackManager == nullptr )
            return false;

        // 서명을 요구하는 채널(`Signed`)은 마운트 전에 신뢰 설정을 건다. 키나 제공자가 없으면 기동을 멈춘다(서명 없이 패치 · 청크 목록을 올리지 않는다). 스토어 채널은 서명을 보지 않는다.
        const EngineConfig*      pEngineConfig = engine::findSubsystem<EngineConfig>();
        optional<PackPatchTrust> trust;
        if ( pEngineConfig != nullptr && pEngineConfig->_patchSignaturePolicy == PatchSignaturePolicy::Signed )
        {
            trust = PackPatchTrust::resolve( pEngineConfig->_patchTrustPublicKeyXHex, pEngineConfig->_patchTrustPublicKeyYHex );
            if ( trust.has_value() == false )
                return false;
            if ( _pPackManager->setPatchTrust( *trust ) == false )
                return false;
        }

        // 팩 폴더는 한 곳이다(`ProcessRoots::_packs` - 실행 파일 기준). 예전에는 실행 파일 · 작업 폴더 · 프로젝트 · "Bin/Packs" 를 차례로 찾았다(띄운 자리에 따라 다른 팩).
        // 서명 채널은 청크 목록의 서명도 본다. 목록이 어느 팩을 미룰지 정하므로 패치 목록과 같은 키로 묶는다.
        PackFolderScan packFolder;
        if ( PackManifestXML::readFolder( ProcessRoots::get()._packs, trust.has_value() ? &*trust : nullptr, packFolder ) == false )
            return false;
        // 엔진 팩과 활성 게임 팩이 빠지면 기동하지 않는다(게임의 나머지 팩은 마운트 뒤에 본다). 게임 프리셋을 읽기 전이면 활성 게임 팩은 아직 모른다(`mountContent` 와 같은 규칙).
        packFolder._listRequiredDomain.push_back( constant::path::kEnginePack );
        const GameConfig* const pGameConfig = engine::findSubsystem<GameConfig>();
        if ( pGameConfig != nullptr && pGameConfig->_packRoot.isSet() )
            packFolder._listRequiredDomain.push_back( pGameConfig->_packRoot.get() );
        if ( _pPackManager->mountPackFolder( packFolder ).has_value() == false )
            return false;
        // 게임이 싣는 팩(게임 팩 + 의존 팩)도 모두 붙어야 한다. 목록은 팩 안 매니페스트라 마운트 뒤에야 안다 — 붙은 팩에서 읽어 지으면 빠진 팩은 매니페스트를 읽지 못해
        // 목록 짓기가 진다(자동화 전용 의존만 배포본에 없어도 된다). 언리얼도 필수 pak 이 빠지면 기동하지 않는다.
        if ( pGameConfig != nullptr && pGameConfig->_packRoot.isSet() )
        {
            const expected<ContentPackList> packs = ContentPackList::loadWith( pGameConfig->_packRoot.get(), [this]( string_view packRoot ) -> expected<ContentPackManifest>
            {
                const string manifestID = ContentPackManifest::makeAssetID( packRoot );
                string       text;
                if ( _pPackManager->readTextFile( manifestID, text ) == false )
                    return unexpected( Error{ ErrorKind::NotFound, "the pack is not mounted (its manifest is unreadable)", manifestID } );
                return ContentPackManifest::parseText( text, manifestID );
            } );
            if ( packs.has_value() == false )
            {
                SW_LOG_ERROR_ID( "AssetManager.GamePackListNotMounted", "Cooked content: the packs of game '%#' are not all mounted - %#", pGameConfig->_packRoot.c_str(), packs.error() );
                return false;
            }
        }
        _pPackChunks = make_unique<PackChunkLoader>( *_pPackManager, IPackChunkSource::createPlatformSource(), SystemMonotonicClock::get() );
        return true;
    }

    AsyncLoadState AssetManager::prepareSceneChunks( string_view sceneID )
    {
        if ( _pPackChunks == nullptr )
            return AsyncLoadState::Ready; // 팩을 올리지 않은 실행(소스 · 쿠킹) — 미룬 청크가 없다
        vector<string>       listToMount;
        const AsyncLoadState state = _pPackChunks->prepareScene( sceneID, listToMount );
        if ( listToMount.empty() == false )
        {
            // 마운트는 팩 색인을 읽는다 — 게임 스레드가 파일을 읽지 않게 로드 태스크로 낸다. 스트리머는 매니저와 함께 살고 종료가 로드 태스크를 기다린 뒤 내린다.
            PackChunkLoader* const pChunks = _pPackChunks.get();
            launchLoadJob( "PackChunkMount", SW_DELEGATE_LAMBDA( TaskDelegate, [pChunks, listToMount]()
            { pChunks->mountPacks( listToMount ); } ) );
        }
        return state;
    }

    void AssetManager::shutdown()
    {
        _configReloadedSubscription.reset();
        _diskDomainUnmountedSubscription.reset();
        waitLoadTasks( "AssetManager::shutdown" ); // 로드 태스크가 캐시 · 청크 로더를 날 포인터로 쥐고 팩을 읽는다 — 내리기 전에 끝낸다
        _pPackChunks.reset();
        if ( _pPackManager != nullptr )
            _pPackManager->unmountAll();

        clearAssetCaches();
        // 비운 뒤에 말한다. 여기까지 왔다는 것은 죽은 포인터를 아직 밟지 않았다는 뜻이고,
        // 다음 실행에서 같은 일이 반복되지 않게 이름을 남겨야 한다.
        warnAboutRemainingModuleCaches();
    }

    void AssetManager::garbageCollectUnusedAssets()
    {
        engine::getSubsystem<AssetStreamingQueueSubsystem>().clearCompletionRecord();
        // 캐시 자체는 참조가 0 이 되는 자리에서 스스로 지운다(`MaterialCache::release`).
        // 여기서는 아직 할 일이 없다. 있게 되면 레지스트리를 훑는다.
    }

    uint32 AssetManager::reloadComposedDependents() const
    {
        vector<string> listAssetID;
        engine::getSubsystem<AssetComposition>().takePendingReload( listAssetID );
        if ( listAssetID.empty() )
            return 0;
        const vector<AssetCacheBase*> listCache     = getAllAssetCache();
        uint32                        reloadedCount = 0;
        for ( const string& assetID : listAssetID )
        {
            for ( AssetCacheBase* pCache : listCache )
            {
                if ( pCache->reloadComposed( assetID ) )
                    ++reloadedCount;
            }
        }
        if ( reloadedCount > 0 )
            SW_LOG_INFO_ID( "Asset.ReloadedComposed", "Reloaded %# held asset(s) whose asset tags or layers changed", reloadedCount );
        return reloadedCount;
    }

    size_t AssetManager::collectRetiredAssetVersions()
    {
        size_t releasedCount = 0;
        for ( AssetCacheBase* pCache : _registeredAssetCache.getItems() ) // 프레임마다 돈다 — 목록을 복사하지 않는다
        {
            releasedCount += pCache->collectRetiredVersions();
        }
        return releasedCount;
    }

    size_t AssetManager::resetGameInstanceValues()
    {
        size_t restoredCount = 0;
        for ( AssetCacheBase* pCache : _registeredAssetCache.getItems() )
        {
            restoredCount += pCache->resetGameInstanceValues();
        }
        if ( restoredCount > 0 )
            SW_LOG_INFO_ID( "Asset.GameInstanceValuesRestored", "Restored %# runtime-edited asset value(s) to their file values at the end of the game instance", restoredCount );
        return restoredCount;
    }

    uint32 AssetManager::reloadChangedPaths( const vector<string>& listAssetID, vector<string>& outListStale ) const
    {
        const vector<AssetCacheBase*> listCache     = getAllAssetCache();
        uint32                        reloadedCount = 0;
        for ( const string& assetID : listAssetID )
        {
            for ( AssetCacheBase* pCache : listCache )
            {
                if ( pCache->isCached( assetID ) == false )
                    continue;
                if ( pCache->reloadComposed( assetID ) )
                    ++reloadedCount;
                else
                    outListStale.push_back( assetID );
            }
        }
        return reloadedCount;
    }

    Subscription AssetManager::registerAssetCache( AssetCacheBase* pCache, AssetCacheReloadFunction pReload )
    {
        // nullptr · 같은 종류 이름은 목록이 거절하고 로그로 남긴다(빈 구독).
        Subscription subscription = _registeredAssetCache.addSubscribed( pCache, "Asset cache kind", findKindName( pCache ) );
        if ( subscription.isActive() && pReload != nullptr )
            _listReloadEntry.push_back( ReloadEntry{ pCache, pReload } );
        return subscription;
    }

    AssetCacheReloadFunction AssetManager::findReloadFunction( const AssetCacheBase* pCache ) const
    {
        for ( const ReloadEntry& entry : _listReloadEntry )
        {
            if ( entry._pCache == pCache )
                return entry._pReload;
        }
        return nullptr;
    }

    bool AssetManager::addAssetCache( AssetCacheBase* pCache )
    {
        if ( pCache == nullptr )
            return false;
        return _registeredAssetCache.addLogged( pCache, "Asset cache kind", findKindName( pCache ) ) == RegistrationResult::Added;
    }

    bool AssetManager::isBuiltInAssetCache( const AssetCacheBase* pCache ) const
    {
        for ( const AssetCacheBase* pBuiltIn : _listBuiltInAssetCache )
        {
            if ( pBuiltIn == pCache )
                return pCache != nullptr;
        }
        return false;
    }

    void AssetManager::releaseAssetCache( AssetCacheBase* pCache )
    {
        (void)_registeredAssetCache.remove( pCache ); // 구독 하나가 등록 하나라 늘 있다(주소로만 찾는다 — 역참조하지 않는다)
        _listReloadEntry.erase( std::remove_if( _listReloadEntry.begin(), _listReloadEntry.end(), [pCache]( const ReloadEntry& entry )
        { return entry._pCache == pCache; } ),
                                _listReloadEntry.end() );
    }

    vector<AssetCacheBase*> AssetManager::getAllAssetCache() const
    {
        return _registeredAssetCache.getItems();
    }

    AssetCacheBase* AssetManager::findAssetCache( string_view assetKindName ) const
    {
        // 이름은 등록 시점 사본으로 맞춘다. 죽은 모듈의 가상 함수를 부르지 않는다.
        return _registeredAssetCache.findByName( assetKindName );
    }

    AssetPin AssetManager::pinAsset( string_view relativePath )
    {
        // 종류는 접미사로 갈리므로 한 캐시만 답한다 — 첫 답을 받는다.
        for ( AssetCacheBase* pCache : _registeredAssetCache.getItems() )
        {
            AssetPin pin = pCache->pinAsset( relativePath );
            if ( pin._token != nullptr )
                return pin;
        }
        return {};
    }

    void AssetManager::clearAssetCaches()
    {
        for ( AssetCacheBase* pCache : _registeredAssetCache.getItems() )
        {
            pCache->clear();
        }
    }

    void AssetManager::warnAboutRemainingModuleCaches() const
    {
        for ( uint32 index = 0; index < _registeredAssetCache.getCount(); ++index )
        {
            if ( isBuiltInAssetCache( _registeredAssetCache.getAt( index ) ) )
                continue;

            // 이름은 사본이라 안전하다. 포인터는 이미 죽었을 수도 있어 역참조하지 않는다.
            SW_LOG_WARNING_ID( "AssetManager.AssetCacheStillRegistered", "Asset cache '%#' is still registered - the registering side (module) must call "
                                                                         "release its registerAssetCache subscription before it goes down. Otherwise the next clear jumps into dead code.",
                               _registeredAssetCache.getNameAt( index ).c_str() );
        }
    }

    AssetCacheBase& AssetManager::getBuiltInAssetCache( string_view assetKindName ) const
    {
        AssetCacheBase* pCache = _registeredAssetCache.findByName( assetKindName );
        if ( pCache == nullptr || isBuiltInAssetCache( pCache ) == false )
            SW_LOG_ERROR_ID( "AssetManager.BuiltAssetCacheNot", "Built-in asset cache '%#' is not registered - its .cpp needs SW_BUILT_IN_ASSET_CACHE", assetKindName );
        if ( pCache == nullptr )
            ::sw::internal::reportContractViolation( SW_FUNCTION_SIGNATURE ); // 위 오류가 어느 종류인지 남겼다 — Release 에서도 멈춘다
        return *pCache;
    }

    PackManager& AssetManager::getPackManager()
    {
        return *_pPackManager;
    }

    const PackManager& AssetManager::getPackManager() const
    {
        return *_pPackManager;
    }

} // namespace sw

namespace sw
{
    SubsystemInitResult AssetManager::initializeSubsystem()
    {
        if ( initialize() == false )
            return SubsystemInitResult::Failed;
        // 소스를 읽는 작업(쿠킹 · 임포트 · 대조 · 베이크, 등록 줄의 `CommandletContent::Source`)과 에디터는 늘 소스를 읽는다. 팩은 쿠킹의 산출물이라 자기 팩을 읽으면 순환이다.
        // 개발 구성도 `-cooked-content` 면 배포와 같은 길(쿠킹한 팩만)을 읽는다 — 배포 읽기 경로를 배포 빌드 없이 돌려 본다.
        ContentSource source = kBuildContentSource;
        if ( engine::isEveryEngineSubsystemBound() )
        {
            const CommandLine& commandLine = engine::getSubsystem<CommandLine>();
            const auto         isGiven     = [&commandLine]( CommandLineArgument argument )
            {
                bool bGiven = false;
                return commandLine.getArgument( argument, bGiven ) && bGiven;
            };
            // 에디터는 작업 줄이 아니다 — 원본 `raw/…` 를 임포트하고 `Content/` 에 쓰므로 같은 규칙을 여기서 함께 본다.
            const bool bReadsSource = CommandletRegistration::findRequiredContent( commandLine ) == CommandletContent::Source || isGiven( CommandLineArgument::ENABLE_EDITOR );
            const bool bCookedGiven = isGiven( CommandLineArgument::COOKED_CONTENT );
            if ( bReadsSource && bCookedGiven )
            {
                // 쿠킹본 정책에서는 원본 뿌리(`raw/…`)를 읽지 못하고 템플릿 · 입력을 팩의 사본에서 읽는다. 한쪽을 조용히 고르지 않고 멈춘다.
                SW_LOG_ERROR_ID( "AssetManager.CookedContentWithSourceTask", "-cooked-content 은 소스를 읽는 작업(쿠킹 · 임포트 · 대조 · 글 수집 · 베이크)이나 에디터와 함께 줄 수 없다 - 둘 중 하나만 준다" );
                return SubsystemInitResult::Failed;
            }
            if ( bReadsSource )
                source = ContentSource::Source;
            else if ( bCookedGiven )
                source = ContentSource::Cooked;
        }
        // 쿠킹한 콘텐츠는 팩만 읽는다(낱개 파일을 읽지 않는다) — 마운트가 지면(패치 서명 · 사슬 분기 · 신뢰 키) 팩 0 개로 이어 가면 그 뒤 읽기가 모두 "없음" 이 된다.
        // 기동 실패로 멈춘다(감사 A-4, 언리얼의 필수 pak 마운트 · 서명 실패 치명 오류). 소스 콘텐츠는 느슨한 트리만 있어도 기동한다.
        // 읽기가 싣는 설정 사본은 여기(기동 스레드)와 다시 읽기 알림(게임 스레드)에서만 뜬다 — 로드 워커는 `EngineConfig` 를 직접 읽지 않는다.
        ConfigSubsystem* const pConfigManager = engine::findSubsystem<ConfigSubsystem>();
        if ( pConfigManager == nullptr )
        {
            SW_LOG_ERROR_ID( "AssetManager.NoConfigManager", "AssetManager needs the Config subsystem - the load policy copy is taken from it" );
            return SubsystemInitResult::Failed;
        }
        publishLoadPolicy();
        _configReloadedSubscription = pConfigManager->onConfigReloaded().add( SW_DELEGATE_METHOD( Delegate<void( const hashed_string& )>, &AssetManager::onConfigReloaded, this ) );
        const bool bMounted         = mountContent( engine::getSubsystem<EngineConfig>()._listAssetSearchPriority, source );
        if ( source == ContentSource::Cooked && bMounted == false )
        {
            SW_LOG_ERROR_ID( "AssetManager.CookedMountFailed", "Cooked content: the startup packs could not be mounted - a cooked build reads only packs, so it cannot start" );
            return SubsystemInitResult::Failed;
        }
        // GUID 참조는 이 색인으로 풀린다 — 게임 데이터를 읽기 전에 선다. 못 지으면 참조가 모두 풀리지 않으므로 기동을 멈춘다.
        if ( installAssetIndex( source ) == false )
            return SubsystemInitResult::Failed;
        return SubsystemInitResult::Succeeded;
    }

    void AssetManager::onConfigReloaded( const hashed_string& configTypeName )
    {
        if ( configTypeName == EngineConfig::StaticType()->_fullyQualifiedName )
            publishLoadPolicy();
    }

    void AssetManager::onDiskDomainUnmounted( string_view domain )
    {
        // 읽는 중인 로드는 기다리지 않는다. 강한 표는 칸을 떼며 세대를 올려 그 결과를 넣지 않는다(`AssetLoadTable::eraseIf`).
        size_t evictedCount = 0;
        for ( AssetCacheBase* pCache : _registeredAssetCache.getItems() )
        {
            evictedCount += pCache->evictDomain( domain );
        }
        if ( evictedCount > 0 )
            SW_LOG_TRACE_ID( "Asset.EvictedDomain", "Evicted %# cached asset(s) under unmounted domain '%#'", evictedCount, domain );
    }

    bool AssetManager::rebuildAssetIndex()
    {
        return installAssetIndex( _pPackManager->getContentSource() );
    }

    bool AssetManager::buildBaseIndexLayers( const ContentSource source, const vector<string>& listDomain, vector<AssetIndexLayer>& outListLayer ) const
    {
        outListLayer.clear();
        if ( source == ContentSource::Cooked )
        {
            for ( const string& domain : listDomain )
            {
                const string indexID = AssetPaths::makeAssetID( domain, AssetPackIndex::kFileName );
                string       text;
                if ( _pPackManager->readTextFile( indexID, text ) == false )
                {
                    SW_LOG_ERROR_ID( "AssetManager.PackIndexMissing", "Cooked content: the pack of domain '%#' has no readable %# - recook it", domain, AssetPackIndex::kFileName );
                    return false;
                }
                const expected<AssetPackIndex> index = AssetPackIndex::parseText( text, indexID );
                if ( index.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "AssetManager.PackIndexInvalid", "Cooked content: %# - %#", indexID, index.error() );
                    return false;
                }
                AssetIndexLayer layer{ indexID, {} };
                layer._listRedirect = index->_listRedirect;
                layer._listEntry.reserve( index->_listEntry.size() );
                for ( const AssetPackIndexEntry& entry : index->_listEntry )
                {
                    layer._listEntry.push_back( AssetIndexEntry{ entry._guid, AssetPaths::makePackedAssetID( domain, entry._path ) } );
                }
                outListLayer.push_back( std::move( layer ) );
            }
        }
        else
        {
            // 기동 때 한 번 훑는다 — 에디터가 만들고 옮기고 임포트한 에셋은 그 자리에서 줄을 고친다(`AssetIndex::record` · `move`, 파일 감시 `AssetHotReloadSubsystem::recordIdentity`).
            const ProcessRoots& roots = ProcessRoots::get();
            AssetIdentityRules  rules;
            if ( rules.load( roots._project ) == false )
                return false;
            // 기동마다 모든 머리 글 · `.meta` 를 열지 않는다 — 크기 · 시각이 그대로인 파일은 지난 훑기의 줄을 쓴다(언리얼 `CachedAssetRegistry.bin`).
            AssetScanCache       cache{ AssetDatabase::kScanPayloadVersion };
            const AbsolutePath   cachePath = AssetScanCache::makeLocalPath( "AssetIdentityScan.bin" );
            const expected<void> loaded    = cache.load( cachePath );
            if ( loaded.has_value() == false )
                SW_LOG_INFO_ID( "AssetManager.IdentityScanCacheDropped", "%# - scanning every source asset", loaded.error() );
            vector<AssetIdentityIssue> listIssue;
            const AssetDatabase        database = AssetDatabase::scan( roots._content, rules, listIssue, &cache );
            const expected<void>       saved    = cache.save( cachePath );
            if ( saved.has_value() == false )
                SW_LOG_INFO_ID( "AssetManager.IdentityScanCacheNotSaved", "%# - the next run scans again", saved.error() );
            if ( listIssue.empty() == false )
            {
                SW_LOG_WARNING_ID( "AssetManager.SourceIndexIssues", "Source content: %# asset identity issues (first: %#) - their GUID references will not resolve; run py -3 -m Scripts asset-ids --fix",
                                   listIssue.size(), listIssue.front().toString() );
            }
            outListLayer.push_back( database.makeIndexLayer( roots._content.str() ) );
        }
        return true;
    }

    bool AssetManager::installAssetIndex( const ContentSource source )
    {
        // 소스 바닥 층(콘텐츠 전체 스캔)은 한 번 지어 다시 쓴다 — 모드 적용 · 해제마다 훑지 않는다. 쿠킹 바닥 층(도메인 색인 몇 개)은 패치 팩이 도메인 색인 파일을
        // 덮을 수 있어 매번 다시 읽는다(싸다).
        const bool bReuseSourceBase = source == ContentSource::Source && _bSourceIndexBaseReady == SW_TRUE;
        if ( bReuseSourceBase == false )
        {
            vector<AssetIndexLayer> listBase;
            if ( buildBaseIndexLayers( source, _pPackManager->getMountedDomainsByPriority(), listBase ) == false )
                return false;
            _listBaseIndexLayer    = std::move( listBase );
            _bSourceIndexBaseReady = source == ContentSource::Source ? SW_TRUE : SW_FALSE;
        }
        vector<AssetIndexLayer> listLayer = _listBaseIndexLayer;
        // 패치 · 모드 팩이 실은 자기 색인(줄은 전체 에셋 id) — 도메인 층 뒤에 쌓아 그 팩의 새 에셋과 옮긴 줄이 이긴다. 색인을 싣지 않은 패치 팩(바뀐 파일만)은 건너뛴다.
        vector<string> listPatchText;
        vector<string> listPatchSource;
        if ( _pPackManager->collectPatchPackTexts( AssetPackIndex::kFileName, listPatchText, listPatchSource ) == false )
        {
            SW_LOG_ERROR_ID( "AssetManager.PatchIndexUnreadable", "A patch or mod pack has an unreadable %#", AssetPackIndex::kFileName );
            return false;
        }
        for ( size_t patchIndex = 0; patchIndex < listPatchText.size(); ++patchIndex )
        {
            const expected<AssetPackIndex> index = AssetPackIndex::parseText( listPatchText[patchIndex], listPatchSource[patchIndex] );
            if ( index.has_value() == false )
            {
                SW_LOG_ERROR_ID( "AssetManager.PatchIndexInvalid", "%# of '%#' - %#", AssetPackIndex::kFileName, listPatchSource[patchIndex], index.error() );
                return false;
            }
            AssetIndexLayer layer{ listPatchSource[patchIndex], {}, index->_listRedirect };
            for ( const AssetPackIndexEntry& entry : index->_listEntry )
            {
                layer._listEntry.push_back( AssetIndexEntry{ entry._guid, entry._path } );
            }
            listLayer.push_back( std::move( layer ) );
        }
        expected<AssetIndex> registry = AssetIndex::merge( listLayer );
        if ( registry.has_value() == false )
        {
            SW_LOG_ERROR_ID( "AssetManager.AssetIndexMerge", "Asset index could not be merged - %#", registry.error() );
            return false;
        }
        SW_LOG_INFO_ID( "AssetManager.AssetIndexInstalled", "Asset index: %# assets from %# layers", registry->getCount(), listLayer.size() );
        (void)AssetIndex::install( std::move( *registry ) );
        // 붙인 팩이 바뀌었다 — 팩 매니페스트 종류 표를 다음 판정에 다시 짓게 한다(기동 첫 색인은 칸이 아직 서지 않았을 수 있다).
        if ( IAssetKindSource* const pKinds = engine::findSubsystem<IAssetKindSource>() )
            pKinds->invalidate();
        return true;
    }

    span<const utf8* const> AssetManager::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { CompressionCodecRegistrySubsystem::kSubsystemName, ConfigSubsystem::kSubsystemName };
        return kArrDependency;
    }
} // namespace sw

namespace sw
{
    SW_ENGINE_SUBSYSTEM_WITH_SLOT( AssetManager, GameVisible, Process, Startup, (), []( engine::EngineSubsystemFactoryScope& scope, engine::EngineSubsystemBuild& build )
    {
        (void)build;
        AssetManager& assetManager = scope.emplaceSubsystem<AssetManager>();
        (void)scope.exposeMember( assetManager, assetManager.getPackManager() ); // 새 범위 — 겹치지 않는다. 에셋 입구(`AssetIO`)가 서브시스템 칸으로 찾는다
    } );

    // 위 공장이 건 팩 매니저의 서브시스템 칸(아래 층 · 아무 스레드의 에셋 입구가 읽는다). 비어 있을 수 있다 — 엔진 없이 도는 도구 · 쿠커 · 테스트는 팩이 없고
    // 빌드 기본 정책을 읽는다(언리얼 `FPakPlatformFile` 이 플랫폼 파일 계층에 걸리는 자리).
    SW_ENGINE_SUBSYSTEM_SLOT( PackManager, HostOnly );

    /**
     * @class AssetGameInstanceSubsystem
     * @brief 게임 인스턴스가 끝나면 캐시에 든 에셋의 런타임 값(머티리얼 파라미터 컬렉션)을 파일 값으로 되돌리는 짝입니다(`AssetManager::resetGameInstanceValues`).
     * @details 캐시 객체는 다음 인스턴스도 그대로 받으므로 앞 인스턴스가 쓴 값이 새면 결과가 앞 실행에 매인다. 언리얼은 런타임 값을 월드마다 따로 든다(`UMaterialParameterCollectionInstance`).
     */
    class AssetGameInstanceSubsystem final : public Subsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 그리기 값
        static constexpr const utf8*              kSubsystemName   = "AssetGameInstance";

        explicit AssetGameInstanceSubsystem( AssetManager& assetManager )
            : _assetManager{ assetManager }
        {
        }

        const utf8*             getSubsystemName() const override { return kSubsystemName; }
        span<const utf8* const> getSubsystemDependencies() const override
        {
            static constexpr const utf8* kArrDependency[] = { AssetManager::kSubsystemName };
            return kArrDependency;
        }
        void resetGameInstanceState( GameInstanceBoundary boundary ) override
        {
            if ( boundary == GameInstanceBoundary::Ended )
                (void)_assetManager.resetGameInstanceValues();
        }
        // 되돌리기는 든 값을 모두 파일 값으로 맞추므로 경계 뒤에 남는 것이 없다.
        const utf8* findGameInstanceState() const override { return nullptr; }

    private:
        AssetManager& _assetManager;
    };

    SW_ENGINE_SUBSYSTEM( AssetGameInstanceSubsystem, GameInstance, Startup, ( AssetManager ), []( engine::EngineSubsystemFactoryScope& scope, engine::EngineSubsystemBuild& build )
    {
        (void)build;
        scope.emplaceSubsystem<AssetGameInstanceSubsystem>( scope.get<AssetManager>() );
    } );
} // namespace sw
