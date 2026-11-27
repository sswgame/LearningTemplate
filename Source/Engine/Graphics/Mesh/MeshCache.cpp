#include "pch.h"

#include "Engine/Graphics/Mesh/MeshCache.h"

#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Diagnostics/CacheStats.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"

#include "Engine/Asset/AssetLoadProfilerSubsystem.h"
#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/Cache/BuiltInAssetCacheRegistry.h"
#include "Engine/Asset/Cache/WeakInternTable.h"
#include "Engine/Content/AssetRegistry.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Graphics/Mesh/IMeshDerivedCache.h"
#include "Engine/Graphics/Mesh/Mesh.h"
#include "Engine/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Graphics/Mesh/PrimitiveMeshBuilder.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Serialization/Serializer/ReloadResult.h"

namespace sw
{
    /**
     * @struct MeshCache::State
     * @brief 메시 캐시의 상태 전부입니다 — 공유 테이블(경로 → 약한 참조), 읽는 중인 로드, 경고한 경로.
     * @details 캐시(에셋 매니저가 소유한 내장 캐시)가 든다. 정적 창구(`request` · `acquire` · `reloadShared`)와 로드 작업은 엔진의 에셋 매니저에서 찾은 캐시의 것을 쓴다.
     *          예전에는 소유자 없는 엔진 수명 값(`ScopeOwned`)이었다.
     */
    struct MeshCache::State
    {
        /** @brief 읽는 중인 로드입니다. 같은 경로를 동시에 요청하면 같은 로드 작업을 받습니다(이중 읽기 없음). 로드 단계가 끝나면 지웁니다. */
        struct InFlightTable
        {
            mutex                                              _mutex;
            unordered_map<string, weak_ptr<MeshLoadOperation>> _mapKeyToOperation;
        };

        WeakInternTable<string, Mesh> _sharedTable{};
        InFlightTable                 _inFlight{};
        OnceKeySet                    _warned{};                ///< 읽지 못해 경고한 경로(캐시를 비우면 잊는다)
        atomic<IRHIDevice*>           _pBoundDevice{ nullptr }; ///< 엔진이 붙인 디바이스(`bindDevice`) — 다시 읽기 전 대기
    };

    namespace
    {
        struct MeshCacheInternal
        {
            using InFlightTable = MeshCache::State::InFlightTable;

            /** @brief 엔진의 메시 캐시 상태입니다. 엔진 서비스가 없으면(캐시를 쓸 엔진이 없다) 멈춘다. */
            static MeshCache::State& getState() { return engine::getSubsystem<AssetManager>().getAssetCache<MeshCache>().getState(); }

            /** @brief 메시 캐시의 계측 칸입니다(`CacheStats`). 엔진을 다시 세워 캐시가 새로 서도 칸은 프로세스 끝까지 살아 이어 센다. */
            static const CacheStatsHandle& getStats()
            {
                static const CacheStatsHandle s_stats = CacheStats::getOrCreate( MeshCache::kAssetKindName );
                return s_stats;
            }

            /** @brief 테이블의 키입니다 — 소문자로 접은 지금 경로라 핫 리로드가 넘긴 철자 · GUID 참조 글도 같은 항목에 닿습니다(`AssetRegistry::toCacheKey`). */
            static string makeKey( string_view path ) { return AssetRegistry::toCacheKey( path ); }

            /** @brief 그 경로를 지금 보관 중인 메시입니다. 없으면 nullptr 입니다. */
            static shared_ptr<Mesh> findLive( string_view path ) { return getState()._sharedTable.findLive( makeKey( path ) ); }

            /** @brief 읽지 못한 경로를 처음 한 번만 경고합니다. */
            static void warnLoadFailureOnce( string_view path )
            {
                if ( getState()._warned.tryClaim( HashUtil::computeStringHash64( makeKey( path ), false ) ) )
                    SW_LOG_WARNING_ID( "MeshCache.MeshAssetCouldNot", "Mesh asset '%#' could not be loaded - nothing is drawn for it", path );
            }

            /** @brief 캐시 키(획득 · 리로드가 넘긴 경로)를 로더에 넘길 에셋 id 로 바꾸는 한 곳입니다. 메시 캐시의 키는 에셋 id 만 담는다. */
            [[nodiscard]] static AssetID toAssetID( string_view path ) { return AssetID{ path }; }
        };
    } // namespace
} // namespace sw

namespace sw
{
    MeshLoadOperation::MeshLoadOperation( string_view path, MeshCPUAccess cpuAccess )
        : AssetLoadOperation{ MeshCache::kAssetKindName, path, MemoryTag::Mesh }
        , _pMesh{}
        , _cpuAccess{ cpuAccess }
    {
    }

