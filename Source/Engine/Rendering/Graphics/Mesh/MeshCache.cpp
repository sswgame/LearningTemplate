#include "pch.h"

#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"

#include "Core/Concurrency/spin_lock.h"
#include "Core/Diagnostics/CacheStats.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Memory/Memory.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/Cache/AssetLoadTable.h"
#include "Engine/Data/Asset/Cache/BuiltInAssetCacheRegistration.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Asset/ScopedAssetLoad.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Serialization/Serializer/ReloadResult.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/Mesh/MeshRenderData.h"
#include "Engine/Rendering/Graphics/Mesh/PrimitiveMeshBuilder.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHICapabilities.h"

namespace sw
{
    /**
     * @struct MeshLoadPolicy
     * @brief 메시 캐시의 표(`AssetLoadTable`) 정책입니다. 공유 에셋과 달리 값은 `Mesh`(제자리 리로드)이고, 요청 인자는 CPU 정점을 쥘지(`MeshCPUAccess`)입니다.
     */
    struct MeshLoadPolicy
    {
        using ValueType                            = Mesh;
        using LoadOperation                        = MeshLoadOperation;
        static constexpr AssetRetention kRetention = AssetRetention::Lingering; // 외형 교체처럼 놓고 곧 다시 잡는 메시를 다시 읽지 않는다

        /** @brief 표의 키입니다. 소문자로 접은 지금 경로라 핫 리로드가 넘긴 철자 · GUID 참조 글도 같은 항목에 닿습니다(`AssetIndex::toCacheKey`). */
        static string                        makeKey( string_view path ) { return AssetIndex::toCacheKey( path ); }
        static shared_ptr<MeshLoadOperation> createOperation( string_view path, MeshCPUAccess cpuAccess ) { return sw::make_shared<MeshLoadOperation>( path, cpuAccess ); }
        /** @brief 읽는 중인 로드에 붙는 `Keep` 요청은 그 로드의 CPU 정점을, 그리기용 요청은 GPU 버퍼를 올린다. 로드가 메시를 넣기 전과 진행 중 표에서 빠질 때 이 값들을 본다. */
        static void joinLoading( MeshLoadOperation& operation, MeshCPUAccess cpuAccess )
        {
            if ( cpuAccess == MeshCPUAccess::Keep )
                operation._cpuAccess.store( MeshCPUAccess::Keep, std::memory_order_release );
            else
                operation._bDrawRequested.store( true, std::memory_order_release );
        }
        /** @brief 이미 CPU 정점을 놓은 메시에 온 `Keep` 요청은 파일을 다시 읽는 로드로 간다(디스크를 잠금 안에서 기다리지 않는다). */
        static bool acceptLive( Mesh& live, MeshCPUAccess cpuAccess ) { return cpuAccess == MeshCPUAccess::ReleaseAfterUpload || live.tryRetainCPUVertices(); }
    };

    /**
     * @struct MeshCache::State
     * @brief 메시 캐시의 상태 전부입니다. 표(경로 → 값 + 읽는 중인 로드), 경고한 경로, 붙은 디바이스.
     * @details 캐시(에셋 매니저가 소유한 내장 캐시)가 든다. 정적 창구(`request` · `load` · `reloadShared`)와 로드 작업은 엔진의 에셋 매니저에서 찾은 캐시의 것을 쓴다.
     */
    struct MeshCache::State
    {
        AssetLoadTable<MeshLoadPolicy> _table{ MeshCache::kMemoryTag };
        LogOnce::KeySet                _warned{}; ///< 읽지 못해 경고한 경로(캐시를 비우면 잊는다)

        /** @brief 붙은 디바이스입니다. 붙이고 떼는 것이 게임 스레드라 게임 스레드에서는 받은 값을 잠금 밖에서 써도 된다. */
        IRHIDevice* getBoundDevice() const
        {
            const shared_lock<spin_lock> lock{ _deviceMutex };
            return _pBoundDevice;
        }

        /** @brief 디바이스를 붙이거나 뗍니다. 돌아온 뒤에는 어느 워커도 앞 디바이스를 만지지 않는다(`createBuffers` 가 끝나기를 기다린다). */
        void setBoundDevice( IRHIDevice* pDevice )
        {
            const scoped_lock<spin_lock> lock{ _deviceMutex };
            _pBoundDevice = pDevice;
        }

