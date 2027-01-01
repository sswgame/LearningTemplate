#include "pch.h"

#include "Core/Diagnostics/CacheStats.h"
#include "Core/File/FileUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/AssetStreamingQueueSubsystem.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Asset/Cache/SharedAssetCacheSubsystem.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Asset/PreloadJob.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/ContentHash.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Unit/Core/Diagnostics/CacheStatsHandleTestAccess.h"
#include "Unit/Engine/Data/Asset/AssetStreamingQueueSubsystemTestAccess.h"
#include "Unit/Engine/Data/Asset/Cache/SharedAssetRefTestAccess.h"
#include "Unit/Engine/Data/Content/ContentHashCacheSubsystemTestAccess.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"

SW_TEST_FILE_BEGIN( TestSharedAssetCache )

using namespace sw;

// SharedAssetCacheTest — 모듈이 자기 종류를 인스턴스화해 모듈 수명으로 올리는 공유 캐시(`SW_MODULE_SHARED_ASSET_CACHE` 의 몸통)를 테스트 이미지가 같은 길로 세워 본다.

/** @brief 글 한 줄을 그대로 드는 테스트 에셋입니다. 접미사 표 없이 경로 규칙으로만 가른다(표면 종류 표와 같은 모양). */
struct SharedAssetCacheTestAsset
{
    static constexpr AssetTypeDesc kAssetType = AssetTypeDesc::makeDataFile( "SharedAssetCacheTestAsset", AssetTypeDesc::PathRule{ {}, {}, ".sharedcachetest.txt" }, {} );

    string _text;

    [[nodiscard]] static bool load( const AssetID& assetID, SharedAssetCacheTestAsset& outAsset ) { return AssetIO::readTextAsset( assetID, outAsset._text ); }
    /** @brief 글이 곧 함께 읽을 에셋의 경로입니다(미리 읽기만 부른다). */
    void collectReferencedAssetPaths( vector<string>& inoutListPath ) const { inoutListPath.push_back( _text ); }
};

/** @brief 다른 모듈이 올린 종류 자리입니다 — 한 모듈을 내려도 다른 모듈 캐시가 그대로인지 본다. */
struct SharedAssetCacheOtherTestAsset
{
    static constexpr AssetTypeDesc kAssetType = AssetTypeDesc::makeCacheOnly( "SharedAssetCacheOtherTestAsset", {} );

    string _text;

    [[nodiscard]] static bool load( const AssetID& assetID, SharedAssetCacheOtherTestAsset& outAsset ) { return AssetIO::readTextAsset( assetID, outAsset._text ); }
};

SW_TEST_FILE_END()

namespace sw
{
    /** 캐시 등록 줄과 같은 모양이다 — 정의 한 벌이 이름 · 로더를 든다(종류 등록과 모듈 서브시스템 등록은 테스트 이미지에서 하지 않는다). 특수화는 `sw` 에 두므로 에셋은 파일 이름공간으로 부른다. */
    template <>
    struct SharedAssetCacheTraits<sw_testFile_TestSharedAssetCache::SharedAssetCacheTestAsset>
    {
        using Asset = sw_testFile_TestSharedAssetCache::SharedAssetCacheTestAsset;

        static constexpr AssetTypeDesc kType = Asset::kAssetType.withLoader( AssetTypeLoader::with<Asset, &Asset::load>( MemoryTag::Game ) );
    };

    template class SharedAssetCache<sw_testFile_TestSharedAssetCache::SharedAssetCacheTestAsset>;

    template <>
    struct SharedAssetCacheTraits<sw_testFile_TestSharedAssetCache::SharedAssetCacheOtherTestAsset>
    {
        using Asset = sw_testFile_TestSharedAssetCache::SharedAssetCacheOtherTestAsset;

        static constexpr AssetTypeDesc kType = Asset::kAssetType.withLoader( AssetTypeLoader::with<Asset, &Asset::load>( MemoryTag::Game ) );
    };

    template class SharedAssetCache<sw_testFile_TestSharedAssetCache::SharedAssetCacheOtherTestAsset>;
} // namespace sw

SW_TEST_FILE_BEGIN( TestSharedAssetCache )

