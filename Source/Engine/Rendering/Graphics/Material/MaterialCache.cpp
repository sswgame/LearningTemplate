#include "pch.h"

#include "Engine/Rendering/Graphics/Material/MaterialCache.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/spin_lock.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Diagnostics/CacheStats.h"
#include "Core/Log/Logger.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetHandle.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/Cache/AssetRefCountTable.h"
#include "Engine/Data/Asset/Cache/BuiltInAssetCacheRegistration.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Content/CookJob.h"
#include "Engine/Data/Serialization/Serializer/ReloadResult.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCacheSubsystem.h"
#include "Engine/System/Config/EngineDefaultAssets.h"

// 캐시의 내부 상태(`MaterialCache::Impl`)다 — 이 파일만 쓴다.
namespace sw
{
    struct MaterialCache::Impl
    {
        struct Entry
        {
            shared_ptr<Material> _material;         ///< shared 인 이유는 Material.h 머리 주석에 있습니다(렌더 패킷이 소유를 빌립니다)
            uint64               _loadedBytes{ 0 }; ///< 초기화하며 남긴 바이트(프로퍼티 표 · 변형 · 글 — `ScopedAllocationMeter`, 배포본은 0)

            /** @brief CPU 쪽 크기입니다. 상수 버퍼 · 텍스처는 그것을 쥔 GPU 자원 표와 텍스처 캐시 줄에 있다(언리얼 `EResourceSizeMode::Exclusive`). */
            uint64 computeCPUBytes() const { return sizeof( Material ) + _loadedBytes; }
        };

        /** @brief 참조 수 표의 정책입니다. 초기화는 게임 스레드가 칸을 지우지 않는 소유(`shared_ptr` 빌림)로 하므로 늦은 해제 · 고정이 없다. 올라온 것만 유예 뒤에 지운다. */
        struct EntryPolicy
        {
            using Entry   = Impl::Entry;
            using Payload = shared_ptr<Material>;

            static bool    isBusy( const Entry& /*entry*/ ) { return false; }
            static bool    isPinned( const Entry& /*entry*/ ) { return false; }
            static bool    canRetain( const Entry& entry ) { return entry._material->getInitState() == AsyncLoadState::Ready; }
            static Payload takePayload( Entry& entry ) { return std::move( entry._material ); }
        };
        using EntryTable = AssetRefCountTable<EntryPolicy>;

        /**
         * @class PSOWarmQueue
         * @brief 고정한 머티리얼의 PSO 미리 만들기 줄입니다. 초기화를 기다리는 키와, 초기화를 마쳐 렌더 스레드가 꺼내 갈 값을 듭니다.
         * @details `Impl::_mutex` 아래에서 쓴다. 키를 값으로 바꿀 때 항목 표를 같은 잠금 아래 읽으므로 잠금을 따로 두지 않는다. `hasKey` · `hasEntry` 만 원자값이라 잠그지 않고 물을 수 있다.
         */
        class PSOWarmQueue
        {
        public:
            /** @brief 초기화를 기다리는 키가 있으면 true 입니다. */
            [[nodiscard]] bool hasKey() const { return _keyCount.load( std::memory_order_acquire ) != 0; }
            /** @brief 꺼내 갈 값이 있으면 true 입니다. */
            [[nodiscard]] bool hasEntry() const { return _entryCount.load( std::memory_order_acquire ) != 0; }

            /** @brief 초기화를 마치면 값으로 바꿀 키를 넣습니다. 이미 기다리면 그대로다. */
            void insertKey( const string& key )
            {
                (void)_uniqueKey.insert( key );
                updateCounts();
            }

            /** @brief 초기화를 마친 키를 값으로 바꿉니다. 초기화 전인 키는 셰이더를 몰라 남기고, 실패했거나 @p entryTable 에서 빠진 키는 버립니다. */
            void promoteReadyKeys( const EntryTable& entryTable )
            {
                auto itKey = _uniqueKey.begin();
                while ( itKey != _uniqueKey.end() )
                {
                    const auto           it    = entryTable.find( *itKey );
                    const AsyncLoadState state = it != entryTable.end() ? it->second._material->getInitState() : AsyncLoadState::Failed;
                    if ( state == AsyncLoadState::Idle || state == AsyncLoadState::Pending )
                    {
                        ++itKey;
                        continue;
                    }
                    if ( state == AsyncLoadState::Ready )
                    {
                        const Material& material = *it->second._material;
                        vector<string>  listBaseDefine;
                        material.computeBaseShaderDefines( listBaseDefine );
                        appendEntry( material, material.getCachedShaderDefines(), material.getPermutationHash(), listBaseDefine );
                    }
                    itKey = _uniqueKey.erase( itKey );
                }
                updateCounts();
            }