        /** @brief `MeshCache::initRHIOnWorker` 의 본문입니다(풀 워커에서만 온다). 만드는 동안 디바이스를 떼지 못하게 쥔다. */
        void createBuffers( const Mesh& mesh ) const
        {
            const ScopedDeferredLog      deferredLog; // 만들기에 지면 메시가 오류를 남긴다 — 잠금 밖에서 쓴다
            const shared_lock<spin_lock> lock{ _deviceMutex };
            if ( _pBoundDevice != nullptr && _pBoundDevice->getCapabilities()._bThreadSafeBufferCreation != SW_FALSE )
                (void)mesh.getRenderData().initRHI( _pBoundDevice ); // 못 만들었으면 업로드 큐가 처음 그릴 때 다시 한다
        }

    private:
        mutable spin_lock         _deviceMutex;                             ///< 버퍼를 만드는 워커들은 공유로, 붙이고 떼기는 독점으로 쥔다
        IRHIDevice* _pBoundDevice SW_GUARDED_BY( _deviceMutex ){ nullptr }; ///< 엔진이 붙인 디바이스(`linkDevice`) — 워커의 버퍼 만들기 · 다시 읽기 전 대기
    };

    namespace
    {
        struct MeshCacheInternal
        {
            /** @brief 엔진의 메시 캐시입니다. 엔진 서비스가 없으면(캐시를 쓸 엔진이 없다) 멈춘다. */
            static MeshCache& getCache() { return engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<MeshCache>(); }

            /** @brief 읽지 못한 경로를 처음 한 번만 경고합니다. */
            static void warnLoadFailureOnce( string_view path )
            {
                if ( getCache().getState()._warned.tryClaim( Hash::compute( MeshLoadPolicy::makeKey( path ), TextCase::Exact ) ) )
                    SW_LOG_WARNING_ID( "MeshCache.MeshAssetCouldNot", "Mesh asset '%#' could not be loaded - nothing is drawn for it", path );
            }
        };
    } // namespace

    MeshLoadOperation::MeshLoadOperation( string_view path, MeshCPUAccess cpuAccess )
        : AssetLoadOperation{ MeshCache::kAssetTypeName, path, MeshCache::kMemoryTag }
        , _pAsset{}
        , _cpuAccess{ cpuAccess }
        , _bDrawRequested{ cpuAccess == MeshCPUAccess::ReleaseAfterUpload }
    {
    }

    shared_ptr<Mesh> MeshLoadOperation::createFromData( MeshAssetData&& data, ScopedAssetLoad& loadScope ) const
    {
        loadScope.setBytes( data._listVertex.size() * sizeof( MeshVertex ) + data._listIndex.size() * sizeof( uint32 ) + data._listSkinVertex.size() * sizeof( MeshSkinVertex ) );
        shared_ptr<Mesh> loaded = Mesh::createFromAssetData( AssetID{ getPath() }, std::move( data ), _cpuAccess.load( std::memory_order_acquire ) );
        if ( loaded == nullptr )
            return nullptr;
        loadScope.setSucceeded();
        return loaded;
    }

    expected<void> MeshLoadOperation::runLoad()
    {
        const string_view               path       = getPath();
        AssetLoadTable<MeshLoadPolicy>& table      = MeshCacheInternal::getCache().getState()._table;
        const uint32                    generation = table.getGeneration(); // 읽는 사이 캐시를 비우면 결과를 표에 넣지 않는다

        // 이미 누가 쥔 메시면(CPU 정점을 놓은 메시에 온 `Keep` 요청, 다른 길이 먼저 넣음) 새로 만들지 않는다 — 놓은 정점은 아래에서 되돌린다.
        shared_ptr<Mesh> loaded = table.findLive( path );
        if ( loaded == nullptr )
        {
            // 읽기는 잠금 밖에서 한다(파일 IO).
            MeshAssetData   data{};
            ScopedAssetLoad loadScope( MeshCache::kAssetTypeName, path );
            if ( MeshAssetFormat::loadFromAsset( AssetID{ path }, data ) )
                loaded = createFromData( std::move( data ), loadScope );
            // `Keep` 요청뿐이면 정점을 읽으려는 것이라(굽는 외형 원본 · 도구) 그리지 않을 메시의 버퍼를 만들지 않는다. 그리기용 요청이 하나라도 붙었으면 `Keep` 과 겹쳐도 만든다.
            if ( loaded != nullptr && _bDrawRequested.load( std::memory_order_acquire ) )
                MeshCache::initRHIOnWorker( *loaded );
        }

        // 결과가 표에 든 뒤에 진행 중 표에서 빠진다(`AssetLoadTable::finishLoad`). 메시 크기는 메모리 줄이 메시에서 센다.
        _pAsset = table.finishLoad( path, std::move( loaded ), 0, generation );
        if ( _pAsset == nullptr )
        {
            MeshCacheInternal::warnLoadFailureOnce( path );
            return unexpected( Error{ Error::Type::InvalidArgument, "the mesh asset could not be read", path } );
        }
        // 표에서 뺀 뒤의 값이 이 로드가 받은 모든 요청의 합이다(요청은 잠금 안에서 올린다). 놓은 정점은 여기서 파일을 다시 읽어 되돌린다.
        if ( _cpuAccess.load( std::memory_order_acquire ) == MeshCPUAccess::Keep && _pAsset->retainCPUVertices() == false )
        {
            _pAsset.reset();
            return unexpected( Error{ Error::Type::InvalidArgument, "the mesh CPU vertices could not be read again", path } );
        }
        return {};
    }

