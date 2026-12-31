// PrefabSpawnTemplateTest — 캐시가 로드에서 지은 스폰 원형(이진 본문)으로 스폰한 결과가 상태 글을 읽은 것과 같고, 모르는 타입 · 그 참조도 남는다(감사 A-15).
// 원형은 씬 밖 매니저(`GameObjectManager::TransientTag` — 훅 없음)가 짓고 워커 로드에서도 같으며, 쿠킹본의 펼친 중첩 노드도 원형으로 스폰한다.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetCookPath.h"
#include "Engine/Data/Content/ContentSource.h"
#include "Engine/Data/Content/Pack/PackManager.h"
#include "Engine/World/Object/Component/ComponentStableKey.h"
#include "Engine/World/Object/Component/MissingComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/ScopedAllocationCount.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedContentSource.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/World/Object/GameObject/Serialization/HandleTargetTestComponent.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestPrefabSpawnTemplate )

using namespace sw;

namespace
{
    /** @struct NestedSpawnResultTestAccess @brief `PrefabCache::NestedSpawnResult` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct NestedSpawnResultTestAccess
    {
        static constexpr const utf8* kIsComplete = "isComplete";

        static bool isComplete( const PrefabCache::NestedSpawnResult& self ) { return test::ReflectedMethod<bool()>::call( self, kIsComplete ); }
    };

    struct PrefabSpawnTemplateTestUtil
    {
        static constexpr const utf8* kPrefab = "<Prefab formatVersion=\"0\" name=\"Crate\"><GameObject _schemaVersion=\"0\" _name=\"Crate\" _bActive=\"true\"><_listComponent>"
                                               "<SceneComponent _componentName=\"Root\" _bActive=\"true\" _localScale=\"2,2,2\" _localPosition=\"1,2,3\" />"
                                               "</_listComponent></GameObject></Prefab>";

        /** @brief 비교용 글입니다 — 같은 저작 문맥으로 씁니다. 저장하지 못하면 케이스를 실패로 적고 빈 글입니다(빈 글끼리 같다고 통과하지 않게 실패가 먼저 남는다). */
        static string saveState( const GameObject* pObject )
        {
            const ObjectSaveParams params = ObjectSaveParams::makePrefabAuthoring();
            const expected<string> state = ObjectStateSerializer::save( pObject, SerializeFormat::XML, params );
            SW_EXPECT_TRUE( state.has_value() );
            return state.value_or( string{} );
        }

        /** @brief 루트 위치가 @p pPosition 인 프리팹 글입니다. @p nested 를 주면 루트에 붙는 중첩 인스턴스 원소를 더합니다. */
        static string makePrefab( const utf8* pName, const utf8* pPosition, string_view nested = {} )
        {
            StringBuilder<constant::buffer::kMax1024> builder;
            builder.appendFormat( "<Prefab formatVersion=\"0\" name=\"%#\"><GameObject _schemaVersion=\"0\" _name=\"%#\" _bActive=\"true\"><_listComponent>"
                                  "<SceneComponent _componentName=\"Root\" _localID=\"1\" _bActive=\"true\" _localPosition=\"%#\" /></_listComponent></GameObject>%#</Prefab>",
                                  pName, pName, pPosition, nested );
            return builder.toString();
        }

        /** @brief 오브젝트 상태 글(`<GameObject …>`)을 프리팹 파일 글로 감쌉니다. */
        static string wrapAsPrefab( const string& stateXML, const utf8* pName )
        {
            const size_t bodyStart = stateXML.find( "<GameObject" );
            SW_EXPECT_TRUE( bodyStart != string::npos );
            StringBuilder<constant::buffer::kMax4096> builder;
            builder.appendFormat( "<Prefab formatVersion=\"0\" name=\"%#\">%#</Prefab>", pName, string_view( stateXML ).substr( bodyStart ) );
            return builder.toString();
        }
    };
    using Util = PrefabSpawnTemplateTestUtil;
} // namespace