namespace
{
    /** @brief `SW_MODULE_SHARED_ASSET_CACHE` 가 만드는 자식과 같은 모양입니다(그 매크로는 모듈 서브시스템 등록까지 해 테스트 이미지에서 쓰지 않는다). */
    class SharedAssetCacheTestSubsystem final : public SharedAssetCacheSubsystem<SharedAssetCacheTestAsset>
    {
    public:
        SW_SUBSYSTEM_NAME( "SharedAssetCache.Test", SharedAssetCacheType<SharedAssetCacheTestAsset>::kMemoryTag );
    };

    class SharedAssetCacheOtherTestSubsystem final : public SharedAssetCacheSubsystem<SharedAssetCacheOtherTestAsset>
    {
    public:
        SW_SUBSYSTEM_NAME( "SharedAssetCache.OtherTest", SharedAssetCacheType<SharedAssetCacheOtherTestAsset>::kMemoryTag );
    };

    struct SharedAssetCacheTestUtil
    {
        using Cache      = SharedAssetCache<SharedAssetCacheTestAsset>;
        using OtherCache = SharedAssetCache<SharedAssetCacheOtherTestAsset>;

        /** @brief 모듈 서브시스템처럼 캐시를 세웠다 내립니다. */
        template <typename SubsystemType>
        class ScopedModuleCacheOf
        {
        public:
            ScopedModuleCacheOf()
                : _subsystem{}
            {
                const ScopedMemoryTag memoryScope{ SubsystemType::kSubsystemMemoryTag }; // 범위(`SubsystemCollection`)가 초기화 동안 거는 용도와 같다
                SW_REQUIRE_TRUE( _subsystem.initializeSubsystem() == SubsystemInitResult::Succeeded );
            }
            ~ScopedModuleCacheOf() { _subsystem.shutdownSubsystem(); }

        private:
            SubsystemType _subsystem;
        };
        using ScopedModuleCache      = ScopedModuleCacheOf<SharedAssetCacheTestSubsystem>;
        using ScopedOtherModuleCache = ScopedModuleCacheOf<SharedAssetCacheOtherTestSubsystem>;
    };
} // namespace

/**
 * @brief [SharedAssetCacheTest] 모듈 캐시는 같은 경로에 같은 객체를 주고, 다시 읽으면 스냅숏은 옛 객체를 지키고 참조와 다시 받은 쪽은 새 내용을 보며, 내리면 레지스트리에서 빠지는지 검증
 */
SW_TEST_CASE( SharedAssetCacheTest, ModuleCacheSharesAndReloadReachesHolders )
{
    using Util = SharedAssetCacheTestUtil;
    const test::ScopedScratchDomain domain;
    const string                    id = test::ScopedScratchDomain::makeID( "table.txt" ).str();
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "table.txt" ), "first" ).has_value() );
    {
        const Util::ScopedModuleCache scope;
        AssetCacheBase* const         pCache = engine::EngineScopeUtil::getSubsystem<AssetManager>().getCacheRegistry().findAssetCache( Util::Cache::kAssetTypeName );
        SW_REQUIRE_TRUE( pCache != nullptr );

        const shared_ptr<const SharedAssetCacheTestAsset> held  = Util::Cache::load( id ).snapshot();
        const shared_ptr<const SharedAssetCacheTestAsset> again = Util::Cache::load( id ).snapshot();
        const SharedAssetRef<SharedAssetCacheTestAsset>   ref   = Util::Cache::load( id ); // 멤버로 쥐는 쪽의 모양
        SW_REQUIRE_TRUE( held != nullptr );
        SW_EXPECT_TRUE( held.get() == again.get() );
        SW_EXPECT_TRUE( pCache->isCached( id ) );

        // 파일을 고치고 핫 리로드가 부르는 길(레지스트리의 리로드 함수)로 다시 읽는다.
        SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "table.txt" ), "second" ).has_value() );
        AssetReloadWatch<SharedAssetCacheTestAsset> watch;
        watch.markSeen();
        const uint32 reloadsBefore = watch.getSeenCount();
        SW_REQUIRE_TRUE( Util::Cache::reloadShared( id ) );
        watch.markSeen();
        SW_EXPECT_EQUAL( reloadsBefore + 1, watch.getSeenCount() );
        SW_EXPECT_EQUAL( string( "first" ), held->_text ); // 스냅숏은 옛 객체 그대로
        SW_EXPECT_EQUAL( string( "second" ), ref->_text ); // 참조로 쥔 쪽은 다시 받지 않아도 새 내용을 본다

        // 쓰는 쪽은 횟수가 바뀐 것을 보고 다시 받는다 — 새 내용이다.
        const shared_ptr<const SharedAssetCacheTestAsset> fresh = Util::Cache::load( id ).snapshot();
        SW_REQUIRE_TRUE( fresh != nullptr );
        SW_EXPECT_TRUE( fresh.get() != held.get() );
        SW_EXPECT_EQUAL( string( "second" ), fresh->_text );
    }
    SW_EXPECT_TRUE( engine::EngineScopeUtil::getSubsystem<AssetManager>().getCacheRegistry().findAssetCache( SharedAssetCacheTestUtil::Cache::kAssetTypeName ) == nullptr );
}

