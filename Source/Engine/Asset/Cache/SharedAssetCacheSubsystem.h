/**
 * @file SharedAssetCacheDefinition.h
 * @brief `SharedAssetCache` 의 멤버 정의입니다. 에셋 종류를 명시적으로 인스턴스화하는 .cpp 만 포함합니다(Engine · GameFramework · 키트 · 게임).
 * @details 그 .cpp 는 이 헤더를 포함하고 `SW_SHARED_ASSET_CACHE( id, 에셋, 정의 );`(Engine) 또는
 *          `SW_MODULE_SHARED_ASSET_CACHE( id, 에셋, 내보내기 매크로, 정의 );`(모듈, `Engine/Module/ModuleSharedAssetCache.h`) 한 줄로(`namespace sw` 안) 종류 정의 · 명시적 인스턴스화 ·
 *          캐시 레지스트리 등록 · 종류 등록(`SW_ASSET_TYPE`)을 함께 합니다. 정의는 `AssetTypeDef` 값이고 로더(`AssetTypeLoader`)가 읽는 함수 · 메모리 태그를 든다 —
 *          캐시가 따로 적는 특성 표는 없다. 정의의 이름이 레지스트리의 종류 이름이다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Diagnostics/CacheStats.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Subsystem/Subsystem.h"

#include "Engine/Asset/Cache/BuiltInAssetCacheRegistry.h"
#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Asset/Cache/SharedAssetLoadOperation.h"
#include "Engine/Asset/Cache/SharedAssetRef.h"
#include "Engine/Asset/Cache/SharedAssetTable.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Serialization/Serializer/ReloadResult.h"

namespace sw
{
    /**
     * @struct SharedAssetCacheType
     * @brief 캐시 등록 줄이 특수화한 정의(`SharedAssetCacheTraits<에셋>::kType`)에서 캐시가 쓰는 값을 꺼냅니다. 로더 없는 정의는 컴파일 오류다.
     */
    template <typename AssetType>
    struct SharedAssetCacheType
    {
        static constexpr const AssetTypeDef& kDef = SharedAssetCacheTraits<AssetType>::kType;
        static_assert( kDef._loader._pLoadInto != nullptr, "a shared asset cache needs a loader in its asset type definition (AssetTypeLoader::of / with)" );

        static constexpr MemoryTag kMemoryTag = kDef._loader._memoryTag;

        /** @brief 레지스트리의 종류 이름입니다(정의의 이름 — 등록 줄의 글자라 끝이 0 이다). */
        static const utf8* getKindName() { return kDef._name.data(); }
        /** @brief 정의의 로더로 @p outAsset 에 읽습니다. 읽지 못하면 로더가 오류를 남기고 false 입니다. */
        [[nodiscard]] static bool load( const AssetID& assetID, AssetType& outAsset ) { return kDef._loader._pLoadInto( assetID, &outAsset ); }
    };

    /**
     * @brief 에셋 종류 하나의 계측 칸입니다(`CacheStats`, 종류 이름으로 한 번 올린다). 센 값은 이 칸에 있고 `SharedAssetCache` 의 생성자가 같은 이름으로 칸을 이어 받는다(`CacheTracking::counted`).
     * @details 표는 캐시(에셋 매니저 소유)가 들어 엔진을 다시 세우면 새로 서지만, 칸은 프로세스 끝까지 살아 함수 정적 핸들이 그대로 유효하다.
     */
    template <typename AssetType>
    const CacheStatsHandle& getSharedAssetCacheStats()
    {
        static const CacheStatsHandle s_stats = CacheStats::getOrCreate( SharedAssetCacheType<AssetType>::getKindName() );
        return s_stats;
    }

    template <typename AssetType>
    SharedAssetHandle<AssetType> SharedAssetCache<AssetType>::request( string_view path )
    {
        return requestWith( path, AssetLoadStart::Async );
    }

    template <typename AssetType>
    SharedAssetRef<AssetType> SharedAssetCache<AssetType>::acquire( string_view path )
    {
        shared_ptr<const AssetType>                     pAsset   = requestWith( path, AssetLoadStart::OnCallingThread ).wait();
        const WeakInternVersion<const AssetType>* const pVersion = pAsset != nullptr ? getTable().findVersion( pAsset.get() ) : nullptr;
        return SharedAssetRef<AssetType>{ std::move( pAsset ), pVersion };
    }

    template <typename AssetType>
    SharedAssetHandle<AssetType> SharedAssetCache<AssetType>::requestWith( string_view path, AssetLoadStart start )
    {
        bool                                            bStartLoad = false;
        shared_ptr<SharedAssetLoadOperation<AssetType>> pOperation = getTable().request( path, SharedAssetCacheType<AssetType>::getKindName(), SharedAssetCacheType<AssetType>::kMemoryTag, bStartLoad );
        // 새 로드를 시작해야 하면 실패, 준비된 로드 작업이나 읽는 중인 로드 작업을 받았으면 적중이다. 빈 경로는 조회가 아니다.
        if ( path.empty() == false )
        {
            if ( bStartLoad )
                getSharedAssetCacheStats<AssetType>().recordMiss();
            else
                getSharedAssetCacheStats<AssetType>().recordHit();
        }
        if ( bStartLoad )
            AssetLoadOperation::startLoad( pOperation, start );
        return SharedAssetHandle<AssetType>{ std::move( pOperation ) };
    }

    template <typename AssetType>
    bool SharedAssetCache<AssetType>::loadIntoTable( string_view path, shared_ptr<const AssetType>& outAsset )
    {
        const ScopedMemoryTag memoryScope{ SharedAssetCacheType<AssetType>::kMemoryTag };
        return getTable().loadAndIntern( path, &SharedAssetCacheType<AssetType>::load, outAsset );
    }

    template <typename AssetType>
    bool SharedAssetCache<AssetType>::reloadShared( string_view path )
    {
        return reloadIn( getTable(), path );
    }

    template <typename AssetType>
    bool SharedAssetCache<AssetType>::reloadIn( SharedAssetTable<AssetType>& table, string_view path )
    {
        const ScopedMemoryTag memoryScope{ SharedAssetCacheType<AssetType>::kMemoryTag }; // 처음 읽을 때와 같은 태그 — 같은 줄에서 센다
        if ( table.reloadShared( path, &SharedAssetCacheType<AssetType>::load ) == false )
            return false;
        (void)table.followRefs(); // 사슬 정리 한 입구 — 다시 읽은 직후(게임 스레드, 틱 밖) 참조를 최신 판으로 옮긴다
        return true;
    }

    template <typename AssetType>
    const WeakInternVersion<const AssetType>* SharedAssetCache<AssetType>::findVersion( const AssetType* pAsset )
    {
        if ( pAsset == nullptr )
            return nullptr;
        // 캐시가 없으면(캐시 없이 지은 객체를 쥔 테스트 · 모듈이 서기 전) 이 캐시에서 온 객체가 아니다 — 따라갈 판이 없다.
        AssetCacheBase* const pCache = SharedAssetCacheLookup::findCache( SharedAssetCacheType<AssetType>::getKindName() );
        return pCache != nullptr ? static_cast<SharedAssetCache<AssetType>*>( pCache )->_pTable->findVersion( pAsset ) : nullptr;
    }

    template <typename AssetType>
    uint32 SharedAssetCache<AssetType>::getReloadCount()
    {
        return getTable().getReloadCount();
    }

    template <typename AssetType>
    const utf8* const SharedAssetCache<AssetType>::kAssetKindName = SharedAssetCacheTraits<AssetType>::kType._name.data();

    template <typename AssetType>
    SharedAssetCache<AssetType>::SharedAssetCache()
        : AssetCacheBase{ CacheTracking::counted( SharedAssetCacheType<AssetType>::getKindName() ) }
        , _pTable{ make_unique<SharedAssetTable<AssetType>>() }
    {
    }

    template <typename AssetType>
    SharedAssetCache<AssetType>::~SharedAssetCache() = default;

    template <typename AssetType>
    const utf8* SharedAssetCache<AssetType>::getAssetKindName() const
    {
        return SharedAssetCacheType<AssetType>::getKindName();
    }

    template <typename AssetType>
    bool SharedAssetCache<AssetType>::isCached( string_view relativePath ) const
    {
        return _pTable->findLive( relativePath ) != nullptr;
    }

    template <typename AssetType>
    ReloadResult SharedAssetCache<AssetType>::reload( const AssetID& assetID )
    {
        // 아무도 쥐지 않으면 다음 acquire 가 새로 읽는다. 읽지 못하면 읽는 함수가 오류를 남기고 옛 판을 지킨다(`SharedAssetTable::reloadShared` 는 새 판을 넣기 전에 멈춘다).
        if ( isCached( assetID.view() ) == false )
            return ReloadResult::NotTracked;
        if ( reloadIn( *_pTable, assetID.view() ) )
            return ReloadResult::Reloaded;
        return isCached( assetID.view() ) ? ReloadResult::Failed : ReloadResult::NotTracked; // 읽는 사이 마지막 사용자가 놓았으면 실패가 아니다
    }

    template <typename AssetType>
    bool SharedAssetCache<AssetType>::reloadComposed( string_view relativePath )
    {
        return isCached( relativePath ) && reloadIn( *_pTable, relativePath );
    }

    template <typename AssetType>
    size_t SharedAssetCache<AssetType>::collectRetiredVersions()
    {
        return _pTable->collectRetired();
    }

    template <typename AssetType>
    size_t SharedAssetCache<AssetType>::getCachedCount() const
    {
        return _pTable->countLive();
    }

    template <typename AssetType>
    void SharedAssetCache<AssetType>::collectMemoryEntries( vector<AssetMemoryEntry>& outListEntry ) const
    {
        // 읽으며 남긴 바이트(객체 + 안쪽 컨테이너)다. 재지 않는 구성(배포본)은 객체 크기만 안다.
        const SharedAssetTable<AssetType>& table = *_pTable;
        table.forEachLive( [&table, &outListEntry]( const string& key, const AssetType& /*asset*/, uint32 referenceCount )
        { outListEntry.push_back( AssetMemoryEntry{ key, MathUtil::max<uint64>( sizeof( AssetType ), table.findLoadedBytes( key ) ), 0, referenceCount } ); } );
    }

    template <typename AssetType>
    void SharedAssetCache<AssetType>::clear()
    {
        _pTable->clear(); // 자기 표를 비운다 — 매니저 종료 때도 불려 서브시스템 칸을 거치지 않는다
        getSharedAssetCacheStats<AssetType>().recordClear();
    }

    template <typename AssetType>
    SharedAssetTable<AssetType>& SharedAssetCache<AssetType>::getTable()
    {
        // 종류 이름이 레지스트리에서 겹치지 않으므로(목록이 거절한다) 그 이름의 캐시는 이 형식이다.
        return *static_cast<SharedAssetCache<AssetType>&>( SharedAssetCacheLookup::getCache( SharedAssetCacheType<AssetType>::getKindName() ) )._pTable;
    }
} // namespace sw