/** @brief [PrefabSpawnTemplateTest] 원형으로 스폰한 오브젝트는 같은 상태 글을 읽은 오브젝트와 같은 글로 저장되고, 두 번째 스폰도 같다 */
SW_TEST_CASE( PrefabSpawnTemplateTest, SpawnMatchesTextState )
{
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "crate.prefab.xml" ), Util::kPrefab ).has_value() );
    const string prefabID = test::ScopedScratchDomain::makeID( "crate.prefab.xml" ).str();

    PrefabCache                         cache;
    const shared_ptr<const PrefabAsset> pAsset = cache.loadPrefab( prefabID );
    SW_REQUIRE_NOT_NULL( pAsset.get() );

    // 매니저마다 하나씩 스폰한다 — 같은 매니저면 두 번째가 번호 붙은 이름(`Crate_2`)을 받아 글이 이름에서 갈린다.
    GameObjectManager firstManager;
    GameObjectManager secondManager;
    GameObject*       pFirst  = cache.spawn( &firstManager, prefabID, SpawnLifetime::Persistent );
    GameObject*       pSecond = cache.spawn( &secondManager, prefabID, SpawnLifetime::Persistent );
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_REQUIRE_NOT_NULL( pSecond );

    GameObjectManager textManager;
    GameObject*       pText = textManager.createGameObject( hashed_string( "Crate" ) );
    SW_REQUIRE_NOT_NULL( pText );
    SW_REQUIRE_TRUE( pAsset->applyStateTo( pText ) );

    const string textState = Util::saveState( pText );
    SW_EXPECT_TRUE( textState.find( "_localPosition=\"1,2,3\"" ) != string::npos );
    SW_EXPECT_EQUAL( textState, Util::saveState( pFirst ) );
    SW_EXPECT_EQUAL( textState, Util::saveState( pSecond ) );
}

/** @brief [PrefabSpawnTemplateTest] 캐시에 든 프리팹의 `loadPrefab` 은 같은 자산을 주고 로드 작업 객체를 만들지 않는다(요청 핸들을 받는 길보다 할당이 적다) */
SW_TEST_CASE( PrefabSpawnTemplateTest, CachedLoadCreatesNoOperation )
{
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "crate.prefab.xml" ), Util::kPrefab ).has_value() );
    const string prefabID = test::ScopedScratchDomain::makeID( "crate.prefab.xml" ).str();

    PrefabCache                         cache;
    const shared_ptr<const PrefabAsset> pAsset = cache.loadPrefab( prefabID );
    SW_REQUIRE_NOT_NULL( pAsset.get() );
    uint64 loadCount    = 0;
    uint64 requestCount = 0;
    {
        const test::ScopedAllocationCount allocations;
        const bool                        bSameAsset = cache.loadPrefab( prefabID ) == pAsset;
        loadCount                                    = allocations.getCount();
        SW_EXPECT_TRUE( bSameAsset );
    }
    {
        const test::ScopedAllocationCount allocations;
        const bool                        bSameAsset = cache.request( prefabID ).wait() == pAsset;
        requestCount                                 = allocations.getCount();
        SW_EXPECT_TRUE( bSameAsset );
    }
    if constexpr ( test::ScopedAllocationCount::kCountsAreActive )
        SW_EXPECT_TRUE( loadCount < requestCount );
}

/** @brief [PrefabSpawnTemplateTest] 캐시 밖에서 읽은 자산은 원형이 없어 원형 스폰이 오류로 멈춘다(글로 되돌아가 읽지 않는다) */
SW_TEST_CASE( PrefabSpawnTemplateTest, AssetOutsideCacheHasNoTemplate )
{
    SW_EXPECT_LOG( "PrefabAsset.SpawnTemplateMissing" );
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "crate.prefab.xml" ), Util::kPrefab ).has_value() );
    PrefabAsset asset;
    SW_REQUIRE_TRUE( asset.load( test::ScopedScratchDomain::makeID( "crate.prefab.xml" ), SerializeFormat::XML ) );

    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Crate" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    SW_EXPECT_FALSE( asset.applySpawnTemplateTo( pObject ) );
}

/**
 * @brief [PrefabSpawnTemplateTest] 모르는 타입의 컴포넌트와 그것을 가리키는 핸들이 원형을 지나도 남는다 — 스폰한 인스턴스를 다시 글로 쓰면 원래 원소 · 참조 글이 그대로다
 */
