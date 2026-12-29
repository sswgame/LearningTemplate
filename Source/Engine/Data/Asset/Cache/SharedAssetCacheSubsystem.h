/**
 * @file SharedAssetCacheSubsystem.h
 * @brief `SharedAssetCache` 의 멤버 정의입니다. 에셋 종류를 명시적으로 인스턴스화하는 .cpp 만 포함합니다(Engine · GameFramework · 키트 · 게임).
 * @details 그 .cpp 는 이 헤더를 포함하고 `SW_SHARED_ASSET_CACHE( id, 에셋, 정의 );`(Engine) 또는
 *          `SW_MODULE_SHARED_ASSET_CACHE( id, 에셋, 내보내기 매크로, 정의 );`(모듈, `Engine/System/Module/ModuleSharedAssetCacheMacros.h`) 한 줄로(`namespace sw` 안) 종류 정의 · 명시적 인스턴스화 ·
 *          캐시 레지스트리 등록 · 종류 등록(`SW_ASSET_TYPE`)을 함께 합니다. 정의는 `AssetTypeDesc` 값이고 로더(`AssetTypeLoader`)가 읽는 함수 · 메모리 태그를 든다 —
 *          캐시가 따로 적는 특성 표는 없다. 정의의 이름이 레지스트리의 종류 이름이다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Diagnostics/CacheStats.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Subsystem/Subsystem.h"

#include "Engine/Data/Asset/Cache/AssetLoadTable.h"
#include "Engine/Data/Asset/Cache/BuiltInAssetCacheRegistration.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Asset/Cache/SharedAssetLoadOperation.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Content/AssetReadTrace.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Serializer/ReloadResult.h"

namespace sw
{
    /**
     * @struct SharedAssetCacheType
     * @brief 캐시 등록 줄이 특수화한 정의(`SharedAssetCacheTraits<에셋>::kType`)에서 캐시가 쓰는 값을 꺼냅니다. 로더 없는 정의는 컴파일 오류다.
     */
    template <typename AssetType>
    struct SharedAssetCacheType
    {
        static constexpr const AssetTypeDesc& kDef = SharedAssetCacheTraits<AssetType>::kType;
        static_assert( kDef._loader._pLoadInto != nullptr, "a shared asset cache needs a loader in its asset type definition (AssetTypeLoader::of / with)" );
        // 캐시의 종류 이름(`SharedAssetCache::kAssetTypeName`)은 헤더의 정의에서 나오므로 등록 줄이 이름을 따로 적으면 레지스트리 이름과 종류 표 이름이 갈린다.
        static_assert( kDef._name == AssetType::kAssetType._name, "register the asset header's kAssetType (AssetType::kAssetType.withLoader( ... ))" );
        // 로더는 형식을 지운 함수라(`void*`) 등록 줄의 로더 형식이 캐시 형식과 다르면 `load` 가 다른 형식으로 던진다 — 이름 일치만으로는 막지 못한다.
        static_assert( kDef._loader.canLoad<AssetType>(), "the loader reads another type than the cache (AssetTypeLoader::of<AssetType> / with<AssetType, ...>)" );

        static constexpr MemoryTag kMemoryTag = kDef._loader._memoryTag;

        /** @brief 정의의 로더로 @p outAsset 에 읽습니다. 읽지 못하면 로더가 오류를 남기고 false 입니다. */
        [[nodiscard]] static bool load( const AssetID& assetID, AssetType& outAsset ) { return kDef._loader._pLoadInto( assetID, &outAsset ); }
    };

    /**
     * @struct SharedAssetCache::RetainedTable
     * @brief 캐시가 쥐어 둔 값(`loadRetained`)과 그 값을 읽으며 기댄 파일입니다. 열쇠는 표의 열쇠다.
     * @details 잠금은 잎이다 — 쥔 채로 읽거나(파일 대조 · 로드) 값을 놓지 않는다(마지막 참조면 소멸자가 값 표를 잠근다).
     */
    template <typename AssetType>
    struct SharedAssetCache<AssetType>::RetainedTable
    {
        /** @brief 쥔 값 하나입니다. */
        struct Entry
        {
            shared_ptr<const AssetType> _pAsset{};
            AssetReadDigest             _digest{}; ///< 이 값을 읽으며 기댄 파일
        };

        /** @brief @p key 의 칸을 떼어 돌려줍니다. 없으면 빈 칸입니다. */
        [[nodiscard]] Entry take( const string& key )
        {
            Entry              taken;
            scoped_lock<mutex> lock{ _mutex };
            const auto         it = _mapKeyToEntry.find( key );
            if ( it != _mapKeyToEntry.end() )
            {
                taken = std::move( it->second );
                _mapKeyToEntry.erase( it );
            }
            return taken;
        }

        /** @brief @p key 에 쥔 값이 @p pAsset 이면 그 값이 기댄 파일입니다. 쥐지 않았거나 다른 값이면 없음입니다. */
        [[nodiscard]] optional<AssetReadDigest> findDigest( const string& key, const AssetType* pAsset ) const
        {
            scoped_lock<mutex> lock{ _mutex };
            const auto         it = _mapKeyToEntry.find( key );
            if ( it == _mapKeyToEntry.end() || it->second._pAsset.get() != pAsset )
                return nullopt;
            return it->second._digest;
        }

        /** @brief @p key 에 @p entry 를 쥡니다. 밀려난 값은 잠금 밖에서 놓입니다. */
        void assign( const string& key, Entry entry )
        {
            scoped_lock<mutex> lock{ _mutex };
            std::swap( _mapKeyToEntry[key], entry );
        }

        /** @brief 쥔 값을 모두 놓습니다(잠금 밖에서). */
        void clear()
        {
            unordered_map<string, Entry> mapReleased;
            scoped_lock<mutex>           lock{ _mutex };
            mapReleased    = std::move( _mapKeyToEntry );
            _mapKeyToEntry = unordered_map<string, Entry>{};
        }

    private:
        mutable mutex                               _mutex;
        unordered_map<string, Entry> _mapKeyToEntry SW_GUARDED_BY( _mutex );
    };

    template <typename AssetType>
    SharedAssetHandle<AssetType> SharedAssetCache<AssetType>::request( string_view path )
    {
        // 완료가 다른 스레드에서 와서 이 읽기가 기댄 파일을 기록이 받지 못한다(`AssetIO::readBinaryAssetAsync` 와 같은 까닭).
        AssetReadTrace::recordUntracked();
        return requestWith( path, TaskExecutionThread::Worker );
    }

    template <typename AssetType>
    SharedAssetRef<AssetType> SharedAssetCache<AssetType>::load( string_view path )
    {
        const bool                  bRecording = AssetReadTrace::isRecording();
        AssetReadDigest             readDigest;
        shared_ptr<const AssetType> pAsset;
        if ( bRecording )
            pAsset = loadRecorded( path, readDigest );
        else
            pAsset = requestWith( path, TaskExecutionThread::CallingThread ).wait();
        // 기록 중에 읽지 않고 받은 값(적중)은 기록에 남는 것이 없다. 쥐어 둔 값이면 그 값이 기댄 파일을 다시 적고, 아니면 이 기록은 대조할 수 없다.
        const bool bAcquiredWhileRecording = bRecording && pAsset != nullptr;
        if ( bAcquiredWhileRecording && readDigest.empty() )
        {
            const SharedAssetCache&         cache          = toSharedCache( SharedAssetCacheLookup::getCache( kAssetTypeName ) );
            const optional<AssetReadDigest> retainedDigest = cache._pRetained->findDigest( SharedAssetLoadPolicy<AssetType>::makeKey( path ), pAsset.get() );
            if ( retainedDigest.has_value() )
                AssetReadTrace::replay( *retainedDigest );
            else
                AssetReadTrace::recordUntracked();
        }
        const WeakInternVersion<const AssetType>* const pVersion = findVersion( pAsset.get() );
        return SharedAssetRef<AssetType>{ std::move( pAsset ), pVersion };
    }

    template <typename AssetType>
    SharedAssetRef<AssetType> SharedAssetCache<AssetType>::loadRetained( string_view path )
    {
        const ScopedMemoryTag memoryScope{ SharedAssetCacheType<AssetType>::kMemoryTag }; // 쥔 값의 칸 · 지문도 이 캐시의 용도로 센다
        SharedAssetCacheLookup::ensureMainThread();                                       // 아래 `take` → `assign` 사이가 원자적이지 않다
        RetainedTable& retained = *toSharedCache( SharedAssetCacheLookup::getCache( kAssetTypeName ) )._pRetained;
        const string   key      = SharedAssetLoadPolicy<AssetType>::makeKey( path );
        // 쥔 값이 낡았으면 요청 전에 놓는다 — 아무도 쥐지 않으면 표에서 사라져 아래 요청이 새로 읽는다. 그대로면 요청이 끝날 때까지 쥐어 적중하게 한다.
        typename RetainedTable::Entry kept = retained.take( key );
        if ( kept._pAsset != nullptr && kept._digest.isCurrent() == false )
            kept = typename RetainedTable::Entry{};
        AssetReadDigest             readDigest;
        shared_ptr<const AssetType> pAsset = loadRecorded( path, readDigest );
        if ( pAsset != nullptr && readDigest.empty() == false )
        {
            // 이 자리에서 읽었다 — 읽은 파일은 바깥 기록에도 이미 적혔다.
            retained.assign( key, typename RetainedTable::Entry{ pAsset, std::move( readDigest ) } );
        }
        else if ( pAsset != nullptr && pAsset == kept._pAsset )
        {
            AssetReadTrace::replay( kept._digest ); // 쥐어 둔 값을 그대로 받았다 — 바깥 기록은 그 값이 기댄 파일을 그대로 안다
            retained.assign( key, std::move( kept ) );
        }
        else if ( pAsset != nullptr )
        {
            AssetReadTrace::recordUntracked(); // 남이 쥔 값이다 — 기댄 파일을 모른다
        }
        const WeakInternVersion<const AssetType>* const pVersion = findVersion( pAsset.get() );
        return SharedAssetRef<AssetType>{ std::move( pAsset ), pVersion };
    }

    template <typename AssetType>
    shared_ptr<const AssetType> SharedAssetCache<AssetType>::loadRecorded( string_view path, AssetReadDigest& outReadDigest )
    {
        AssetReadTrace              trace;
        shared_ptr<const AssetType> pAsset = requestWith( path, TaskExecutionThread::CallingThread ).wait();
        outReadDigest                      = trace.makeDigest();
        return pAsset;
    }

    template <typename AssetType>
    SharedAssetHandle<AssetType> SharedAssetCache<AssetType>::requestWith( string_view path, TaskExecutionThread placement )
    {
        SharedAssetCache& cache = toSharedCache( SharedAssetCacheLookup::getCache( kAssetTypeName ) );
        return SharedAssetHandle<AssetType>{ cache._pTable->request( path, placement, cache.getCacheStats(), kAssetTypeName, SharedAssetCacheType<AssetType>::kMemoryTag ) };
    }

    template <typename AssetType>
    bool SharedAssetCache<AssetType>::loadIntoTable( string_view path, shared_ptr<const AssetType>& outAsset )
    {
        // 태그는 표가 연다(`AssetLoadTable` 생성자의 용도 — 이 캐시의 로더 태그).
        return toSharedCache( SharedAssetCacheLookup::getCache( kAssetTypeName ) )._pTable->loadAndIntern( path, &SharedAssetCacheType<AssetType>::load, outAsset );
    }

    template <typename AssetType>
    bool SharedAssetCache<AssetType>::reloadShared( string_view path )
    {
        return reloadIn( *toSharedCache( SharedAssetCacheLookup::getCache( kAssetTypeName ) )._pTable, path );
    }

    template <typename AssetType>
    bool SharedAssetCache<AssetType>::reloadIn( Table& table, string_view path )
    {
        if ( table.reloadShared( path, &SharedAssetCacheType<AssetType>::load ) == false )
            return false;
        SharedAssetCacheLookup::advanceReloadEpoch(); // 표의 횟수가 오른 뒤다 — 새 판을 본 감시가 새 횟수를 본다
        (void)table.followRefs();                     // 사슬 정리 한 입구 — 다시 읽은 직후(게임 스레드, 틱 밖) 참조를 최신 판으로 옮긴다
        return true;
    }

    template <typename AssetType>
    const WeakInternVersion<const AssetType>* SharedAssetCache<AssetType>::findVersion( const AssetType* pAsset )
    {
        if ( pAsset == nullptr )
            return nullptr;
        // 캐시가 없으면(캐시 없이 지은 객체를 쥔 테스트 · 모듈이 서기 전) 이 캐시에서 온 객체가 아니다 — 따라갈 판이 없다.
        AssetCacheBase* const pCache = SharedAssetCacheLookup::findCache( kAssetTypeName );
        return pCache != nullptr ? toSharedCache( *pCache )._pTable->findVersion( pAsset ) : nullptr;
    }

    template <typename AssetType>
    uint32 SharedAssetCache<AssetType>::getReloadCount()
    {
        return toSharedCache( SharedAssetCacheLookup::getCache( kAssetTypeName ) )._pTable->getReloadCount();
    }

    template <typename AssetType>
    SharedAssetCache<AssetType>::SharedAssetCache()
        : AssetCacheBase{ AssetCacheBase::Tracking::counted( kAssetTypeName ) }
        , _pTable{ make_unique<Table>( SharedAssetCacheType<AssetType>::kMemoryTag ) }
        , _pRetained{ make_unique<RetainedTable>() }
    {
    }

    template <typename AssetType>
    SharedAssetCache<AssetType>::~SharedAssetCache() = default;

    template <typename AssetType>
    bool SharedAssetCache<AssetType>::isCached( string_view relativePath ) const
    {
        return _pTable->findLive( relativePath ) != nullptr;
    }

    template <typename AssetType>
    ReloadResult SharedAssetCache<AssetType>::reload( const AssetID& assetID )
    {
        // 아무도 쥐지 않으면 다음 load 가 새로 읽는다. 읽지 못하면 읽는 함수가 오류를 남기고 옛 판을 지킨다(`AssetLoadTable::reloadShared` 는 새 판을 넣기 전에 멈춘다).
        if ( isCached( assetID.view() ) == false )
            return ReloadResult::NotTracked;
        if ( reloadIn( *_pTable, assetID.view() ) )
            return ReloadResult::Reloaded;
        return isCached( assetID.view() ) ? ReloadResult::Failed : ReloadResult::NotTracked; // 읽는 사이 마지막 사용자가 놓았으면 실패가 아니다
    }

    template <typename AssetType>
    bool SharedAssetCache<AssetType>::reloadComposed( string_view relativePath )
    {
        return reload( AssetID{ relativePath } ) == ReloadResult::Reloaded; // 핫 리로드와 본문이 같다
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
        const Table& table = *_pTable;
        table.forEachLive( [&table, &outListEntry]( const string& key, const AssetType& /*asset*/, uint32 referenceCount )
        { outListEntry.push_back( AssetMemoryEntry{ key, MathUtil::max<uint64>( sizeof( AssetType ), table.findLoadedBytes( key ) ), 0, referenceCount } ); } );
    }

    template <typename AssetType>
    void SharedAssetCache<AssetType>::clear()
    {
        _pRetained->clear();
        _pTable->clear(); // 자기 표를 비운다 — 매니저 종료 때도 불려 서브시스템 칸을 거치지 않는다
        getCacheStats().recordClear();
    }

    template <typename AssetType>
    void SharedAssetCache<AssetType>::dropRetention()
    {
        _pRetained->clear();
    }

    /**
     * @brief 에셋 종류의 정의(@p ... 는 `AssetTypeDesc` 값)를 적고 `SharedAssetCache<AssetType>` 을 @p ExportMacro 로 내보내도록 인스턴스화하며 종류를 등록합니다(`SW_ASSET_TYPE`).
     * @details 아래 `SW_SHARED_ASSET_CACHE`(엔진)와 `SW_MODULE_SHARED_ASSET_CACHE`(모듈)의 공통 몫이다 — 직접 쓰지 않는다(캐시의 주인이 서지 않는다).
     */