    bool MeshLoadOperation::createFromData( const string& key, MeshAssetData&& data, AssetLoadScope& loadScope )
    {
        loadScope.setBytes( data._listVertex.size() * sizeof( MeshVertex ) + data._listIndex.size() * sizeof( uint32 ) + data._listSkinVertex.size() * sizeof( MeshSkinVertex ) );
        shared_ptr<Mesh> loaded = Mesh::createForAsset( MeshCacheInternal::toAssetID( getPath() ), _cpuAccess.load( std::memory_order_acquire ) );
        // 읽기가 인덱스 범위를 이미 봤다 — 실패는 깨진 파일 하나뿐이고 아래 판정이 함께 진다. 스킨 · 모프가 있으면 메시가 저절로 `Keep` 이 된다.
        const bool bGeometry = loaded->setGeometryWithTangents( std::move( data._listVertex ), std::move( data._listIndex ) );
        if ( data._skinBinding.getBoneCount() > 0 )
            loaded->setSkin( std::move( data._listSkinVertex ), std::move( data._skinBinding ) );
        if ( data._listMorphTarget.empty() == false )
            loaded->setMorphTargets( std::move( data._listMorphTarget ) );
        // 구간 · LOD 가 정점과 맞지 않으면 파일이 깨진 것이다 — 구간 · LOD 없는 메시로 두지 않고 읽기 실패로 알린다.
        if ( bGeometry == false || loaded->setSections( std::move( data._listSection ) ) == false || loaded->setLODs( std::move( data._listLOD ) ) == false )
            return false;
        loaded->setImpostor( data._impostor );
        loadScope.setSucceeded();
        _pMesh = MeshCacheInternal::getState()._sharedTable.insertOrGetLive( key, std::move( loaded ) );
        return true;
    }

    expected<void> MeshLoadOperation::runLoad()
    {
        const string_view path = getPath();
        const string      key  = MeshCacheInternal::makeKey( path );

        // 이미 누가 쥔 메시면(CPU 정점을 놓은 메시에 온 `Keep` 요청, 다른 길이 먼저 넣음) 새로 만들지 않는다 — 놓은 정점은 아래에서 되돌린다.
        _pMesh       = MeshCacheInternal::getState()._sharedTable.findLive( key );
        bool bLoaded = _pMesh != nullptr;
        if ( bLoaded == false )
        {
            // 읽기는 잠금 밖에서 한다(파일 IO).
            MeshAssetData  data{};
            AssetLoadScope loadScope( "Mesh", path );
            bLoaded = MeshAssetFormat::loadFromAsset( MeshCacheInternal::toAssetID( path ), data );
            if ( bLoaded )
                bLoaded = createFromData( key, std::move( data ), loadScope );
        }

        // 결과가 캐시에 든 뒤에 진행 중 표에서 뺀다 — 그 사이에 온 요청은 진행 중 로드 작업이나 캐시 둘 중 하나를 반드시 본다.
        {
            MeshCacheInternal::InFlightTable& inFlight = MeshCacheInternal::getState()._inFlight;
            ScopedLock<mutex>                 lock{ inFlight._mutex };
            inFlight._mapKeyToOperation.erase( key );
        }
        if ( bLoaded == false )
        {
            MeshCacheInternal::warnLoadFailureOnce( path );
            return unexpected( Error{ ErrorKind::InvalidArgument, "the mesh asset could not be read", path } );
        }
        // 표에서 뺀 뒤의 값이 이 로드가 받은 모든 요청의 합이다(요청은 잠금 안에서 올린다). 놓은 정점은 여기서 파일을 다시 읽어 되돌린다.
        if ( _cpuAccess.load( std::memory_order_acquire ) == MeshCPUAccess::Keep && _pMesh->retainCPUVertices() == false )
        {
            _pMesh.reset();
            return unexpected( Error{ ErrorKind::InvalidArgument, "the mesh CPU vertices could not be read again", path } );
        }
        return {};
    }
} // namespace sw

namespace sw
{
    MeshCache::MeshCache()
        : AssetCacheBase{ CacheTracking::counted( kAssetKindName ) }
        , _pState{ make_unique<State>() }
    {
    }

    MeshCache::~MeshCache() = default;

    MeshHandle MeshCache::request( string_view path, MeshCPUAccess cpuAccess )
    {
        return requestWith( path, cpuAccess, AssetLoadStart::Async );
    }