/**
 * @brief [SharedAssetCacheTest] 모듈을 내리면 그 모듈이 올린 캐시 항목이 함께 사라지고(쥔 쪽은 옛 값을 그대로 읽는다), 다시 올리면 빈 표에서 새로 읽는지 검증
 * @details 캐시의 수명은 모듈 서브시스템이다(`SharedAssetCacheSubsystem` — 모듈의 자식 범위가 떼일 때 종료 · 소멸). 다시 올린 모듈이 앞 이미지의 항목을 받으면
 *          고친 파일을 보지 못하고, 앞 이미지가 지은 객체(그 모듈 코드의 소멸자)를 쥐게 된다.
 */
SW_TEST_CASE( SharedAssetCacheTest, ModuleUnloadDropsEntriesAndReloadStartsFresh )
{
    using Util = SharedAssetCacheTestUtil;
    const test::ScopedScratchDomain domain;
    const string                    id = test::ScopedScratchDomain::makeID( "module.txt" ).str();
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "module.txt" ), "first" ).has_value() );

    shared_ptr<const SharedAssetCacheTestAsset> held;
    SharedAssetRef<SharedAssetCacheTestAsset>   ref;
    {
        const Util::ScopedModuleCache loaded;
        held = Util::Cache::load( id ).snapshot();
        ref  = Util::Cache::load( id );
        SW_REQUIRE_TRUE( held != nullptr );
        AssetCacheBase* const pCache = engine::EngineScopeUtil::getSubsystem<AssetManager>().getCacheRegistry().findAssetCache( Util::Cache::kAssetTypeName );
        SW_REQUIRE_TRUE( pCache != nullptr );
        SW_EXPECT_TRUE( pCache->isCached( id ) );
    }
    // 내렸다 — 레지스트리에 없고, 쥔 쪽은 표보다 오래 살아 옛 값을 읽는다.
    SW_EXPECT_TRUE( engine::EngineScopeUtil::getSubsystem<AssetManager>().getCacheRegistry().findAssetCache( Util::Cache::kAssetTypeName ) == nullptr );
    SW_EXPECT_EQUAL( string( "first" ), held->_text );
    SW_EXPECT_EQUAL( string( "first" ), ref->_text );

    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "module.txt" ), "second" ).has_value() );
    {
        const Util::ScopedModuleCache reloaded;
        AssetCacheBase* const         pCache = engine::EngineScopeUtil::getSubsystem<AssetManager>().getCacheRegistry().findAssetCache( Util::Cache::kAssetTypeName );
        SW_REQUIRE_TRUE( pCache != nullptr );
        SW_EXPECT_FALSE( pCache->isCached( id ) ); // 앞 이미지의 항목을 이어 받지 않는다
        SW_EXPECT_EQUAL( size_t( 0 ), pCache->getCachedCount() );

        const shared_ptr<const SharedAssetCacheTestAsset> fresh = Util::Cache::load( id ).snapshot();
        SW_REQUIRE_TRUE( fresh != nullptr );
        SW_EXPECT_TRUE( fresh.get() != held.get() );
        SW_EXPECT_EQUAL( string( "second" ), fresh->_text );
        SW_EXPECT_EQUAL( string( "first" ), ref->_text ); // 내린 표의 참조는 새 표의 판을 따라가지 않는다 — 다시 받아야 한다
    }
}

/**
 * @brief [SharedAssetCacheTest] 한 모듈을 내렸다 다시 올려도 다른 모듈이 올린 캐시는 등록 · 항목 · 객체가 그대로이고, 다시 올린 모듈만 빈 표에서 새로 읽는지 검증
 * @details 캐시 등록은 종류 이름 하나씩이라(레지스트리) 한 모듈의 종료가 다른 모듈의 칸을 지우면 그 모듈은 다음 요청에서 멈춘다(`SharedAssetCacheLookup::getCache`).
 */