            /** @brief @p material 의 define 조합 하나(@p listDefine · @p permutationHash)의 값을 넣습니다. 바탕 조합(@p listBaseDefine)과 같으면 바탕 변형으로 적는다. */
            void appendEntry( const Material& material, vector<string> listDefine, uint64 permutationHash, const vector<string>& listBaseDefine )
            {
                MaterialPSOWarmEntry entry{};
                entry._bBaseVariant        = listDefine == listBaseDefine;
                entry._shaderPath          = material.getShaderPath();
                entry._listDefine          = std::move( listDefine );
                entry._shaderPathHash      = material.getShaderPathHash();
                entry._permutationHash     = permutationHash;
                entry._renderStateOverride = material.getRenderStateOverride();
                entry._blendMode           = material.getBlendMode();
                _listEntry.push_back( std::move( entry ) );
                updateCounts();
            }

            /** @brief 값을 모두 꺼내 @p outListEntry(비어 있어야 한다)로 옮깁니다. */
            void takeEntries( vector<MaterialPSOWarmEntry>& outListEntry )
            {
                outListEntry.swap( _listEntry );
                updateCounts();
            }

            void clear()
            {
                _uniqueKey.clear();
                _listEntry.clear();
                updateCounts();
            }

        private:
            void updateCounts()
            {
                _keyCount.store( static_cast<uint32>( _uniqueKey.size() ), std::memory_order_release );
                _entryCount.store( static_cast<uint32>( _listEntry.size() ), std::memory_order_release );
            }

        private:
            unordered_set<string>        _uniqueKey{};
            vector<MaterialPSOWarmEntry> _listEntry{};
            atomic<uint32>               _keyCount{ 0 };   ///< `_uniqueKey` 의 크기
            atomic<uint32>               _entryCount{ 0 }; ///< `_listEntry` 의 크기
        };

        /** @brief 파일은 읽었고 셰이더 레이아웃을 워커가 구하는 머티리얼 하나입니다. */
        struct LayoutWait
        {
            string                         _key;
            shared_ptr<Material>           _material;
            shared_ptr<AssetLoadOperation> _operation; ///< `Material::requestShaderLayout`. 셰이더 경로가 없으면 비어 있다
            uint64                         _loadedBytes{ 0 };
        };
        /** @brief 셰이더 레이아웃을 워커가 구하는 다시 로드 하나입니다(`requestReload`). */
        struct ReloadWait
        {
            AssetID                        _assetID;
            shared_ptr<AssetLoadOperation> _operation;
        };

        EntryTable                         _entryTable;
        vector<LayoutWait>                 _listLayoutWait;          ///< 게임 스레드만 읽고 쓴다(`initializePending`)
        vector<ReloadWait>                 _listReloadWait;          ///< 게임 스레드만 읽고 쓴다(`requestReload` · `initializePending`)
        vector<string> _listPendingKey     SW_GUARDED_BY( _mutex );  ///< 확보할 때(`acquire`) 넣은, GPU 자원을 초기화할 경로(`_mutex` 아래)
        atomic<IRHIDevice*>                _pBoundDevice{ nullptr }; ///< 엔진이 붙인 디바이스(`linkDevice`) — 다시 로드가 쓴다
        PSOWarmQueue _psoWarmQueue         SW_GUARDED_BY( _mutex );  ///< 고정 머티리얼의 PSO 미리 만들기 줄(`_mutex` 아래)
        atomic<uint32>                     _pendingCount;            ///< `_listPendingKey` 의 크기. 0 이면 `initializePending` 이 잠그지 않는다(매 프레임 불린다)
        MaterialQualityLevel _qualityLevel SW_GUARDED_BY( _mutex );  ///< `setQualityCap`(`_mutex` 아래). 렌더러가 넣기 전에는 상한 없음(Epic)이고, 넣을 때 쥔 머티리얼도 함께 바뀐다
        uint32 _maxShaderLOD               SW_GUARDED_BY( _mutex );  ///< `setQualityCap`(`_mutex` 아래). 렌더러가 넣기 전에는 `kNoShaderLODCap`
        mutable spin_lock                  _mutex;
        /// @brief 디바이스로 머티리얼을 초기화하는 구간(`ScopedDeviceInit`)을 지금 쥔 스레드입니다. 비어 있으면 아무도 안 쥐었습니다.
        atomic<thread::id> _initOwner;
        uint32             _initDepth; ///< 쥔 스레드의 중첩 깊이입니다. 쥔 스레드만 읽고 씁니다

        /** @brief @p material 을 파일 글 @p assetText 로 초기화하고 남긴 바이트를 칸에 적습니다(그 사이 칸이 지워졌으면 적지 않는다). `_mutex` 를 쥐지 않고 부릅니다. */
        [[nodiscard]] bool initializeMaterial( Material& material, const string& key, IRHIDevice* pDevice, const optional<string>& assetText )
        {
            const ScopedAllocationMeter meter;
            const bool                  bInitialized = material.initialize( pDevice, AssetID{ key }, assetText );
            recordLoadedBytes( key, material, meter.getRetainedBytes() );
            return bInitialized;
        }

