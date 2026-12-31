// MaterialCacheTest: 머티리얼 캐시의 키가 한 곳(`AssetIndex::toCacheKey`)을 지나는지(nogpu, 빌리기는 초기화하지 않는다).
#include "pch.h"

#include "Core/Base/AsyncLoadState.h"
#include "Core/File/FileUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Serialization/Serializer/ReloadResult.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/System/Config/EngineDefaultAssets.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedAssetIndex.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Rendering/Graphics/Material/MaterialTestAccess.h"
#include "Unit/Engine/Rendering/Graphics/Texture/FakeBindlessFactory.h"

SW_TEST_FILE_BEGIN( TestMaterialCache )

using namespace sw;

/**
 * @brief [MaterialCacheTest] 다른 철자와 GUID 참조 글로 받아도 한 칸의 같은 객체인지 검증(요청 글이 키이면 두 벌 올랐다)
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
    MaterialCache&               cache       = engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<MaterialCache>();
    const size_t                 countBefore = cache.getCachedCount();
    const string                 byGUIDText  = AssetIndex::makeReferenceText( guid );
    {
        const MaterialCache::Handle byPath = cache.acquire( "Engine/Test\\A20/New.material.xml", MaterialCache::AcquireMode::EntryOnly );
        const MaterialCache::Handle byGUID = cache.acquire( byGUIDText, MaterialCache::AcquireMode::EntryOnly );
        SW_REQUIRE_TRUE( byPath.get() != nullptr );
        SW_EXPECT_TRUE( byPath.get() == byGUID.get() );
        SW_EXPECT_TRUE( cache.isCached( assetID ) );
        SW_EXPECT_TRUE( cache.isCached( byGUIDText ) );
        SW_EXPECT_EQUAL( countBefore + 1, cache.getCachedCount() );
    }
    SW_EXPECT_FALSE( cache.isCached( assetID ) );
    SW_EXPECT_EQUAL( countBefore, cache.getCachedCount() );
}

/**
 * @brief [MaterialCacheTest] 그릴 머티리얼 빌리기(`AcquireMode::Draw`)가 없는 파일을 캐시에 올리지 않고, 빌린 값이 사라지면 반납하는지 검증
 * @details 항목만 만드는 빌리기(`AcquireMode::EntryOnly`)는 없는 파일에도 빈 머티리얼을 만든다. 스프라이트 배치 · 환경 머티리얼은 그 빈 머티리얼을 쥐어 그리지 못했다.
 */
SW_TEST_CASE( MaterialCacheTest, DrawLeaseSkipsMissingFileAndReleasesOnDestroy )
{
    SW_EXPECT_LOG( "MaterialCache.MaterialMissing" );
    MaterialCache& cache = engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<MaterialCache>();
    (void)cache.collectUnused( 0 ); // 앞 테스트가 놓은 항목이 수에 섞이지 않게
    const size_t countBefore = cache.getCachedCount();
    const string   missingPath = "engine/test/vs10/missing.material.xml";
    {
        const MaterialCache::Handle empty = cache.acquire( {}, MaterialCache::AcquireMode::Draw );
        SW_EXPECT_TRUE( empty.get() == nullptr );

        const MaterialCache::Handle handle = cache.acquire( missingPath, MaterialCache::AcquireMode::Draw );
        SW_EXPECT_FALSE( cache.isCached( missingPath ) );
        // 빠진 머티리얼 체커이거나(기본 에셋이 있으면) 빈 값이다.
        const EngineDefaultAssets* const pDefaults = engine::EngineScopeUtil::findSubsystem<EngineDefaultAssets>();
        const MaterialCache::Handle      checker   = cache.acquire( pDefaults != nullptr ? string_view( pDefaults->_missingMaterial.get() ) : string_view{}, MaterialCache::AcquireMode::EntryOnly );
        SW_EXPECT_TRUE( handle.get() == nullptr || handle.get() == checker.get() );
    }
    (void)cache.collectUnused( 0 ); // 누락 체커가 올라와 있으면 놓인 채 남는다
    SW_EXPECT_EQUAL( countBefore, cache.getCachedCount() );
}

/**
 * @brief [MaterialCacheTest] 올라온 머티리얼은 그릴 때(`AcquireMode::Draw`) 파일이 있는지 디스크에 다시 묻지 않는지 검증
 * @details 결함: 캐시에 있어도 컴포넌트 · 구간마다 디스크의 존재를 확인했다. 파일 없이 올라온 항목을 쓰므로 변이(늘 확인)면 체커나 빈 값을 받아 진다.
 */
SW_TEST_CASE( MaterialCacheTest, DrawLeaseOfReadyMaterialSkipsTheDisk )
{
    MaterialCache& cache = engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<MaterialCache>();
    const string   path  = "engine/test/ready/no_file.material.xml";

    const MaterialCache::Handle loaded = cache.acquire( path, MaterialCache::AcquireMode::EntryOnly );
    SW_REQUIRE_TRUE( loaded.get() != nullptr );
    loaded.get()->setInitState( AsyncLoadState::Ready ); // 디바이스 없이 올라온 것으로 둔다
    const MaterialCache::Handle drawn = cache.acquire( path, MaterialCache::AcquireMode::Draw );
    SW_EXPECT_TRUE( drawn.get() == loaded.get() );
    cache.dropRetention(); // 놓으면 바로 지워진다(뒤 테스트의 수에 섞이지 않게)
}

