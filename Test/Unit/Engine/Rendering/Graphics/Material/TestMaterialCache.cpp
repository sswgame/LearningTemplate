// MaterialCacheTest: 머티리얼 캐시의 키가 한 곳(`AssetIndex::toCacheKey`)을 지나는지(nogpu, `acquire` 는 초기화하지 않는다).
#include "pch.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedAssetIndex.h"

SW_TEST_FILE_BEGIN( TestMaterialCache )

using namespace sw;

/**
 * @brief [MaterialCacheTest] 다른 철자와 GUID 참조 글로 받아도 한 칸의 같은 객체인지 검증(A-20 — 요청 글이 키이면 두 벌 올랐다)
 */
SW_TEST_CASE( MaterialCacheTest, SpellingsAndGUIDReferencesShareOneEntry )
{
    const AssetGUID            guid     = *AssetGUID::tryParse( "0000000000000000000000000000a020" );
    const string               assetID  = "engine/test/a20/new.material.xml";
    const expected<AssetIndex> registry = AssetIndex::merge( vector<AssetIndexLayer>{
        AssetIndexLayer{ "one", { AssetIndexEntry{ guid, assetID } } }
    } );
    SW_REQUIRE_TRUE( registry.has_value() );
    const test::ScopedAssetIndex scope{ *registry };
    MaterialCache&               cache       = engine::getSubsystem<AssetManager>().getAssetCache<MaterialCache>();
    const size_t                 countBefore = cache.getCachedCount();
    const string                 byGUIDText  = AssetIndex::makeReferenceText( guid );
    {
        const Material* const pByPath = cache.acquire( "Engine/Test\\A20/New.material.xml" );
        const Material* const pByGUID = cache.acquire( byGUIDText );
        SW_REQUIRE_TRUE( pByPath != nullptr );
        SW_EXPECT_TRUE( pByPath == pByGUID );
        SW_EXPECT_TRUE( cache.isCached( assetID ) );
        SW_EXPECT_TRUE( cache.isCached( byGUIDText ) );
        SW_EXPECT_EQUAL( countBefore + 1, cache.getCachedCount() );
        cache.release( byGUIDText );
        cache.release( assetID );
    }
    SW_EXPECT_FALSE( cache.isCached( assetID ) );
    SW_EXPECT_EQUAL( countBefore, cache.getCachedCount() );
}

/**
 * @brief [MaterialCacheTest] 그릴 머티리얼 빌리기(`acquireForDraw`)가 없는 파일을 캐시에 올리지 않고, 빌린 값이 사라지면 반납하는지 검증
 * @details 디바이스 없는 `acquire` 는 없는 파일에도 빈 머티리얼을 만든다. 스프라이트 배치 · 환경 머티리얼은 그 빈 머티리얼을 쥐어 그리지 못했다.
 */
SW_TEST_CASE( MaterialCacheTest, DrawLeaseSkipsMissingFileAndReleasesOnDestroy )
{
    SW_EXPECT_LOG( "MaterialCache.MaterialMissing" );
    MaterialCache& cache = engine::getSubsystem<AssetManager>().getAssetCache<MaterialCache>();
    (void)cache.collectUnused( 0 ); // 앞 테스트가 놓은 항목이 수에 섞이지 않게
    const size_t countBefore = cache.getCachedCount();
    const string   missingPath = "engine/test/vs10/missing.material.xml";
    {
        const MaterialCache::Handle empty = cache.acquireForDraw( {} );
        SW_EXPECT_TRUE( empty.get() == nullptr );

        const MaterialCache::Handle handle = cache.acquireForDraw( missingPath );
        SW_EXPECT_FALSE( cache.isCached( missingPath ) );
        SW_EXPECT_TRUE( handle.getPath() != missingPath ); // 빠진 머티리얼 체커이거나(기본 에셋이 있으면) 빈 값이다
    }
    (void)cache.collectUnused( 0 ); // 누락 체커가 올라와 있으면 놓인 채 남는다
    SW_EXPECT_EQUAL( countBefore, cache.getCachedCount() );
}

/**
 * @brief [MaterialCacheTest] 올라온 머티리얼은 놓고 곧 다시 받으면 같은 객체이고(다시 초기화하지 않는다), 유예 프레임이 지나면 지워지는지 검증
 */
SW_TEST_CASE( MaterialCacheTest, ReleasedMaterialIsReusedWithinGrace )
{
    MaterialCache& cache = engine::getSubsystem<AssetManager>().getAssetCache<MaterialCache>();
    const string   path  = "engine/test/grace/reuse.material.xml";

    Material* const pFirst = cache.acquire( path );
    SW_REQUIRE_TRUE( pFirst != nullptr );
    pFirst->setInitState( AsyncLoadState::Ready ); // 디바이스 없이 올라온 것으로 둔다
    cache.release( path );
    (void)cache.collectUnused( 2 );

    Material* const pAgain = cache.acquire( path );
    SW_EXPECT_TRUE( pAgain == pFirst );
    SW_EXPECT_TRUE( pAgain->getInitState() == AsyncLoadState::Ready );
    cache.release( path );

    (void)cache.collectUnused( 2 );
    SW_EXPECT_TRUE( cache.isCached( path ) );
    (void)cache.collectUnused( 2 );
    SW_EXPECT_FALSE( cache.isCached( path ) );
}

/**
 * @brief [MaterialCacheTest] 무효화 때 쥐고 있던 머티리얼은 놓으면 유예 없이 지워지는지 검증(다음 요청이 옛 값을 받지 않는다)
 */
SW_TEST_CASE( MaterialCacheTest, DroppedRetentionErasesHeldMaterialOnRelease )
{
    MaterialCache& cache = engine::getSubsystem<AssetManager>().getAssetCache<MaterialCache>();
    const string   path  = "engine/test/grace/stale.material.xml";

    Material* const pMaterial = cache.acquire( path );
    SW_REQUIRE_TRUE( pMaterial != nullptr );
    pMaterial->setInitState( AsyncLoadState::Ready );
    cache.dropRetention();
    cache.release( path );
    SW_EXPECT_FALSE( cache.isCached( path ) );
}

SW_TEST_FILE_END()