        /** @brief 초기화하며 남긴 바이트를 칸에 적습니다. 그 사이 칸이 지워졌거나 다른 머티리얼이면 적지 않습니다. */
        void recordLoadedBytes( const string& key, const Material& material, uint64 bytes )
        {
            if constexpr ( kMemoryTagScopesEnabled )
            {
                unique_lock<spin_lock> lock{ _mutex };
                const auto             it = _entryTable.find( key );
                if ( it != _entryTable.end() && it->second._material.get() == &material )
                    it->second._loadedBytes = bytes;
            }
        }

        /** @brief @p material 을 파일 글 @p assetText 로 읽고 셰이더 레이아웃을 워커에 요청해 기다리는 줄에 넣습니다. */
        void beginInitialize( const shared_ptr<Material>& material, const string& key, IRHIDevice& device, const optional<string>& assetText )
        {
            const ScopedAllocationMeter meter;
            if ( material->loadForInitialize( AssetID{ key }, assetText ) == false )
            {
                logInitializeFailure( key );
                return;
            }
            LayoutWait& wait  = _listLayoutWait.emplace_back();
            wait._key         = key;
            wait._material    = material;
            wait._operation   = material->requestShaderLayout( device.getBackendType() );
            wait._loadedBytes = meter.getRetainedBytes();
        }

        /** @brief @p material 이 레이아웃을 기다리는 줄에 있으면 true 입니다. */
        [[nodiscard]] bool isWaitingLayout( const Material& material ) const
        {
            return ContainerUtil::containsIf( _listLayoutWait, [&material]( const LayoutWait& wait )
            { return wait._material.get() == &material; } );
        }

        /** @brief 레이아웃을 구한 머티리얼을 @p device 에 올립니다. @p bWaitAll 이면 아직 구하는 것도 기다려 모두 올리고, 아니면 다음 호출로 남깁니다. */
        void finishInitializes( IRHIDevice& device, bool bWaitAll )
        {
            vector<LayoutWait> listWait;
            listWait.swap( _listLayoutWait );
            for ( LayoutWait& wait : listWait )
            {
                const bool bLoading = wait._operation != nullptr && wait._operation->getState() == AsyncLoadState::Pending;
                if ( bLoading && bWaitAll == false )
                {
                    _listLayoutWait.push_back( std::move( wait ) );
                    continue;
                }
                if ( bLoading )
                    wait._operation->wait();
                Material&            material = *wait._material;
                const AsyncLoadState state    = material.getInitState();
                if ( state == AsyncLoadState::Ready || state == AsyncLoadState::Failed ) // 기다리는 사이 다시 로드 · 장치 교체가 먼저 올렸다
                    continue;
                const ScopedAllocationMeter meter;
                if ( material.bindToDevice( device ) == false )
                {
                    logInitializeFailure( wait._key );
                    continue;
                }
                recordLoadedBytes( wait._key, material, wait._loadedBytes + meter.getRetainedBytes() );
                appendRuntimeSwitchWarmEntries( material );
            }
        }

        /** @brief 초기화 실패를 남깁니다. 상태는 `Material` 이 `Failed` 로 남겼고 패킷 빌더는 그 머티리얼을 건너뛴다. */
        static void logInitializeFailure( const string& key )
        {
            SW_LOG_ERROR_ID( "MaterialCache.FailedInitializeMaterial", "Failed to initialize Material %#", key.c_str() );
        }

        /** @brief 셰이더 레이아웃을 구한 다시 로드의 id 를 줄에서 꺼냅니다. */
        [[nodiscard]] vector<AssetID> takeReadyReloads()
        {
            vector<AssetID> listReady;
            VectorUtil::removeIf( _listReloadWait, [&listReady]( const ReloadWait& wait )
            {
                if ( wait._operation->getState() == AsyncLoadState::Pending )
                    return false;
                listReady.push_back( wait._assetID );
                return true;
            } );
            return listReady;
        }

        /** @brief 캐시 키 @p key 의 머티리얼을 빌립니다. 없으면 nullptr 입니다. */
        [[nodiscard]] shared_ptr<Material> findMaterial( const string& key ) const
        {
            shared_lock<spin_lock> lock{ _mutex };
            const auto             it = _entryTable.find( key );
            return it != _entryTable.end() ? it->second._material : nullptr;
        }

        /**
         * @brief 다시 로드할 파일을 빈 머티리얼에 읽고 그 셰이더의 컴파일을 허락합니다. 읽지 못하면 오류를 남기고 nullptr 입니다.
         * @details 쥔 머티리얼의 GPU 자원을 놓기 전에 새 파일이 읽히는지 본다 — 저장 중 반쯤 쓰인 파일 · 깨진 XML 이면 이전 판을 그대로 그린다.
         */
        [[nodiscard]] static shared_ptr<Material> parseForReload( const string& key )
        {
            shared_ptr<Material> parsed = Material::create();
            if ( parsed->loadFromAsset( AssetID{ key } ) == false )
            {
                SW_LOG_ERROR_ID( "MaterialCache.HotReloadParseFailed", "Hot-Reload failed for Material %# - keeping the previous version", key.c_str() );
                return nullptr;
            }
            // 고친 머티리얼은 셰이더 변형이 새것일 수 있다. 사용자가 고친 것이므로 그 셰이더는 굽지 않았어도 컴파일한다.
            ShaderCacheSubsystem&         shaderCache = engine::EngineScopeUtil::getSubsystem<ShaderCacheSubsystem>();
            const ShaderCompileKey* const pKey        = shaderCache.findEditCompileKey();
            if ( pKey != nullptr )
                shaderCache.allowCompile( *pKey, ShaderSourceID{ parsed->getShaderPath() } );
            return parsed;
        }