SW_TEST_CASE( SharedAssetCacheTest, ModuleUnloadLeavesOtherModuleCacheIntact )
{
    using Util = SharedAssetCacheTestUtil;
    const test::ScopedScratchDomain domain;
    const string                    id      = test::ScopedScratchDomain::makeID( "mine.txt" ).str();
    const string                    otherID = test::ScopedScratchDomain::makeID( "other.txt" ).str();
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "mine.txt" ), "first" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "other.txt" ), "other" ).has_value() );

    const AssetManager::CacheRegistry&                     cacheRegistry = engine::EngineScopeUtil::getSubsystem<AssetManager>().getCacheRegistry();
    const Util::ScopedOtherModuleCache                     otherModule;
    const shared_ptr<const SharedAssetCacheOtherTestAsset> otherHeld = Util::OtherCache::load( otherID ).snapshot();
    SW_REQUIRE_TRUE( otherHeld != nullptr );
    AssetCacheBase* const pOtherCache = cacheRegistry.findAssetCache( Util::OtherCache::kAssetTypeName );
    SW_REQUIRE_TRUE( pOtherCache != nullptr );

    shared_ptr<const SharedAssetCacheTestAsset> held;
    {
        const Util::ScopedModuleCache module;
        held = Util::Cache::load( id ).snapshot();
        SW_REQUIRE_TRUE( held != nullptr );
    }
    // 내린 모듈만 빠지고 다른 모듈의 캐시는 같은 칸 · 같은 항목이다.
    SW_EXPECT_TRUE( cacheRegistry.findAssetCache( Util::Cache::kAssetTypeName ) == nullptr );
    SW_EXPECT_TRUE( cacheRegistry.findAssetCache( Util::OtherCache::kAssetTypeName ) == pOtherCache );
    SW_EXPECT_TRUE( pOtherCache->isCached( otherID ) );
    SW_EXPECT_EQUAL( size_t( 1 ), pOtherCache->getCachedCount() );
    SW_EXPECT_TRUE( cacheRegistry.findReloadFunction( pOtherCache ) != nullptr ); // 핫 리로드 칸도 남는다
    SW_EXPECT_TRUE( Util::OtherCache::load( otherID ).snapshot().get() == otherHeld.get() );

    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "mine.txt" ), "second" ).has_value() );
    {
        const Util::ScopedModuleCache reloaded;
        AssetCacheBase* const         pCache = cacheRegistry.findAssetCache( Util::Cache::kAssetTypeName );
        SW_REQUIRE_TRUE( pCache != nullptr );
        SW_EXPECT_FALSE( pCache->isCached( id ) );
        const shared_ptr<const SharedAssetCacheTestAsset> fresh = Util::Cache::load( id ).snapshot();
        SW_REQUIRE_TRUE( fresh != nullptr );
        SW_EXPECT_EQUAL( string( "second" ), fresh->_text );
        SW_EXPECT_TRUE( Util::OtherCache::load( otherID ).snapshot().get() == otherHeld.get() ); // 다시 올려도 다른 모듈 항목을 건드리지 않는다
    }
    SW_EXPECT_TRUE( cacheRegistry.findAssetCache( Util::OtherCache::kAssetTypeName ) == pOtherCache );
}

/**
 * @brief [SharedAssetCacheTest] 다시 읽기 감시는 받은 뒤에는 낡지 않고, 다시 읽히면 `isStale` 이 알리며(적지 않는다) `takeChanged` 는 다시 읽기마다 한 번만 참인지 검증
 */