/**
 * @brief 에셋 종류의 정의(@p ... 는 `AssetTypeDef` 값)를 적고 `SharedAssetCache<AssetType>` 을 @p ExportMacro 로 내보내도록 인스턴스화하며 종류를 등록합니다(`SW_ASSET_TYPE`).
 * @details 아래 `SW_SHARED_ASSET_CACHE`(엔진)와 `SW_MODULE_SHARED_ASSET_CACHE`(모듈)의 공통 몫이다 — 직접 쓰지 않는다(캐시의 주인이 서지 않는다).
 */
#define SW_SHARED_ASSET_CACHE_TYPE( id, AssetType, ExportMacro, ... )                                                                                            \
    static_assert( SharedAssetCacheDecl<AssetType>::kValue, "declare the cache in the asset header: SW_DECLARE_SHARED_ASSET_CACHE( <extern macro>, <asset> )" ); \
    template <>                                                                                                                                                  \
    struct SharedAssetCacheTraits<AssetType>                                                                                                                     \
    {                                                                                                                                                            \
        static constexpr AssetTypeDef kType = __VA_ARGS__;                                                                                                       \
    };                                                                                                                                                           \
    template class ExportMacro SharedAssetCache<AssetType>;                                                                                                      \
    SW_ASSET_TYPE( id, SharedAssetCacheTraits<AssetType>::kType )