        /** @brief 항목이 아직 초기화 전(`Idle`)이면 줄에 넣습니다. */
        void queueInitializeLocked( const string& key, Material& material ) SW_REQUIRES_LOCK( _mutex )
        {
            // 이미 올라갔거나(`Ready`) 올리려다 실패했거나(`Failed`, 핫 리로드만 다시 시도한다) 줄에 든(`Pending`) 것은 다시 넣지 않는다.
            if ( material.getInitState() != AsyncLoadState::Idle )
                return;
            material.setInitState( AsyncLoadState::Pending );
            _listPendingKey.push_back( key );
            _pendingCount.store( static_cast<uint32>( _listPendingKey.size() ), std::memory_order_release );
        }

        /** @brief 캐시 키 @p key 의 참조를 하나 놓습니다(`Handle` 만 부른다). */
        void release( const string& key )
        {
            // 지우는 머티리얼은 잠금을 놓은 뒤 사라진다 — 소멸자가 텍스처 캐시 · 장치를 부른다(잠금은 잎 잠금). 로그도 놓은 뒤에 쓴다.
            shared_ptr<Material>   pErased;
            unique_lock<spin_lock> lock{ _mutex };
            if ( _entryTable.releaseReference( key, pErased ) == AssetReferenceRelease::OverReleased )
            {
                lock.unlock();
                SW_LOG_WARNING_ID( "MaterialCache.MaterialReleasedMoreTimes", "Material '%#' was released more times than acquired - ignoring.", key.c_str() );
            }
        }

        /** @brief 초기화를 마친 고정 머티리얼을 PSO 미리 만들기 값으로 바꿉니다(게임 스레드, `initializePending`). */
        void promoteReadyPSOWarmKeys()
        {
            if ( hasPSOWarmKey() == false )
                return;
            const ScopedDeferredLog deferredLog;
            unique_lock<spin_lock>  lock{ _mutex };
            _psoWarmQueue.promoteReadyKeys( _entryTable );
        }

        /**
         * @brief 막 초기화한 @p material 의 런타임 스위치 조합(지금 상태 밖)을 PSO 미리 만들기 줄에 넣습니다. 게임 스레드.
         * @details 런타임 스위치(`bShaderFeature="0"`)를 가진 머티리얼은 지금 상태 밖의 조합 PSO 도 낮은 우선순위로 미리 만든다(언리얼 PSO 프리캐시) — `setStaticSwitch` 가 바꾼
         *          프레임에 새 변형이 이미 있다. 조합은 쿠커와 같은 함수다. 지금 상태(0 번)는 배치가 그릴 때 만든다.
         */
        void appendRuntimeSwitchWarmEntries( const Material& material )
        {
            vector<vector<string>> listDefine;
            vector<uint64>         listPermutationHash;
            material.collectRuntimeSwitchVariants( listDefine, listPermutationHash );
            if ( listDefine.size() <= 1 )
                return;
            vector<string> listBaseDefine;
            material.computeBaseShaderDefines( listBaseDefine );
            unique_lock<spin_lock> lock{ _mutex };
            for ( size_t variantIndex = 1; variantIndex < listDefine.size(); ++variantIndex )
            {
                _psoWarmQueue.appendEntry( material, std::move( listDefine[variantIndex] ), listPermutationHash[variantIndex], listBaseDefine );
            }
        }

        // 줄의 원자값만 읽으므로 잠그지 않는다(매 프레임 불린다) — 분석은 멤버가 원자값만 읽는 것을 보지 못해 끈다.
        [[nodiscard]] bool hasPSOWarmKey() const SW_NO_THREAD_SAFETY_ANALYSIS { return _psoWarmQueue.hasKey(); }
        [[nodiscard]] bool hasPSOWarmEntry() const SW_NO_THREAD_SAFETY_ANALYSIS { return _psoWarmQueue.hasEntry(); }

        Impl()
            : _entryTable{}
            , _listLayoutWait{}
            , _listReloadWait{}
            , _listPendingKey{}
            , _psoWarmQueue{}
            , _pendingCount{ 0 }
            , _qualityLevel{ MaterialQualityLevel::Epic }
            , _maxShaderLOD{ MaterialPermutation::kNoShaderLODCap }
            , _mutex{}
            , _initOwner{ thread::id{} }
            , _initDepth{ 0 }
        {
        }