SW_TEST_CASE( SharedAssetCacheTest, ReloadWatchReportsEachReloadOnce )
{
    using Util = SharedAssetCacheTestUtil;
    const test::ScopedScratchDomain domain;
    const string                    id = test::ScopedScratchDomain::makeID( "watched.txt" ).str();
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "watched.txt" ), "first" ).has_value() );
    const Util::ScopedModuleCache                     scope;
    const shared_ptr<const SharedAssetCacheTestAsset> held = Util::Cache::load( id ).snapshot();
    SW_REQUIRE_TRUE( held != nullptr );

    AssetReloadWatch<SharedAssetCacheTestAsset> watch;
    watch.markSeen();
    SW_EXPECT_FALSE( watch.isStale() );
    SW_EXPECT_FALSE( watch.takeChanged() );

    SW_REQUIRE_TRUE( Util::Cache::reloadShared( id ) );
    SW_EXPECT_TRUE( watch.isStale() );
    SW_EXPECT_TRUE( watch.isStale() ); // 묻기만 해서는 적지 않는다
    SW_EXPECT_TRUE( watch.takeChanged() );
    SW_EXPECT_FALSE( watch.takeChanged() );
    SW_EXPECT_FALSE( watch.isStale() );

    // 다른 종류의 다시 읽기는 판만 올린다 — 이 종류의 감시는 낡지 않는다.
    const string otherID = test::ScopedScratchDomain::makeID( "unwatched.txt" ).str();
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "unwatched.txt" ), "other" ).has_value() );
    const Util::ScopedOtherModuleCache                     otherScope;
    const shared_ptr<const SharedAssetCacheOtherTestAsset> otherHeld = Util::OtherCache::load( otherID ).snapshot();
    SW_REQUIRE_TRUE( otherHeld != nullptr );
    SW_REQUIRE_TRUE( Util::OtherCache::reloadShared( otherID ) );
    SW_EXPECT_FALSE( watch.isStale() );
    SW_EXPECT_FALSE( watch.takeChanged() );
}

/** @brief [SharedAssetRefTest] 산 에셋을 같이 쥔 참조는 건 쪽이 놓은 뒤에도 살려 두고 다시 읽기를 따라간다 — 캐시에서 오지 않은 값은 빌린다 */
SW_TEST_CASE( SharedAssetRefTest, SharedLiveAssetOutlivesItsFirstHolder )
{
    using Util = SharedAssetCacheTestUtil;
    const test::ScopedScratchDomain domain;
    const string                    id = test::ScopedScratchDomain::makeID( "live.txt" ).str();
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "live.txt" ), "first" ).has_value() );

    const Util::ScopedModuleCache             scope;
    SharedAssetRef<SharedAssetCacheTestAsset> bound = Util::Cache::load( id ); // 게임 범위가 쥔 쪽
    SW_REQUIRE_TRUE( bound != nullptr );
    const SharedAssetRef<SharedAssetCacheTestAsset> shared = SharedAssetRef<SharedAssetCacheTestAsset>::shareLive( bound.get() );
    bound.reset();
    SW_EXPECT_EQUAL( string( "first" ), shared->_text );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "live.txt" ), "second" ).has_value() );
    SW_REQUIRE_TRUE( Util::Cache::reloadShared( id ) ); // 쥔 쪽이 남아 있어 다시 읽는다
    SW_EXPECT_EQUAL( string( "second" ), shared->_text );

    const SharedAssetCacheTestAsset                 local{};
    const SharedAssetRef<SharedAssetCacheTestAsset> foreign = SharedAssetRef<SharedAssetCacheTestAsset>::shareLive( &local );
    SW_EXPECT_TRUE( foreign.get() == &local );
    SW_EXPECT_TRUE( SharedAssetRef<SharedAssetCacheTestAsset>::shareLive( nullptr ) == nullptr );
}

/**
 * @brief [SharedAssetCacheTest] 쥐어 두는 입구(`loadRetained`)는 쥔 쪽이 모두 놓아도 값을 남겨 파일이 그대로면 다시 읽지 않고, 파일이 바뀌면 놓고 새로 읽는지 검증
 * @details 게임 인스턴스가 다시 설 때마다 같은 카탈로그를 읽고 검사하던 자리다(약한 입구 `load` 는 마지막 사용자가 놓으면 값을 버린다).
 *          "다시 읽지 않았다" 는 같은 객체와 실패(miss) 수로 본다.
 */