    MeshHandle MeshCache::requestWith( string_view path, MeshCPUAccess cpuAccess, AssetLoadStart start )
    {
        if ( path.empty() )
        {
            shared_ptr<MeshLoadOperation> pFailed = sw::make_shared<MeshLoadOperation>( path, cpuAccess );
            pFailed->markFailedWithoutLoad( "the mesh path is empty" );
            return MeshHandle{ std::move( pFailed ) };
        }

        const string                      key      = MeshCacheInternal::makeKey( path );
        auto&                             state    = MeshCacheInternal::getState();
        MeshCacheInternal::InFlightTable& inFlight = state._inFlight;
        const CacheStatsHandle&           stats    = MeshCacheInternal::getStats(); // 처음 부르면 로그를 쓸 수 있다 — 잠그기 전에 받는다
        shared_ptr<MeshLoadOperation>     pOperation;
        {
            ScopedLock<mutex> lock{ inFlight._mutex };
            const auto        it = inFlight._mapKeyToOperation.find( key );
            if ( it != inFlight._mapKeyToOperation.end() )
                pOperation = it->second.lock();
            if ( pOperation != nullptr )
            {
                if ( cpuAccess == MeshCPUAccess::Keep )
                    pOperation->_cpuAccess.store( MeshCPUAccess::Keep, std::memory_order_release ); // 로드가 표에서 뺄 때 이 값을 본다
                stats.recordHit();
                return MeshHandle{ std::move( pOperation ) };
            }

            // 진행 중 표를 잡은 채 캐시를 본다 — 로드는 캐시에 넣은 뒤 표에서 빼므로, 여기서 둘 다 없으면 정말 아무도 읽지 않았다.
            // 이미 CPU 정점을 놓은 메시에 `Keep` 요청이 오면 파일을 다시 읽는 로드로 간다(디스크를 여기서 기다리지 않는다).
            pOperation            = sw::make_shared<MeshLoadOperation>( path, cpuAccess );
            shared_ptr<Mesh> live = state._sharedTable.findLive( key );
            if ( live != nullptr && ( cpuAccess == MeshCPUAccess::ReleaseAfterUpload || live->tryRetainCPUVertices() ) )
            {
                pOperation->_pMesh = std::move( live );
                pOperation->markReadyWithoutLoad();
                stats.recordHit();
                return MeshHandle{ std::move( pOperation ) };
            }
            inFlight._mapKeyToOperation[key] = pOperation;
            stats.recordMiss();
        }
        AssetLoadOperation::startLoad( pOperation, start );
        return MeshHandle{ std::move( pOperation ) };
    }

    shared_ptr<Mesh> MeshCache::acquire( string_view path, MeshCPUAccess cpuAccess )
    {
        // 기다림이 계약이다 — 호출자(쿠킹 · 도구의 내비 수집 `NavMeshArrival::Wait` · 사본의 원본 · 에디터 도구)는 메시를 그 자리에서 쓴다. 기다리지 않을 곳은 `request` 핸들을 든다.
        return requestWith( path, cpuAccess, AssetLoadStart::OnCallingThread ).wait();
    }

    shared_ptr<Mesh> MeshCache::findLiveMesh( string_view path )
    {
        return MeshCacheInternal::findLive( path );
    }

    bool MeshCache::isCached( string_view relativePath ) const
    {
        return _pState->_sharedTable.findLive( MeshCacheInternal::makeKey( relativePath ) ) != nullptr;
    }

    size_t MeshCache::getCachedCount() const
    {
        return _pState->_sharedTable.countLive();
    }

    void MeshCache::collectMemoryEntries( vector<AssetMemoryEntry>& outListEntry ) const
    {
        _pState->_sharedTable.forEachLive( [&outListEntry]( const string& key, const Mesh& mesh, uint32 referenceCount )
        {
            // 그리는 흐름(LOD 0 + 낮은 단계)의 정점 · 인덱스가 GPU 버퍼이고, CPU 는 인덱스와 쥔 정점(`MeshCPUAccess`)이다.
            const uint64 gpuBytes = static_cast<uint64>( mesh.getDrawVertexCount() ) * sizeof( MeshVertex ) + static_cast<uint64>( mesh.getDrawIndexCount() ) * sizeof( uint32 );
            const uint64 cpuBytes = sizeof( Mesh ) + mesh.getCPUVertexBytes() + static_cast<uint64>( mesh.getDrawIndexCount() ) * sizeof( uint32 );
            outListEntry.push_back( AssetMemoryEntry{ key, cpuBytes, gpuBytes, referenceCount } );
        } );
    }

    AssetPin MeshCache::pinAsset( string_view relativePath )
    {
        if ( MeshAssetFormat::isMeshAssetPath( relativePath ) == false )
            return {};
        // 프리로드는 정점을 읽지 않는다 — 읽을 쪽이 `Keep` 으로 요청한다.
        const shared_ptr<MeshLoadOperation> pOperation = request( relativePath, MeshCPUAccess::ReleaseAfterUpload ).getOperation();
        return AssetPin{ pOperation, pOperation };
    }

    void MeshCache::clear()
    {
        // 자기 상태를 비운다(매니저 종료 때도 불려 서브시스템 칸을 거치지 않는다). 다시 읽으면 다시 알리도록 경고 기록도 잊는다.
        _pState->_sharedTable.clear();
        _pState->_warned.clear();
        MeshCacheInternal::getStats().recordClear();
        invalidateDerivedCaches();
    }
} // namespace sw