        /**
         * @brief 디바이스로 머티리얼을 초기화하는 구간을 한 스레드가 쥐게 합니다. 다른 스레드가 쥐고 있으면 오류를 남기고 멈춥니다(모든 구성).
         * @details 초기화는 `_mutex` 밖에서 한다(텍스처 요청이 GL 컨텍스트를 기다릴 수 있는데 렌더 스레드가 `_mutex` 를 잡는다). 그래서 같은 머티리얼을 두 스레드가
         *          동시에 초기화하는 것을 막던 것이 이 구간뿐이다. 호출처는 모두 게임 스레드(`initializePending` · `reload`)이고
         *          비용은 원자 비교 한 번이라 Release 에서도 확인한다. 같은 스레드의 중첩은 허용한다.
         */
        struct ScopedDeviceInit
        {
            Impl& _impl;

            explicit ScopedDeviceInit( Impl& impl )
                : _impl{ impl }
            {
                const thread::id self = ThreadUtil::getCurrentThreadID();
                thread::id       expected{};
                if ( _impl._initOwner.compare_exchange_strong( expected, self ) )
                {
                    _impl._initDepth = 1;
                    return;
                }
                if ( expected == self )
                {
                    ++_impl._initDepth;
                    return;
                }
                FatalFormat::reportFatalError( "Materials are initialized on two threads at once - initialize them on the game thread (reload, initializePending)" );
            }

            ~ScopedDeviceInit()
            {
                if ( --_impl._initDepth == 0 )
                    _impl._initOwner.store( thread::id{} );
            }

            ScopedDeviceInit( const ScopedDeviceInit& )            = delete;
            ScopedDeviceInit& operator=( const ScopedDeviceInit& ) = delete;
        };
    };

    MaterialCache::Handle::Handle( Material& material, const shared_ptr<Impl>& impl, string key )
        : _material{
              &material, Release{ impl, std::move( key ) }
    }
    {
    }

    void MaterialCache::Handle::Release::operator()( const Material* /*pMaterial*/ ) const
    {
        const shared_ptr<Impl> impl = _impl.lock();
        if ( impl != nullptr )
            impl->release( _key );
    }

    MaterialCache::MaterialCache()
        : AssetCacheBase{ AssetCacheBase::Tracking::counted( kAssetTypeName ) }
        , _impl{ make_shared<Impl>() }
    {
    }

    MaterialCache::~MaterialCache() = default;

    MaterialCache::Handle MaterialCache::acquire( string_view relativePath, const AcquireMode mode )
    {
        if ( relativePath.empty() )
            return {};
        if ( mode == AcquireMode::Draw && AssetIO::hasAsset( AssetID{ relativePath } ) == false )
        {
            const EngineDefaultAssets* pDefaults = engine::EngineScopeUtil::findSubsystem<EngineDefaultAssets>();
            if ( pDefaults == nullptr )
            {
                SW_LOG_ERROR_ID( "MaterialCache.MaterialMissing", "Material '%#' does not exist and the engine default assets are not loaded - the scene default material is used", relativePath );
                return {};
            }
            const string& checkerPath = pDefaults->_missingMaterial.get();
            SW_LOG_ERROR_ID( "MaterialCache.MaterialMissing", "Material '%#' does not exist - the missing-material checker '%#' is drawn instead", relativePath, checkerPath );
            relativePath = checkerPath;
        }

        const ScopedMemoryTag   memoryScope{ kMemoryTag };
        string                  key   = AssetIndex::toCacheKey( relativePath );
        const CacheStatsHandle& stats = getCacheStats();
        unique_lock<spin_lock>  lock{ _impl->_mutex };
        Impl::EntryTable::Slot& entry    = _impl->_entryTable.getOrCreate( key );
        const bool              bCreated = entry._material == nullptr;
        if ( bCreated )
        {
            entry._material = Material::create();
            stats.recordMiss();
        }
        else
        {
            stats.recordHit();
        }
        _impl->_entryTable.addReference( entry );
        Material* const pMaterial = entry._material.get();
        if ( mode != AcquireMode::EntryOnly )
            _impl->queueInitializeLocked( key, *pMaterial );
        const MaterialQualityLevel qualityLevel = _impl->_qualityLevel;
        const uint32               maxShaderLOD = _impl->_maxShaderLOD;
        lock.unlock();
        // 품질 상한은 잠금 밖에서 넣는다 — 퍼뮤테이션 변경 기록이 엔진 서비스(에셋 매니저의 이 캐시)를 다시 찾는다. 참조를 셌으니 그 사이 사라지지 않는다.
        if ( bCreated )
            pMaterial->setQualityCap( qualityLevel, maxShaderLOD );
        return Handle{ *pMaterial, _impl, std::move( key ) };
    }