SW_TEST_CASE( PrefabSpawnTemplateTest, MissingComponentAndHandleSurviveTemplate )
{
    SW_EXPECT_LOG( "ObjectStateSerializer.ComponentUnknownTypeKept" );
    SW_EXPECT_LOG( "Object.HandleKeptForMissingComponent" );
    const test::ScopedScratchDomain domain;

    // 대상과 그것을 가리키는 핸들을 가진 오브젝트를 글로 쓰고, 대상 타입 이름만 바꿔 "모듈이 안 뜬 타입" 으로 만든다.
    GameObjectManager authorManager;
    GameObject*       pAuthor = authorManager.createGameObject( hashed_string( "Holder" ) );
    SW_REQUIRE_NOT_NULL( pAuthor );
    HandleTargetTestComponent* pTarget = pAuthor->addComponent<HandleTargetTestComponent>();
    HandleHolderTestComponent* pHolder = pAuthor->addComponent<HandleHolderTestComponent>();
    SW_REQUIRE_NOT_NULL( pTarget );
    SW_REQUIRE_NOT_NULL( pHolder );
    pHolder->_target                               = TComponentHandle<HandleTargetTestComponent>{ pTarget };
    const string                             saved = Util::saveState( pAuthor );
    StringBuilder<constant::buffer::kMax128> keyBuilder;
    keyBuilder.appendFormat( "0:%#", ComponentStableKey::makeKey( pTarget ) );
    const string                             key      = keyBuilder.toString();
    const string                             typeName = HandleTargetTestComponent::StaticType()->_name.c_str();
    StringBuilder<constant::buffer::kMax128> typeOpen;
    typeOpen.appendFormat( "<%#", typeName );
    StringBuilder<constant::buffer::kMax128> typeClose;
    typeClose.appendFormat( "</%#>", typeName );
    StringBuilder<constant::buffer::kMax128> goneOpen;
    goneOpen.appendFormat( "<%#Gone", typeName );
    StringBuilder<constant::buffer::kMax128> goneClose;
    goneClose.appendFormat( "</%#Gone>", typeName );
    const string gone = StringUtil::replace( StringUtil::replace( saved, typeOpen.view(), goneOpen.view() ), typeClose.view(), goneClose.view() );
    SW_REQUIRE_TRUE( gone.find( key ) != string::npos );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "holder.prefab.xml" ), Util::wrapAsPrefab( gone, "Holder" ) ).has_value() );

    PrefabCache       cache;
    GameObjectManager spawnManager;
    GameObject*       pSpawned = cache.spawn( &spawnManager, test::ScopedScratchDomain::makeID( "holder.prefab.xml" ).str(), SpawnLifetime::Persistent );
    SW_REQUIRE_NOT_NULL( pSpawned );
    SW_EXPECT_NOT_NULL( pSpawned->getComponent<MissingComponent>() );
    const HandleHolderTestComponent* pSpawnedHolder = pSpawned->getComponent<HandleHolderTestComponent>();
    SW_REQUIRE_NOT_NULL( pSpawnedHolder );
    SW_EXPECT_TRUE( pSpawnedHolder->_target.isValid() );                        // 비우지 않았다
    SW_EXPECT_NULL( spawnManager.resolveComponent( pSpawnedHolder->_target ) ); // 다만 찾으면 아무것도 아니다

    const string resaved = Util::saveState( pSpawned );
    SW_EXPECT_TRUE( resaved.find( key ) != string::npos );
    SW_EXPECT_TRUE( resaved.find( goneOpen.c_str() ) != string::npos );
}

/** @brief [PrefabSpawnTemplateTest] 씬 밖 매니저(`TransientTag`)는 컴포넌트 훅을 부르지 않는다 — 같은 컴포넌트가 보통 매니저에서는 등록된다 */
SW_TEST_CASE( PrefabSpawnTemplateTest, TransientManagerCallsNoCallbacks )
{
    GameObjectManager transient( GameObjectManager::TransientTag{} );
    GameObject*       pTransientObject = transient.createGameObject( hashed_string( "Scratch" ) );
    SW_REQUIRE_NOT_NULL( pTransientObject );
    const SceneComponent* pTransientRoot = pTransientObject->addComponent<SceneComponent>();
    SW_REQUIRE_NOT_NULL( pTransientRoot );
    SW_EXPECT_FALSE( pTransientRoot->isRegistered() );

    GameObjectManager live;
    GameObject*       pLiveObject = live.createGameObject( hashed_string( "Live" ) );
    SW_REQUIRE_NOT_NULL( pLiveObject );
    const SceneComponent* pLiveRoot = pLiveObject->addComponent<SceneComponent>();
    SW_REQUIRE_NOT_NULL( pLiveRoot );
    SW_EXPECT_TRUE( pLiveRoot->isRegistered() );
}