    MeshCache::MeshCache()
        : AssetCacheBase{ AssetCacheBase::Tracking::counted( kAssetTypeName ) }
        , _pState{ make_unique<State>() }
    {
    }

    MeshCache::~MeshCache() = default;

    MeshHandle MeshCache::request( string_view path, MeshCPUAccess cpuAccess )
    {
        return requestWith( path, cpuAccess, TaskExecutionThread::Worker );
    }

    MeshHandle MeshCache::requestDrawnSource( string_view path )
    {
        const MeshHandle drawn = request( path, MeshCPUAccess::ReleaseAfterUpload ); // 그리기가 먼저다 — 뒤에 내면 `Keep` 로드가 이미 버퍼 없이 끝났을 수 있다
        return request( path, MeshCPUAccess::Keep );
    }

    MeshHandle MeshCache::requestWith( string_view path, MeshCPUAccess cpuAccess, TaskExecutionThread placement )
    {
        MeshCache& cache = MeshCacheInternal::getCache();
        return MeshHandle{ cache._pState->_table.request( path, placement, cache.getCacheStats(), cpuAccess ) };
    }

    shared_ptr<Mesh> MeshCache::load( string_view path, MeshCPUAccess cpuAccess )
    {
        // 기다림이 계약이다 — 호출자(쿠킹 · 도구의 내비 수집 `NavPendingMeshPolicy::Wait` · 사본의 원본 · 에디터 도구)는 메시를 그 자리에서 쓴다. 기다리지 않을 곳은 `request` 핸들을 든다.
        MeshCache&             cache = MeshCacheInternal::getCache();
        const shared_ptr<Mesh> live  = cache._pState->_table.findRequested( path, cache.getCacheStats(), cpuAccess );
        return live != nullptr ? live : requestWith( path, cpuAccess, TaskExecutionThread::CallingThread ).wait();
    }

    MeshHandle MeshCache::requestAssetPath( string_view meshID, MeshCPUAccess cpuAccess )
    {
        return MeshAssetFormat::isMeshAssetPath( meshID ) ? request( meshID, cpuAccess ) : MeshHandle{};
    }

    shared_ptr<Mesh> MeshCache::resolveRequested( const MeshHandle& load, string_view meshID )
    {
        return load.isValid() ? load.get() : PrimitiveMeshBuilder::getOrCreatePrimitive( meshID );
    }

    shared_ptr<Mesh> MeshCache::loadAssetOrPrimitive( string_view meshID, MeshCPUAccess cpuAccess )
    {
        return MeshAssetFormat::isMeshAssetPath( meshID ) ? load( meshID, cpuAccess ) : PrimitiveMeshBuilder::getOrCreatePrimitive( meshID );
    }

    bool MeshCache::isCached( string_view relativePath ) const
    {
        return _pState->_table.findLive( relativePath ) != nullptr;
    }

    size_t MeshCache::getCachedCount() const
    {
        return _pState->_table.countLive();
    }