/**
 * @brief [MaterialCacheTest] 올라온 머티리얼은 놓고 곧 다시 받으면 같은 객체이고(다시 초기화하지 않는다), 유예 프레임이 지나면 지워지는지 검증
 */
SW_TEST_CASE( MaterialCacheTest, ReleasedMaterialIsReusedWithinGrace )
{
    MaterialCache& cache = engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<MaterialCache>();
    const string   path  = "engine/test/grace/reuse.material.xml";

    MaterialCache::Handle handle = cache.acquire( path, MaterialCache::AcquireMode::EntryOnly );
    SW_REQUIRE_TRUE( handle.get() != nullptr );
    const Material* const pFirst = handle.get();
    handle.get()->setInitState( AsyncLoadState::Ready ); // 디바이스 없이 올라온 것으로 둔다
    handle.reset();
    (void)cache.collectUnused( 2 );

    handle = cache.acquire( path, MaterialCache::AcquireMode::EntryOnly );
    SW_EXPECT_TRUE( handle.get() == pFirst );
    SW_EXPECT_TRUE( handle.get()->getInitState() == AsyncLoadState::Ready );
    handle.reset();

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
    MaterialCache& cache = engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<MaterialCache>();
    const string   path  = "engine/test/grace/stale.material.xml";

    MaterialCache::Handle handle = cache.acquire( path, MaterialCache::AcquireMode::EntryOnly );
    SW_REQUIRE_TRUE( handle.get() != nullptr );
    handle.get()->setInitState( AsyncLoadState::Ready );
    cache.dropRetention();
    handle.reset();
    SW_EXPECT_FALSE( cache.isCached( path ) );
}

/**
 * @brief [MaterialCacheTest] 장치가 바뀌면 파일을 다시 읽지 않고 메모리의 정의로 되살아나고, 실행 중에 바꾼 값도 남는지 검증
 * @details 읽은 뒤 파일을 지운다. 변이: `initRHI` 가 파일을 다시 읽으면(예전 길) 지워진 머티리얼 하나가 백엔드 교체를 실패로 만들어 앱이 끝난다
 *          (시나리오 editor.asset_cascade 뒤의 editor.flow_terrain).
 */
SW_TEST_CASE( MaterialCacheTest, DeviceChangeRestoresMaterialWithoutItsFile )
{
    // 셰이더 경로를 적지 않는다. 레이아웃 맞추기가 리플렉션을 찾지 않는다.
    constexpr const utf8* kText = R"(<?xml version="1.0" encoding="utf-8"?>
<MaterialDef formatVersion="0" name="Deleted" surfaceModel="Lit" alphaMode="Opaque">
	<_properties>
		<item name="_roughness" type="Range" defaultValue="0.5" min="0.0" max="1.0"/>
	</_properties>
</MaterialDef>
)";
    const test::ScopedScratchDomain domain;
    const AbsolutePath              diskPath = domain.makeDiskPath( "deleted.material" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( diskPath, kText ).has_value() );
    test::FakeBindlessFactory  device;
    test::FakeBindlessFactory  newDevice;
    const shared_ptr<Material> material = Material::create();
    material->requestLoad( test::ScopedScratchDomain::makeID( "deleted.material" ), device.getBackendType(), TaskExecutionThread::CallingThread, false );
    SW_REQUIRE_TRUE( material->finishLoad( &device ) == ReloadResult::Reloaded );
    SW_REQUIRE_TRUE( FileUtil::removeFile( diskPath ).has_value() );
    SW_REQUIRE_TRUE( MaterialTestAccess::setParameter( *material, hashed_string( "_roughness" ), "0.25" ) );

    material->releaseRHI( &device ); // 장치가 내려간다
    SW_EXPECT_TRUE( material->getInitState() == AsyncLoadState::Idle );
    SW_REQUIRE_TRUE( material->initRHI( &newDevice ) );
    SW_EXPECT_TRUE( material->getInitState() == AsyncLoadState::Ready );
    SW_EXPECT_TRUE( material->findRHIDevice() == &newDevice );
    float32 roughness{ 0.0f };
    SW_REQUIRE_TRUE( MaterialTestAccess::tryGetScalarParameter( *material, hashed_string( "_roughness" ), roughness ) );
    SW_EXPECT_NEAR( 0.25f, roughness, 1.0e-6f );
    material->releaseRHI( &newDevice );
}

/**
 * @brief [MaterialCacheTest] 읽지 못한 머티리얼은 장치가 바뀌어도 실패로 남고, 새 장치의 실패로 세지 않는지 검증
 */
SW_TEST_CASE( MaterialCacheTest, DeviceChangeKeepsUnreadableMaterialFailed )
{
    SW_EXPECT_LOG( "Material.MaterialFileCouldNot" );
    test::FakeBindlessFactory  device;
    test::FakeBindlessFactory  newDevice;
    const shared_ptr<Material> material = Material::create();
    material->requestLoad( AssetID{ "engine/test/device_change/missing.material" }, device.getBackendType(), TaskExecutionThread::CallingThread, false );
    SW_REQUIRE_TRUE( material->finishLoad( &device ) == ReloadResult::Failed );

    material->releaseRHI( &device );
    SW_EXPECT_TRUE( material->initRHI( &newDevice ) );
    SW_EXPECT_TRUE( material->getInitState() == AsyncLoadState::Failed );
}

SW_TEST_FILE_END()