/** @brief [PrefabSpawnTemplateTest] 서비스 묶음을 받는 씬 밖 매니저(상태 복원의 검증용 매니저)도 훅을 부르지 않고, 받은 묶음을 그대로 쓴다 */
SW_TEST_CASE( PrefabSpawnTemplateTest, TransientManagerWithServicesCallsNoCallbacks )
{
    GameObjectManager live;
    GameObjectManager probe( live.getSceneEngineSubsystems(), GameObjectManager::TransientTag{} );
    SW_EXPECT_TRUE( probe.getSceneEngineSubsystems()._pAssetManager == live.getSceneEngineSubsystems()._pAssetManager );
    GameObject* pProbeObject = probe.createGameObject( hashed_string( "Probe" ) );
    SW_REQUIRE_NOT_NULL( pProbeObject );
    const SceneComponent* pProbeRoot = pProbeObject->addComponent<SceneComponent>();
    SW_REQUIRE_NOT_NULL( pProbeRoot );
    SW_EXPECT_FALSE( pProbeRoot->isRegistered() );
}

/**
 * @brief [PrefabSpawnTemplateTest] 워커 로드(`request` — 비동기 시작)가 지은 원형으로 스폰해도 상태 글을 읽은 것과 같다
 * @details 원형은 씬 밖 매니저에서 짓는다 — 워커에서 컴포넌트 훅을 부르면 `GameObjectManager::registerComponent` 의 단언이 진다(감사 A-15).
 */
SW_TEST_CASE( PrefabSpawnTemplateTest, TemplateBuiltOnWorkerLoadMatchesTextState )
{
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "crate.prefab.xml" ), Util::kPrefab ).has_value() );
    const string prefabID = test::ScopedScratchDomain::makeID( "crate.prefab.xml" ).str();

    PrefabCache                         cache;
    const shared_ptr<const PrefabAsset> pAsset = cache.request( prefabID ).wait();
    SW_REQUIRE_NOT_NULL( pAsset.get() );
    GameObjectManager spawnManager;
    GameObject*       pSpawned = cache.spawn( &spawnManager, prefabID, SpawnLifetime::Persistent );
    SW_REQUIRE_NOT_NULL( pSpawned );

    GameObjectManager textManager;
    GameObject*       pText = textManager.createGameObject( hashed_string( "Crate" ) );
    SW_REQUIRE_NOT_NULL( pText );
    SW_REQUIRE_TRUE( pAsset->applyStateTo( pText ) );
    SW_EXPECT_EQUAL( Util::saveState( pText ), Util::saveState( pSpawned ) );
}

/**
 * @brief [PrefabSpawnTemplateTest] 쿠킹본(펼친 중첩 노드 — `_resolvedStateXML`)을 쿠킹 정책에서 스폰하면 노드는 로드 때 지은 원형으로 서고, 원본 글로 스폰한 부품과 같은 상태다
 * @details 쿠커와 같은 길로 쿠킹본을 쓴다(`flattenNestedInstances` → `save`( `SerializeFormat::Binary` )). 쿠킹 정책은 원본(바퀴 프리팹)을 읽지 않는다.
 */