SW_TEST_CASE( SharedAssetCacheTest, RetainedValueSurvivesReleaseUntilTheFileChanges )
{
    using Util = SharedAssetCacheTestUtil;
    const test::ScopedScratchDomain domain;
    const string                    id = test::ScopedScratchDomain::makeID( "retained.txt" ).str();
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "retained.txt" ), "first" ).has_value() );

    const Util::ScopedModuleCache scope;
    AssetCacheBase* const         pCache = engine::EngineScopeUtil::getSubsystem<AssetManager>().getCacheRegistry().findAssetCache( Util::Cache::kAssetTypeName );
    SW_REQUIRE_TRUE( pCache != nullptr );
    const CacheStatsCounters* const pStats = CacheStatsHandleTestAccess::getCounters( CacheStats::getOrCreate( Util::Cache::kAssetTypeName ) );
    SW_REQUIRE_TRUE( pStats != nullptr );

    // 받았다 놓는다 — 게임 인스턴스 하나가 섰다 내려간 것과 같다.
    const SharedAssetCacheTestAsset* pFirst = nullptr;
    {
        const SharedAssetRef<SharedAssetCacheTestAsset> ref = Util::Cache::loadRetained( id );
        SW_REQUIRE_TRUE( ref != nullptr );
        SW_EXPECT_EQUAL( string( "first" ), ref->_text );
        pFirst = ref.get();
    }
    SW_EXPECT_TRUE( pCache->isCached( id ) ); // 캐시가 쥐고 있다
    vector<AssetMemoryEntry> listEntry;
    pCache->collectMemoryEntries( listEntry );
    SW_REQUIRE_EQUAL( size_t( 1 ), listEntry.size() );
    SW_EXPECT_EQUAL( 0u, listEntry[0]._referenceCount ); // 캐시 자신의 몫은 쥔 쪽으로 세지 않는다
    const uint64 missCount = pStats->getMissCount();

    // 파일이 그대로면 쥐어 둔 객체를 준다.
    {
        const SharedAssetRef<SharedAssetCacheTestAsset> ref = Util::Cache::loadRetained( id );
        SW_REQUIRE_TRUE( ref != nullptr );
        SW_EXPECT_TRUE( ref.get() == pFirst );
    }
    SW_EXPECT_EQUAL( missCount, pStats->getMissCount() );

    // 파일이 바뀌면 놓고 새로 읽는다.
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "retained.txt" ), "second" ).has_value() );
    {
        const SharedAssetRef<SharedAssetCacheTestAsset> ref = Util::Cache::loadRetained( id );
        SW_REQUIRE_TRUE( ref != nullptr );
        SW_EXPECT_EQUAL( string( "second" ), ref->_text );
    }
    SW_EXPECT_EQUAL( missCount + 1, pStats->getMissCount() );

    // 낡았을 수 있다는 알림(다시 읽기 · 도메인 떼기 · 합성 문맥 바뀜)은 쥐어 둔 값을 놓는다.
    pCache->dropRetention();
    SW_EXPECT_FALSE( pCache->isCached( id ) );
}

/**
 * @brief [SharedAssetCacheTest] 쥐어 두는 입구로 미리 읽은 값은 다음 요청의 대조가 파일을 다시 열지 않는다
 * @details 해시 캐시는 쓴 지 얼마 안 된 파일을 담지 않으므로 쓰기 시각을 한 시간 전으로 돌린다. 변이: 새로 읽은 자리에서 대조하지 않으면 두 번째 요청이 파일을 해시한다(플레이 프레임의 동기 읽기였다).
 */
SW_TEST_CASE( SharedAssetCacheTest, RetainedValueIsCheckedWhenItIsRead )
{
    using Util = SharedAssetCacheTestUtil;
    const test::ScopedScratchDomain domain;
    const string                    id   = test::ScopedScratchDomain::makeID( "retained_old.txt" ).str();
    const AbsolutePath              path = domain.makeDiskPath( "retained_old.txt" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, "first" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::setFileWriteTime( path, FileUtil::getCurrentFileWriteTime() - 3600 * FileUtil::kFileTimeTicksPerSecond ).has_value() );

    const Util::ScopedModuleCache    scope;
    const ContentHashCacheSubsystem& hashCache = engine::EngineScopeUtil::getSubsystem<ContentHashCacheSubsystem>();
    SW_REQUIRE_TRUE( Util::Cache::loadRetained( id ) != nullptr );
    const uint64 hashedByteCount = ContentHashCacheSubsystemTestAccess::getHashedByteCount( hashCache );
    SW_EXPECT_TRUE( Util::Cache::loadRetained( id ) != nullptr );
    SW_EXPECT_EQUAL( hashedByteCount, ContentHashCacheSubsystemTestAccess::getHashedByteCount( hashCache ) );
}

/**
 * @brief [SharedAssetCacheTest] 고정을 켠 미리 읽기는 공유 에셋과 그것이 가리키는 에셋까지 읽어 붙들고(서로 가리켜도 끝난다), 약한 고정을 넘기면 세트가 사라져도 남으며, 놓으면 사라지는지 검증
 * @details 예전에는 공유 캐시가 고정을 내주지 않아 미리 읽기가 바이트만 읽고 버렸고, 첫 스폰이 게임 스레드에서 다시 읽었다. 다른 종류의 경로는 이 캐시가 받지 않는다.
 */