    void MaterialCache::setQualityCap( MaterialQualityLevel level, uint32 maxShaderLOD )
    {
        const ScopedMemoryTag        memoryScope{ kMemoryTag }; // 상한을 넣는 쪽(렌더러)의 태그로 머티리얼 안쪽이 자라지 않게
        vector<shared_ptr<Material>> listMaterial;
        {
            unique_lock<spin_lock> lock{ _impl->_mutex };
            if ( _impl->_qualityLevel == level && _impl->_maxShaderLOD == maxShaderLOD )
                return;
            _impl->_qualityLevel = level;
            _impl->_maxShaderLOD = maxShaderLOD;
            for ( const auto& [key, entry] : _impl->_entryTable )
            {
                listMaterial.push_back( entry._material );
            }
        }
        for ( const shared_ptr<Material>& material : listMaterial )
        {
            material->setQualityCap( level, maxShaderLOD );
        }
    }

    size_t MaterialCache::collectUnused( uint32 graceFrames )
    {
        // 지우는 머티리얼은 잠금을 놓은 뒤(이 목록이 사라질 때) 놓는다 — `Impl::release` 와 같은 까닭.
        vector<shared_ptr<Material>> listErased;
        {
            unique_lock<spin_lock> lock{ _impl->_mutex };
            _impl->_entryTable.collectUnused( graceFrames, listErased );
        }
        return listErased.size();
    }

    void MaterialCache::dropRetention()
    {
        unique_lock<spin_lock> lock{ _impl->_mutex };
        _impl->_entryTable.dropRetention();
    }

    size_t MaterialCache::resetGameInstanceValues()
    {
        // 되돌리기는 잠금 밖에서 한다 — 퍼뮤테이션 변경 기록이 이 캐시를 다시 찾는다(`setQualityCap` 과 같은 까닭).
        const ScopedMemoryTag        memoryScope{ kMemoryTag };
        vector<shared_ptr<Material>> listMaterial;
        {
            shared_lock<spin_lock> lock{ _impl->_mutex };
            for ( const auto& [key, entry] : _impl->_entryTable )
            {
                listMaterial.push_back( entry._material );
            }
        }
        size_t restoredCount{ 0 };
        for ( const shared_ptr<Material>& material : listMaterial )
        {
            restoredCount += material->restoreFileValues();
        }
        return restoredCount;
    }

    size_t MaterialCache::getCachedCount() const
    {
        return _impl != nullptr ? _impl->_entryTable.getCachedCount( _impl->_mutex ) : 0;
    }

    void MaterialCache::collectMemoryEntries( vector<AssetMemoryEntry>& outListEntry ) const
    {
        shared_lock<spin_lock> lock{ _impl->_mutex };
        for ( const auto& [key, entry] : _impl->_entryTable )
        {
            outListEntry.push_back( AssetMemoryEntry{ key, entry.computeCPUBytes(), 0, entry.getRefCount() } );
        }
    }