SW_TEST_CASE( PrefabSpawnTemplateTest, CookedFlattenedNodeSpawnsFromTemplate )
{
    const test::ScopedScratchDomain domain;
    const string                    wheelID = test::ScopedScratchDomain::makeID( "wheel.prefab.xml" ).str();
    const string                    cartID  = test::ScopedScratchDomain::makeID( "cart.prefab.xml" ).str();
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "wheel.prefab.xml" ), Util::makePrefab( "Wheel", "4,5,6" ) ).has_value() );
    StringBuilder<constant::buffer::kMax256> wheelNode;
    wheelNode.appendFormat( "<PrefabInstance name=\"Wheel\" prefab=\"%#\" localID=\"#0000000000000001\" />", wheelID );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "cart.prefab.xml" ), Util::makePrefab( "Cart", "1,2,3", wheelNode.view() ) ).has_value() );

    // 쿠커의 길: 펼쳐서 이진으로 쓴다(`PrefabCooker::cookAll`).
    PrefabAsset source;
    SW_REQUIRE_TRUE( source.loadFromFile( domain.makeDiskPath( "cart.prefab.xml" ) ) );
    PrefabCache cooker;
    SW_REQUIRE_TRUE( cooker.flattenNestedInstances( source ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, source.getNestedInstances().size() );
    SW_REQUIRE_TRUE( source.getNestedInstances()[0].isResolved() );
    const optional<AbsolutePath> cookedFile = AbsolutePath::tryMake( domain.makeDiskPath( AssetCookPath::toCookedPath( "cart.prefab.xml" ) ).str() );
    SW_REQUIRE_TRUE( cookedFile.has_value() );
    SW_REQUIRE_TRUE( source.save( *cookedFile, SerializeFormat::Binary ) );

    // 기준: 원본 글로 스폰한 바퀴 부품(소스 정책).
    PrefabCache       sourceCache;
    GameObjectManager sourceManager;
    SW_REQUIRE_NOT_NULL( sourceCache.spawn( &sourceManager, cartID, SpawnLifetime::Persistent ) );
    const GameObject* pSourceWheel = sourceManager.findGameObjectByName( hashed_string( "Wheel" ) );
    SW_REQUIRE_NOT_NULL( pSourceWheel );
    SW_EXPECT_FALSE( pSourceWheel->isTransient() );

    // 모습으로 스폰하면 중첩 부품까지 파생이다 — 스냅샷 · 상태 해시는 오브젝트마다 본다.
    GameObjectManager derivedManager;
    const GameObject* pDerivedRoot  = sourceCache.spawn( &derivedManager, cartID, SpawnLifetime::Derived );
    const GameObject* pDerivedWheel = derivedManager.findGameObjectByName( hashed_string( "Wheel" ) );
    SW_REQUIRE_TRUE( pDerivedRoot != nullptr && pDerivedWheel != nullptr );
    SW_EXPECT_TRUE( pDerivedRoot->isTransient() );
    SW_EXPECT_TRUE( pDerivedWheel->isTransient() );

    PackManager* pPacks = engine::EngineScopeUtil::findSubsystem<PackManager>(); // 테스트 호스트는 에셋 매니저가 팩 매니저를 건다
    SW_REQUIRE_NOT_NULL( pPacks );
    const test::ScopedContentSource     cookedContent{ *pPacks, ContentSource::Cooked };
    PrefabCache                         cookedCache;
    const shared_ptr<const PrefabAsset> pCooked = cookedCache.loadPrefab( cartID );
    SW_REQUIRE_NOT_NULL( pCooked.get() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, pCooked->getNestedInstances().size() );
    SW_EXPECT_TRUE( pCooked->getNestedInstances()[0].isResolved() );
    GameObjectManager cookedManager;
    SW_REQUIRE_NOT_NULL( cookedCache.spawn( &cookedManager, cartID, SpawnLifetime::Persistent ) );
    const GameObject* pCookedWheel = cookedManager.findGameObjectByName( hashed_string( "Wheel" ) );
    SW_REQUIRE_NOT_NULL( pCookedWheel );
    const string cookedState = Util::saveState( pCookedWheel );
    SW_EXPECT_TRUE( cookedState.find( "_localPosition=\"4,5,6\"" ) != string::npos );
    SW_EXPECT_EQUAL( Util::saveState( pSourceWheel ), cookedState );
}

/**
 * @brief [PrefabSpawnTemplateTest] 바깥 프리팹이 중첩 부품에 덮어쓴 것(`<Part path>`)은 노드의 고정 지역 id(`localID`)를 따른다 — 원본에서 앞 노드를 지워도 같은 부품에 얹힌다(감사 A-2)
 * @details 옛 인덱스 경로(`1`)는 오류로 남기고 얹지 않는다. 예전 부품 키는 목록 인덱스라 앞 노드를 지우면 덮어쓰기가 버려지거나 다른 부품에 얹혔다.
 */