/**
 * @brief 에셋 종류의 정의를 적고(@p ... 는 `AssetTypeDef` 값) `SharedAssetCache<AssetType>` 을 Engine.dll 에서 내보내도록 인스턴스화해 내장 캐시로 등록하며, 같은 정의로 종류를 등록합니다(`SW_ASSET_TYPE`).
 * @details 인스턴스화하는 .cpp, `namespace sw` 안에 둔다. @p id 는 정적 이름을 만드는 식별자다. 예:
 * @code
 *     SW_SHARED_ASSET_CACHE( Skeleton, Skeleton, Skeleton::kAssetType.withLoader( AssetTypeLoader::of<Skeleton>( MemoryTag::Animation ) ) );
 * @endcode
 */
#define SW_SHARED_ASSET_CACHE( id, AssetType, ... )                   \
    SW_SHARED_ASSET_CACHE_TYPE( id, AssetType, SW_API, __VA_ARGS__ ); \
    SW_BUILT_IN_ASSET_CACHE( id, ::sw::SharedAssetCache<AssetType> )

namespace sw
{
    /**
     * @class SharedAssetCacheSubsystem
     * @brief 모듈 종류의 공유 캐시 하나를 가진 모듈 서브시스템입니다. 기동이 레지스트리에 올리고 종료가 내립니다 — 모듈이 내려가면 캐시도 함께 사라진다.
     * @details 직접 쓰지 말고 `SW_MODULE_SHARED_ASSET_CACHE` 를 쓴다. 언리얼 `UEngineSubsystem` 이 데이터 레지스트리를 갖는 자리다(기억에 의존).
     */
    template <typename AssetType>
    class SharedAssetCacheSubsystem : public Subsystem
    {
    public:
        SharedAssetCacheSubsystem()
            : _cache{}
            , _registration{}
        {
        }

        SubsystemInitResult initializeSubsystem() override
        {
            _registration = SharedAssetCacheLookup::registerModuleCache( _cache, getAssetCacheReloadFunction<SharedAssetCache<AssetType>>() );
            return _registration.isActive() ? SubsystemInitResult::Succeeded : SubsystemInitResult::Failed;
        }
        /** @brief 레지스트리에서 내립니다. 쥔 쪽의 에셋은 그 `shared_ptr` 가 놓을 때까지 산다. */
        void shutdownSubsystem() override { _registration.reset(); }

    private:
        SharedAssetCache<AssetType> _cache;
        Subscription                _registration; ///< 레지스트리 등록(캐시보다 먼저 풀린다 — 나중에 선언)
    };
} // namespace sw