    void MaterialCache::initializePending( IRHIDevice* pDevice, const FrameCountLimit limit )
    {
        const uint32          maxCount = limit.getMaxCount();
        const ScopedMemoryTag memoryScope{ kMemoryTag };
        if ( pDevice == nullptr )
            return;
        _impl->promoteReadyPSOWarmKeys(); // 지난 프레임까지 초기화를 마친 고정 머티리얼
        // 로드가 끝난(성공 · 실패) 덮어쓴 텍스처의 주인을 렌더 값 변경 기록에 적는다 — 장면 빌더가 그 원소를 다시 맞춘다(실패면 부모 텍스처로 다시 패킹).
        const uint32 completedLoadCount = _completionWatch.pollAll( _renderValueLog ); // 계측 매크로 밖에서 부른다 — 계측을 끈 빌드에서도 돈다
        SW_PROFILE_COUNT( "GT.Material.textureLoadsCompleted", completedLoadCount );
        for ( const AssetID& assetID : _impl->takeReadyReloads() )
        {
            (void)reload( assetID ); // 실패는 다시 로드가 남기고 이전 판을 그린다
        }
        if ( hasPendingInitialize() == false )
            return;

        // 호출처는 모두 게임 스레드다(엔진 프레임 · 초상 스튜디오 · 프로브 베이커) — 다른 스레드가 쥐었으면 구간이 오류로 멈춘다.
        const Impl::ScopedDeviceInit initScope{ *_impl };

        vector<string> listKey;
        {
            unique_lock<spin_lock> lock{ _impl->_mutex };
            listKey.swap( _impl->_listPendingKey );
            _impl->_pendingCount.store( 0, std::memory_order_release );
        }

        // 초기화하는 동안(파일 읽기와 버퍼 생성)에는 잠그지 않는다. 소유권을 하나 빌려 그 사이 참조가 0 이 되어도 머티리얼이 살아 있게 한다.
        // 프레임당 상한을 넘는 키는 줄 앞에 되돌려 다음 프레임이 이어 한다(게임 스레드가 한 프레임에 파일을 여럿 읽지 않게 한다).
        const size_t                 processed = MathUtil::min( listKey.size(), static_cast<size_t>( maxCount ) );
        vector<shared_ptr<Material>> listMaterial( processed );
        {
            shared_lock<spin_lock> lock{ _impl->_mutex };
            for ( size_t index = 0; index < processed; ++index )
            {
                const auto it = _impl->_entryTable.find( listKey[index] );
                if ( it != _impl->_entryTable.end() && it->second._material->getInitState() != AsyncLoadState::Ready ) // 그 사이 해제됐거나 이미 올랐으면 빈 칸
                    listMaterial[index] = it->second._material;
            }
        }

        // 파일 글은 워커에서 앞당겨 읽는다 — 머티리얼마다 게임 스레드에서 차례로 읽던 몫이다(씬을 받을 때 수십 개가 한 프레임에 몰린다, `GT.Scene.apply.defaults`).
        // 본문은 키 · 머티리얼 목록을 읽기만 하고 제 칸(`outText`)에만 쓴다. 쿠킹 세션은 읽은 파일을 부른 스레드의 기록에 적어야 해 차례로 읽는다.
        vector<optional<string>> listText( processed );
        {
            SW_PROFILE_SCOPE( "GT.Material.readTexts" );
            const auto readText = [&listKey, &listMaterial]( uint32 index, optional<string>& outText )
            {
                if ( listMaterial[index] != nullptr )
                    outText = Material::readAssetText( AssetID{ listKey[index] } );
            };
            if ( CookJob::needsCallingThreadRead() )
            {
                for ( uint32 index = 0; index < static_cast<uint32>( processed ); ++index )
                {
                    readText( index, listText[index] );
                }
            }
            else
            {
                EngineThreadAccess::parallelFor( span<optional<string>>( listText ), ParallelSchedule::byCost(), readText );
            }
        }

        for ( size_t index = 0; index < processed; ++index )
        {
            const shared_ptr<Material>& material = listMaterial[index];
            // 지워졌다 다시 생긴 키는 줄에 두 번 들 수 있다 — 앞 칸이 읽었으면 건너뛴다.
            if ( material == nullptr )
                continue;
            if ( material->getInitState() == AsyncLoadState::Failed || _impl->isWaitingLayout( *material ) )
                continue;
            _impl->beginInitialize( material, listKey[index], *pDevice, listText[index] );
        }
        // 상한이 없는 호출처(씬 받기 · 초상 · 프로브)는 돌아올 때 모두 올라 있어야 한다. 여럿이면 워커가 레이아웃을 나란히 구한다.
        _impl->finishInitializes( *pDevice, limit.isUnlimited() );
        if ( processed < listKey.size() )
        {
            unique_lock<spin_lock> lock{ _impl->_mutex };
            _impl->_listPendingKey.insert( _impl->_listPendingKey.begin(), listKey.begin() + static_cast<std::ptrdiff_t>( processed ), listKey.end() );
            _impl->_pendingCount.store( static_cast<uint32>( _impl->_listPendingKey.size() ), std::memory_order_release );
        }
    }

    bool MaterialCache::hasPendingInitialize() const
    {
        return _impl->_pendingCount.load( std::memory_order_acquire ) != 0 || _impl->_listLayoutWait.empty() == false;
    }

    bool MaterialCache::isCached( string_view relativePath ) const
    {
        return _impl != nullptr && _impl->_entryTable.isCached( _impl->_mutex, relativePath );
    }

    AssetPin MaterialCache::pinAsset( string_view relativePath )
    {
        if ( AssetTypeRegistry::isPathOfType( relativePath, Material::kAssetType ) == false )
            return {};
        const ScopedMemoryTag memoryScope{ kMemoryTag }; // PSO 미리 만들기 줄과 고정 토큰도 캐시의 것이다
        const string          key    = AssetIndex::toCacheKey( relativePath );
        Handle                handle = acquire( key, AcquireMode::Initialize );
        {
            unique_lock<spin_lock> lock{ _impl->_mutex };
            _impl->_psoWarmQueue.insertKey( key );
        }
        // 읽기는 게임 스레드의 초기화(`initializePending`)가 한 번 한다 — 내줄 로드가 없다.
        return AssetPin{ make_shared<Handle>( std::move( handle ) ), {} };
    }

    void MaterialCache::takePSOWarmEntries( vector<MaterialPSOWarmEntry>& outListEntry )
    {
        outListEntry.clear();
        if ( _impl->hasPSOWarmEntry() == false )
            return;
        unique_lock<spin_lock> lock{ _impl->_mutex };
        _impl->_psoWarmQueue.takeEntries( outListEntry );
    }