    void MeshCache::collectMemoryEntries( vector<AssetMemoryEntry>& outListEntry ) const
    {
        _pState->_table.forEachLive( [&outListEntry]( const string& key, const Mesh& mesh, uint32 referenceCount )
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
        _pState->_table.clear();
        _pState->_warned.clear();
        getCacheStats().recordClear();
    }

    SW_BUILT_IN_ASSET_CACHE( MeshCache, MeshCache );

    bool MeshCache::reloadShared( string_view path )
    {
        if ( path.empty() )
            return false;
        shared_ptr<Mesh> live = MeshCacheInternal::getCache().getState()._table.findLive( path ); // 지금 누가 쥔 메시(없으면 nullptr)
        if ( live == nullptr )
            return false;

        // 읽기나 검사에 실패하면 이전 내용을 그대로 둔다. 저장 중이라 반쯤 쓰인 파일을 읽은 경우면 다음 감시 이벤트가 다시 읽는다.
        // 제자리 교체는 중간에 지면 반쯤 바뀐 메시가 남으므로, 사본으로 따로 지어 보아 통과한 내용만 바꾼다(메시 하나 크기의 사본이 핫 리로드에만 든다).
        // 사본에는 정점 애니메이션이 없어 LOD 를 받는다. 산 메시에 정점 애니메이션이 있으면 제자리 `setLODs` 만 지므로 같은 판정을 여기서 한다.
        MeshAssetData data{};
        const bool    bLoaded  = MeshAssetFormat::loadFromAsset( AssetID{ path }, data );
        const bool    bLODsBad = bLoaded && live->findVertexAnimation() != nullptr && data._listLOD.empty() == false;
        if ( bLODsBad )
            SW_LOG_ERROR_ID( "MeshCache.HotReloadLODsVertexAnimation", "Mesh %# has vertex animation and the new file has LODs - LODs need a mesh without vertex animation", path );
        const bool bDataUnusable = bLoaded == false || bLODsBad;
        if ( bDataUnusable || Mesh::createFromAssetData( AssetID{ path }, MeshAssetData{ data }, MeshCPUAccess::Keep ) == nullptr )
        {
            SW_LOG_ERROR_ID( "MeshCache.HotReloadFailedMesh", "Hot-Reload failed for Mesh %#", path );
            return false;
        }

        // 메시는 공유 캐시와 달리 제자리에서 바꾼다 — 렌더 프록시 · 물리 셰이프가 같은 객체의 내용 판(`getContentID`)을 보고 다시 짓는다(언리얼 스태틱 메시 리임포트도
        // 같은 객체의 렌더 데이터를 렌더 상태 다시 만들기 울타리 뒤에서 바꾸고, 그 전에 비동기 컴파일을 끝낸다 — `FinishAllCompilation`).
        // 그래서 바꾸기 전에 이 메시를 읽을 수 있는 다른 스레드를 모두 멈춘다: 에셋 워커(로드 · 파생 짓기)를 끝내고(워커가 읽는 중에 덮지 않는다), 렌더 스레드를 비운다.
        engine::EngineScopeUtil::getSubsystem<AssetManager>().getLoadJobGroup().finishPendingAssetJobs();
        // 렌더 스레드가 받은 패킷이 이 메시를 읽는 동안 정점을 바꾸지 않는다. 옛 버퍼는 `releaseHandle` 과 해제 큐가 GPU 뒤로 미루므로 GPU 는 기다리지 않는다(TextureCache::reload 와 같다).
        IRHIDevice* const pDevice = MeshCacheInternal::getCache().getState().getBoundDevice();
        if ( pDevice != nullptr )
            pDevice->flushRenderThread();
        if ( live->replaceContent( std::move( data ) ) == false )
            return false;
        SharedAssetCacheLookup::advanceReloadEpoch(); // 내용 토큰이 바뀐 뒤다 — 판이 그대로면 쥔 쪽(외형 조립)은 다시 대조하지 않는다
        return true;
    }

    size_t MeshCache::collectUnused( uint32 graceFrames )
    {
        return _pState->_table.collectIdle( graceFrames );
    }

    void MeshCache::dropRetention()
    {
        _pState->_table.dropRetention();
    }

    void MeshCache::linkDevice( IRHIDevice* pDevice )
    {
        // 놓인 채 남은 메시의 GPU 자원은 옛 장치가 살아 있을 때 내린다.
        IRHIDevice* const pPrevious = _pState->getBoundDevice();
        if ( pPrevious != nullptr && pPrevious != pDevice )
            (void)collectUnused( 0 );
        _pState->setBoundDevice( pDevice );
    }

    void MeshCache::initRHIOnWorker( const Mesh& mesh )
    {
        if ( TaskSubsystem::isOnPoolWorkerThread() == false )
            return;
        // 엔진 없이 짓는 도구 · 테스트의 워커에는 디바이스를 쥔 캐시가 없다.
        const MeshCache* const pCache = AssetManager::findAssetCache<MeshCache>( engine::EngineScopeUtil::findSubsystem<AssetManager>() );
        if ( pCache != nullptr )
            pCache->_pState->createBuffers( mesh );
    }

    ReloadResult MeshCache::reload( const AssetID& assetID ) const
    {
        const string_view relativePath = assetID.view();
        // 사용 중인 메시가 없으면 다시 읽을 것이 없다. 다음에 읽는 쪽이 새 내용을 읽는다. 읽지 못하면 `reloadShared` 가 오류를 남기고 이전 정점을 지킨다.
        if ( isCached( relativePath ) == false )
            return ReloadResult::NotTracked;
        return reloadShared( relativePath ) ? ReloadResult::Reloaded : ReloadResult::Failed;
    }
} // namespace sw