#define SW_SHARED_ASSET_CACHE_TYPE( id, AssetType, ExportMacro, ... )                                                                                                       \
    static_assert( SharedAssetCacheDeclarationInfo<AssetType>::kValue, "declare the cache in the asset header: SW_DECLARE_SHARED_ASSET_CACHE( <extern macro>, <asset> )" ); \
    template <>                                                                                                                                                             \
    struct SharedAssetCacheTraits<AssetType>                                                                                                                                \
    {                                                                                                                                                                       \
        static constexpr AssetTypeDesc kType = __VA_ARGS__;                                                                                                                 \
    };                                                                                                                                                                      \
    template class ExportMacro SharedAssetCache<AssetType>;                                                                                                                 \
    SW_ASSET_TYPE( id, SharedAssetCacheTraits<AssetType>::kType )

    /**
     * @brief 에셋 종류의 정의를 적고(@p ... 는 `AssetTypeDesc` 값) `SharedAssetCache<AssetType>` 을 Engine.dll 에서 내보내도록 인스턴스화해 내장 캐시로 등록하며, 같은 정의로 종류를 등록합니다(`SW_ASSET_TYPE`).
     * @details 인스턴스화하는 .cpp, `namespace sw` 안에 둔다. @p id 는 정적 이름을 만드는 식별자다. 예:
     * @code
     *     SW_SHARED_ASSET_CACHE( Skeleton, Skeleton, Skeleton::kAssetType.withLoader( AssetTypeLoader::of<Skeleton>( MemoryTag::Animation ) ) );
     * @endcode
     */
#define SW_SHARED_ASSET_CACHE( id, AssetType, ... )                   \
    SW_SHARED_ASSET_CACHE_TYPE( id, AssetType, SW_API, __VA_ARGS__ ); \
    SW_BUILT_IN_ASSET_CACHE( id, ::sw::SharedAssetCache<AssetType> )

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
            _registration = SharedAssetCacheLookup::registerModuleCache( _cache, AssetCacheRegistrationUtil::getReloadFunction<SharedAssetCache<AssetType>>() );
            return _registration.isActive() ? SubsystemInitResult::Succeeded : SubsystemInitResult::Failed;
        }
        /** @brief 레지스트리에서 내립니다. 쥔 쪽의 에셋은 그 `shared_ptr` 가 놓을 때까지 산다. */
        void shutdownSubsystem() override { _registration.reset(); }

    private:
        SharedAssetCache<AssetType> _cache;
        Subscription                _registration; ///< 레지스트리 등록(캐시보다 먼저 풀린다 — 나중에 선언)
    };
} // namespace sw