    /**
     * @brief 캐시를 통째로 비웁니다. GPU 자원을 돌려주지는 않습니다.
     * @warning 디바이스가 죽은 뒤에만 부를 수 있습니다. 이유는 `TextureCache::clear()` 와 같습니다.
     *          `AssetCacheBase::clear()` 는 디바이스를 인자로 받지 않습니다. 캐시가 다시 로드용으로 붙인 디바이스(`_pBoundDevice`)는
     *          이 함수가 불릴 때 이미 내려간 장치라 그 포인터로 `releaseRHI` 를 부르지 않습니다.
     *
     *          지금 이 함수가 불리는 경로는 `AssetManager::shutdownSubsystem` → `clearAssetCaches()` 하나뿐입니다.
     *          `Engine::shutdown` 이 그보다 먼저 `_rhi->shutdown()` 을 불러 레지스트리 전체에
     *          `releaseRHI` 를 전달해 둡니다. 평소에는 참조가 0 인 항목을 `collectUnused` 가 정리합니다.
     */
    void MaterialCache::clear()
    {
        unique_lock<spin_lock> lock{ _impl->_mutex };
        _impl->_entryTable.clear();
        _impl->_listLayoutWait.clear();
        _impl->_listReloadWait.clear();
        _impl->_psoWarmQueue.clear();
        getCacheStats().recordClear();
    }

    SW_BUILT_IN_ASSET_CACHE( MaterialCache, MaterialCache );
    SW_ASSET_TYPE( Material, Material::kAssetType );

    void MaterialCache::linkDevice( IRHIDevice* pDevice )
    {
        // 놓인 채 남은 머티리얼은 옛 장치가 살아 있을 때 내린다.
        IRHIDevice* const pPrevious = _impl->_pBoundDevice.load( std::memory_order_acquire );
        if ( pPrevious != nullptr && pPrevious != pDevice )
            (void)collectUnused( 0 );
        _impl->_pBoundDevice.store( pDevice, std::memory_order_release );
    }

    ReloadResult MaterialCache::reload( const AssetID& assetID )
    {
        const string_view     relativePath = assetID.view();
        const ScopedMemoryTag memoryScope{ kMemoryTag };
        if ( relativePath.empty() )
            return ReloadResult::NotTracked;

        const string key = AssetIndex::toCacheKey( relativePath );

        // 대기와 초기화는 잠금 밖에서 한다. `flushRenderThread` 는 렌더 스레드가 받은 일을 끝내길 기다리는데 렌더 스레드는 프레임 안에서
        // `takePSOWarmEntries` 로 이 잠금을 잡는다. 잠금을 쥔 채 기다리면 서로 영영 기다린다. 소유를 하나 빌려 그 사이 항목이 지워져도 머티리얼이 살아 있게 한다.
        const shared_ptr<Material> material = _impl->findMaterial( key );
        if ( material == nullptr )
            return ReloadResult::NotTracked;
        if ( Impl::parseForReload( key ) == nullptr )
            return ReloadResult::Failed;
        IRHIDevice* const pDevice = _impl->_pBoundDevice.load( std::memory_order_acquire );
        if ( pDevice == nullptr )
            return ReloadResult::NotTracked;

        const Impl::ScopedDeviceInit initScope{ *_impl };
        if ( material->getInitState() == AsyncLoadState::Ready )
        {
            // 다시 로드는 텍스처를 놓고 새로 빌린다. 참조가 0 이 된 텍스처의 핸들과 bindless 인덱스는 `releaseHandle` 이 이미 만든 패킷과 GPU 뒤로 미루므로 GPU 를 기다리지 않고
            // 렌더 스레드만 비운다(새 텍스처 등록은 병렬 기록 중에 할 수 없다). 상수 버퍼는 프록시의 것이라 다시 로드와 무관하다.
            pDevice->flushRenderThread();
            material->releaseRHI( pDevice );
        }

        if ( _impl->initializeMaterial( *material, key, pDevice, Material::readAssetText( AssetID{ key } ) ) == false )
        {
            SW_LOG_ERROR_ID( "MaterialCache.HotReloadFailedMaterial", "Hot-Reload failed for Material %#", key.c_str() );
            return ReloadResult::Failed;
        }
        return ReloadResult::Reloaded;
    }

    void MaterialCache::requestReload( const AssetID& assetID )
    {
        const ScopedMemoryTag memoryScope{ kMemoryTag };
        const string          key     = AssetIndex::toCacheKey( assetID.view() );
        IRHIDevice* const     pDevice = _impl->_pBoundDevice.load( std::memory_order_acquire );
        if ( pDevice == nullptr || _impl->findMaterial( key ) == nullptr )
            return;
        // 앞 요청은 버린다 — 새 파일이 그 뒤의 판이다.
        VectorUtil::removeIf( _impl->_listReloadWait, [&key]( const Impl::ReloadWait& wait )
        { return wait._assetID.view() == string_view( key ); } );
        const shared_ptr<Material> parsed = Impl::parseForReload( key );
        if ( parsed == nullptr )
            return;
        Impl::ReloadWait wait{ AssetID{ key }, parsed->requestShaderLayout( pDevice->getBackendType() ) };
        if ( wait._operation == nullptr )
            (void)reload( wait._assetID ); // 셰이더가 없는 머티리얼은 기다릴 것이 없다
        else
            _impl->_listReloadWait.push_back( std::move( wait ) );
    }

    MaterialCache::Handle AssetRefCache<Material>::load( string_view path )
    {
        return engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<MaterialCache>().acquire( path, MaterialCache::AcquireMode::EntryOnly );
    }
} // namespace sw