SW_TEST_CASE( PrefabSpawnTemplateTest, PartOverrideFollowsNodeWhenAnEarlierNodeIsRemoved )
{
    const test::ScopedScratchDomain          domain;
    const string                             wheelID = test::ScopedScratchDomain::makeID( "wheel.prefab.xml" ).str();
    const string                             cartID  = test::ScopedScratchDomain::makeID( "cart.prefab.xml" ).str();
    const string                             depotID = test::ScopedScratchDomain::makeID( "depot.prefab.xml" ).str();
    StringBuilder<constant::buffer::kMax256> wheelA;
    wheelA.appendFormat( "<PrefabInstance name=\"WheelA\" prefab=\"%#\" localID=\"#000000000000000a\" />", wheelID );
    StringBuilder<constant::buffer::kMax256> wheelB;
    wheelB.appendFormat( "<PrefabInstance name=\"WheelB\" prefab=\"%#\" localID=\"#000000000000000b\" />", wheelID );
    const auto writeDepot = [&]( string_view partPath )
    {
        StringBuilder<constant::buffer::kMax512> cartNode;
        cartNode.appendFormat( "<PrefabInstance name=\"Cart\" prefab=\"%#\" localID=\"#00000000000000c0\"><PrefabOverrides><Part path=\"%#\"><PrefabOverrides><Override key=\"#0000000000000001\"><SceneComponent _localPosition=\"7,7,7\" />"
                               "</Override></PrefabOverrides></Part></PrefabOverrides></PrefabInstance>",
                               cartID, partPath );
        return FileUtil::writeFile( domain.makeDiskPath( "depot.prefab.xml" ), Util::makePrefab( "Depot", "0,0,0", cartNode.view() ) ).has_value();
    };
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "wheel.prefab.xml" ), Util::makePrefab( "Wheel", "4,5,6" ) ).has_value() );
    StringBuilder<constant::buffer::kMax512> wheels;
    wheels.appendFormat( "%#%#", wheelA.view(), wheelB.view() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "cart.prefab.xml" ), Util::makePrefab( "Cart", "1,2,3", wheels.view() ) ).has_value() );

    // 옛 인덱스 경로 `1` 은 오류로 남기고 어느 부품에도 얹지 않는다.
    SW_REQUIRE_TRUE( writeDepot( "1" ) );
    {
        SW_EXPECT_LOG( "Prefab.NestedPartPathNotKeyed" );
        PrefabCache       cache;
        GameObjectManager manager;
        SW_REQUIRE_NOT_NULL( cache.spawn( &manager, depotID, SpawnLifetime::Persistent ) );
        const GameObject* pWheelB = manager.findGameObjectByName( hashed_string( "WheelB" ) );
        SW_REQUIRE_NOT_NULL( pWheelB );
        SW_EXPECT_TRUE( Util::saveState( pWheelB ).find( "_localPosition=\"7,7,7\"" ) == string::npos );
    }

    // id 경로로 적고, 원본에서 앞 노드(WheelA)를 지운다 — 덮어쓰기는 WheelB 를 따라간다.
    SW_REQUIRE_TRUE( writeDepot( "#000000000000000b" ) );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "cart.prefab.xml" ), Util::makePrefab( "Cart", "1,2,3", wheelB.view() ) ).has_value() );
    PrefabCache       cache;
    GameObjectManager manager;
    SW_REQUIRE_NOT_NULL( cache.spawn( &manager, depotID, SpawnLifetime::Persistent ) );
    const GameObject* pWheelB = manager.findGameObjectByName( hashed_string( "WheelB" ) );
    SW_REQUIRE_NOT_NULL( pWheelB );
    SW_EXPECT_TRUE( Util::saveState( pWheelB ).find( "_localPosition=\"7,7,7\"" ) != string::npos );
}

/**
 * @brief [PrefabSpawnTemplateTest] 씬에 놓은 인스턴스의 부품이 쥔 바깥 오브젝트의 핸들은 파일 id 로 적히고, 씬 배치로 다시 스폰하면 그 오브젝트로 이어진다 — 표가 없으면(프리팹) 적지 않는다
 * @details 예전에는 부품의 바깥 핸들을 늘 빈 값으로 적어 저장할 때마다 조용히 사라졌다.
 */