namespace sw
{
    SW_BUILT_IN_ASSET_CACHE( MeshCache, MeshCache );
} // namespace sw

namespace sw
{
    void MeshCache::invalidateDerivedCaches()
    {
        IMeshDerivedCache* const pDerived = engine::findSubsystem<IMeshDerivedCache>();
        if ( pDerived != nullptr )
            pDerived->onMeshesInvalidated();
    }

    bool MeshCache::reloadShared( string_view path )
    {
        if ( path.empty() )
            return false;
        shared_ptr<Mesh> live = findLiveMesh( path );
        if ( live == nullptr )
            return false;

        // 읽기에 실패하면 이전 정점을 유지한다. 저장 중이라 반쯤 쓰인 파일을 읽은 경우이며, 다음 감시 이벤트가 다시 읽는다.
        MeshAssetData data{};
        if ( MeshAssetFormat::loadFromAsset( AssetID{ path }, data ) == false )
        {
            SW_LOG_ERROR_ID( "MeshCache.HotReloadFailedMesh", "Hot-Reload failed for Mesh %#", path );
            return false;
        }

        // 메시는 공유 캐시와 달리 제자리에서 바꾼다 — 렌더 프록시 · 물리 셰이프가 같은 객체의 내용 판(`getContentID`)을 보고 다시 짓는다(언리얼 스태틱 메시 리임포트도
        // 같은 객체의 렌더 데이터를 렌더 상태 다시 만들기 울타리 뒤에서 바꾸고, 그 전에 비동기 컴파일을 끝낸다 — `FinishAllCompilation`).
        // 그래서 바꾸기 전에 이 메시를 읽을 수 있는 다른 스레드를 모두 멈춘다: 에셋 워커(로드 · 파생 짓기)를 끝내고(A-7 — 워커가 읽는 중에 덮지 않는다), 렌더 스레드를 비운다.
        engine::getSubsystem<AssetManager>().finishPendingAssetJobs();
        // 렌더 스레드가 받은 패킷이 이 메시를 읽는 동안 정점을 바꾸지 않는다. 옛 버퍼는 `releaseHandle` 과 해제 큐가 GPU 뒤로 미루므로 GPU 는 기다리지 않는다(TextureCache::reload 와 같다).
        IRHIDevice* const pDevice = MeshCacheInternal::getState()._pBoundDevice.load( std::memory_order_acquire );
        if ( pDevice != nullptr )
            pDevice->flushRenderThread();
        const bool bGeometry = live->setGeometryWithTangents( std::move( data._listVertex ), std::move( data._listIndex ) );
        live->setSkin( std::move( data._listSkinVertex ), std::move( data._skinBinding ) );
        live->setMorphTargets( std::move( data._listMorphTarget ) );
        live->setImpostor( data._impostor );
        return bGeometry && live->setSections( std::move( data._listSection ) ) && live->setLODs( std::move( data._listLOD ) );
    }

    void MeshCache::bindDevice( IRHIDevice* pDevice )
    {
        _pState->_pBoundDevice.store( pDevice, std::memory_order_release );
    }

    ReloadResult MeshCache::reload( const AssetID& assetID )
    {
        const string_view relativePath = assetID.view();
        // 사용 중인 메시가 없으면 다시 읽을 것이 없다. 다음에 읽는 쪽이 새 내용을 읽는다. 읽지 못하면 `reloadShared` 가 오류를 남기고 이전 정점을 지킨다.
        const ReloadResult result = isCached( relativePath ) == false ? ReloadResult::NotTracked : ( reloadShared( relativePath ) ? ReloadResult::Reloaded : ReloadResult::Failed );
        invalidateDerivedCaches(); // 메시에서 기하를 만든 위 층 캐시(물리 셰이프)를 비운다. 이미 만든 바디는 이전 기하 그대로다
        return result;
    }
} // namespace sw

namespace sw
{
    shared_ptr<Mesh> AssetRefCache<MeshAssetFormat>::acquire( string_view path, MeshCPUAccess cpuAccess )
    {
        return MeshAssetFormat::kAssetType.isBuiltinName( path ) ? PrimitiveMeshBuilder::acquirePrimitive( path ) : MeshCache::acquire( path, cpuAccess );
    }

    MeshHandle AssetRefCache<MeshAssetFormat>::request( string_view path, MeshCPUAccess cpuAccess )
    {
        if ( MeshAssetFormat::kAssetType.isBuiltinName( path ) )
        {
            SW_LOG_ERROR_ID( "MeshCache.BuiltinRequested", "Built-in mesh '%#' has no file to request - acquire it instead", path );
            return {};
        }
        return MeshCache::request( path, cpuAccess );
    }
} // namespace sw