SW_TEST_CASE( SharedAssetCacheTest, PreloadPinsAssetAndWhatItReferences )
{
    using Util = SharedAssetCacheTestUtil;
    const test::ScopedScratchDomain domain;
    const string                    first  = test::ScopedScratchDomain::makeID( "a.sharedcachetest.txt" ).str();
    const string                    second = test::ScopedScratchDomain::makeID( "b.sharedcachetest.txt" ).str();
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "a.sharedcachetest.txt" ), second ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "b.sharedcachetest.txt" ), first ).has_value() );

    const Util::ScopedModuleCache scope;
    AssetManager&                 assetManager = engine::EngineScopeUtil::getSubsystem<AssetManager>();
    AssetCacheBase* const         pCache       = assetManager.getCacheRegistry().findAssetCache( Util::Cache::kAssetTypeName );
    SW_REQUIRE_TRUE( pCache != nullptr );
    SW_EXPECT_TRUE( pCache->pinAsset( test::ScopedScratchDomain::makeID( "table.txt" ).str() )._token == nullptr );

    AssetStreamingQueueSubsystem queue;
    unique_ptr<AssetPinSet>      pHold;
    {
        PreloadJob preload{ vector<string>{ first }, Priority::Normal, 4 };
        preload.enablePinning( assetManager, uint64{ 1 } << 20 );
        SW_REQUIRE_TRUE( test::TestRunner::waitUntil( [&]()
        {
            preload.update( queue );
            queue.update();
            return preload.isComplete();
        } ) );
        SW_EXPECT_TRUE( pCache->isCached( first ) );
        SW_EXPECT_TRUE( pCache->isCached( second ) ); // 목록에는 없었다 — 첫 에셋이 가리킨다
        pHold = preload.takeWeakPins();
        SW_REQUIRE_TRUE( pHold != nullptr );
        SW_EXPECT_TRUE( preload.takeWeakPins() == nullptr );
    }
    SW_EXPECT_TRUE( pCache->isCached( first ) );
    SW_EXPECT_TRUE( pCache->isCached( second ) );
    pHold.reset();
    // 로드 작업을 돌린 워커가 자기 몫을 놓는 순간은 정해져 있지 않다 — 사라질 때까지 기다린다.
    SW_EXPECT_TRUE( test::TestRunner::waitUntil( [&]()
    { return pCache->isCached( first ) == false && pCache->isCached( second ) == false; } ) );
    AssetStreamingQueueSubsystemTestAccess::shutdown( queue );
}

/** @brief [SharedAssetRefTest] 빌린 참조의 스냅숏은 빌린 값을 가리킨다(소유하지 않는다) — 비어 있으면 스냅숏을 쥐는 워커 일감이 null 을 읽었다 */
SW_TEST_CASE( SharedAssetRefTest, BorrowedSnapshotPointsAtTheBorrowedValue )
{
    const int32                       value = 7;
    const sw::SharedAssetRef<int32>   ref   = sw::SharedAssetRefTestAccess::borrow( &value );
    const sw::shared_ptr<const int32> held  = ref.snapshot();
    SW_REQUIRE_TRUE( held != nullptr );
    SW_EXPECT_EQUAL( &value, held.get() );
    SW_EXPECT_EQUAL( 0L, held.use_count() ); // 소유권 없는 별칭이다
}

/** @brief [SharedAssetRefTest] 결함: 캐시에서 오지 않은 값을 소유한 참조의 스냅숏이 소유하지 않는 별칭이라, 참조를 놓으면 스냅숏을 쥔 워커 일감이 지워진 값을 읽었다 */
SW_TEST_CASE( SharedAssetRefTest, OwnedSnapshotOutlivesTheReference )
{
    sw::SharedAssetRef<int32>         ref{ sw::make_shared<int32>( 7 ), nullptr };
    const sw::shared_ptr<const int32> held = ref.snapshot();
    SW_EXPECT_EQUAL( 2L, held.use_count() );
    ref.reset();
    SW_REQUIRE_EQUAL( 1L, held.use_count() );
    SW_EXPECT_EQUAL( 7, *held );
}

SW_TEST_FILE_END()