SW_TEST_CASE( PrefabSpawnTemplateTest, PartOverrideKeepsHandleToGameObject )
{
    constexpr uint64                kTargetFileID = 77;
    constexpr uint64                kIDScope      = 0x5a00000000000000ull;
    const test::ScopedScratchDomain domain;
    const string                    wheelID = test::ScopedScratchDomain::makeID( "wheel.prefab.xml" ).str();
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "wheel.prefab.xml" ),
                                          "<Prefab formatVersion=\"0\" name=\"Wheel\"><GameObject _schemaVersion=\"0\" _name=\"Wheel\" _bActive=\"true\"><_listComponent>"
                                          "<SceneComponent _localID=\"1\" /><HandleHolderTestComponent _localID=\"2\" /></_listComponent></GameObject></Prefab>" )
                         .has_value() );
    StringBuilder<constant::buffer::kMax256> wheelNode;
    wheelNode.appendFormat( "<PrefabInstance name=\"Wheel\" prefab=\"%#\" localID=\"#0000000000000001\" />", wheelID );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "cart.prefab.xml" ), Util::makePrefab( "Cart", "1,2,3", wheelNode.view() ) ).has_value() );
    const string                        cartID = test::ScopedScratchDomain::makeID( "cart.prefab.xml" ).str();
    PrefabCache                         cache;
    const shared_ptr<const PrefabAsset> pCart = cache.loadPrefab( cartID );
    SW_REQUIRE_NOT_NULL( pCart.get() );

    GameObjectManager          authored;
    GameObject*                pTargetObject = authored.createGameObject( hashed_string( "Target" ) );
    HandleTargetTestComponent* pTarget       = pTargetObject->addComponent<HandleTargetTestComponent>();
    GameObject*                pRoot         = cache.spawn( &authored, cartID, SpawnLifetime::Persistent );
    SW_REQUIRE_NOT_NULL( pRoot );
    GameObject* pWheel = authored.findGameObjectByName( hashed_string( "Wheel" ) );
    SW_REQUIRE_TRUE( pWheel != nullptr && pWheel->getComponent<HandleHolderTestComponent>() != nullptr );
    pWheel->getComponent<HandleHolderTestComponent>()->_target = TComponentHandle<HandleTargetTestComponent>{ pTarget };

    vector<PrefabPartOverride> listPart;
    SW_REQUIRE_TRUE( cache.collectPartOverrides( *pRoot, *pCart, nullptr, listPart ) );
    SW_EXPECT_TRUE( listPart.empty() ); // 프리팹에는 바깥이 없다
    ObjectSavedIDMap mapSavedID;
    mapSavedID.emplace( pTargetObject->getObjectID(), kTargetFileID ^ kIDScope );
    SW_REQUIRE_TRUE( cache.collectPartOverrides( *pRoot, *pCart, &mapSavedID, listPart ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listPart.size() );

    // 다시 열기: 대상은 같은 상태(같은 컴포넌트 지역 id)로 다른 매니저에 서고 배치가 파일 id 로 안다.
    GameObjectManager opened;
    GameObject*       pOpenedTarget = opened.createGameObject( hashed_string( "Target" ) );
    SW_REQUIRE_TRUE( ObjectStateSerializer::load( pOpenedTarget, Util::saveState( pTargetObject ), SerializeFormat::XML, ObjectLoadContext{ SerializePurpose::Authoring } ) );
    ObjectStateBatch batch( ObjectIDSpace::Saved );
    batch.addReferenceTarget( pOpenedTarget, kTargetFileID, hashed_string( "Target" ) );
    SW_REQUIRE_TRUE( batch.finish() );
    GameObject* pOpenedRoot = opened.createGameObject( hashed_string( "Cart" ) );
    SW_REQUIRE_NOT_NULL( pOpenedRoot->addComponent<SceneComponent>() );
    const PrefabCache::NestedSpawnResult spawned = cache.spawnNestedInstances( pOpenedRoot, *pCart, listPart, &batch, kIDScope );
    SW_EXPECT_EQUAL( 1u, spawned._createdCount );
    SW_EXPECT_TRUE( NestedSpawnResultTestAccess::isComplete( spawned ) );
    const GameObject* pOpenedWheel = opened.findGameObjectByName( hashed_string( "Wheel" ) );
    SW_REQUIRE_TRUE( pOpenedWheel != nullptr && pOpenedWheel->getComponent<HandleHolderTestComponent>() != nullptr );
    SW_EXPECT_TRUE( opened.resolveComponent( pOpenedWheel->getComponent<HandleHolderTestComponent>()->_target ) == pOpenedTarget->getComponent<HandleTargetTestComponent>() );
    SW_EXPECT_TRUE( pOpenedWheel->getParent() == pOpenedRoot );
}

/**
 * @brief [PrefabSpawnTemplateTest] 중첩 원본을 읽지 못해 부품을 건너뛰면 `spawn` 은 오류로 멈추고 아무것도 남기지 않는다. 같은 프리팹을 씬처럼 펼치면 건너뛴 수가 결과에 실린다
 * @details 노드마다 경고만 하고 바깥 오브젝트를 성공으로 돌려주면 부르는 쪽 · 서버는 부품이 빠진 것을 알 수 없었다.
 */
SW_TEST_CASE( PrefabSpawnTemplateTest, SpawnFailsWhenNestedPartIsSkipped )
{
    SW_EXPECT_LOG( "PrefabAsset.PrefabNotLoaded" );
    SW_EXPECT_LOG( "PrefabAsset.PrefabSourceCouldNot" );
    SW_EXPECT_LOG( "PrefabAsset.NestedPrefabCouldNot2" );
    SW_EXPECT_LOG( "PrefabAsset.NestedPrefabCouldNot3" );
    SW_EXPECT_LOG( "PrefabAsset.SpawnNestedPartsSkipped" );
    const test::ScopedScratchDomain          domain;
    StringBuilder<constant::buffer::kMax256> lostNode;
    lostNode.appendFormat( "<PrefabInstance name=\"Lost\" prefab=\"%#\" localID=\"#0000000000000001\" />", test::ScopedScratchDomain::makeID( "missing.prefab.xml" ).str() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "cart.prefab.xml" ), Util::makePrefab( "Cart", "1,2,3", lostNode.view() ) ).has_value() );
    const string cartID = test::ScopedScratchDomain::makeID( "cart.prefab.xml" ).str();

    PrefabCache                         cache;
    const shared_ptr<const PrefabAsset> pCart = cache.loadPrefab( cartID );
    SW_REQUIRE_NOT_NULL( pCart.get() ); // 원본이 없는 노드는 로드 오류가 아니다(에디터는 열어 고칠 수 있어야 한다)

    GameObjectManager manager;
    SW_EXPECT_NULL( cache.spawn( &manager, cartID, SpawnLifetime::Persistent ) );
    SW_EXPECT_NULL( manager.findGameObjectByName( hashed_string( "Cart" ) ) );

    GameObjectManager       sceneManager;
    GameObject*             pSceneRoot = sceneManager.createGameObject( hashed_string( "Cart" ) );
    SW_REQUIRE_NOT_NULL( pSceneRoot );
    const PrefabCache::NestedSpawnResult result = cache.spawnNestedInstances( pSceneRoot, *pCart, {}, nullptr, 0 );
    SW_EXPECT_EQUAL( 0u, result._createdCount );
    SW_EXPECT_EQUAL( 1u, result._skippedCount );
    SW_EXPECT_FALSE( NestedSpawnResultTestAccess::isComplete( result ) );
}

/**
 * @brief [PrefabSpawnTemplateTest] 같은 부모 아래 중첩 노드 둘의 지역 id 가 같으면 노드 목록을 받지 않는다 — 부모가 다르면 같은 id 여도 받는다
 * @details 부품 키(`#<16진>`)가 겹치면 바깥 덮어쓰기(`<Part path>`)가 앞 노드에만 얹힌다. 손 · 병합으로 겹친 파일이 조용히 읽히던 자리다.
 */
SW_TEST_CASE( PrefabSpawnTemplateTest, SiblingNodesWithTheSameLocalIDAreRefused )
{
    SW_EXPECT_LOG( "PrefabAsset.NestedLocalIDDuplicate" );
    PrefabInstanceNode wheel{};
    wheel._name       = "Wheel";
    wheel._prefabPath = "game/prefabs/hub/wheel.prefab.xml";
    wheel._localID    = 7;
    PrefabInstanceNode copied = wheel; // 노드 줄을 복사해 붙이고 id 를 그대로 둔 파일
    copied._name              = "WheelCopy";

    PrefabAsset asset;
    SW_EXPECT_FALSE( asset.setNestedInstances( { wheel, copied } ) );
    SW_EXPECT_TRUE( asset.getNestedInstances().empty() );

    copied._parentIndex = 0; // 앞 노드에 붙는 노드 — 부모가 달라 부품 경로(`#7/#7`)가 겹치지 않는다
    SW_EXPECT_TRUE( asset.setNestedInstances( { wheel, copied } ) );
}

SW_TEST_FILE_END()
