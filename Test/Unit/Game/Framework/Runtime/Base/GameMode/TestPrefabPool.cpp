#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)와 콘텐츠 뿌리 읽기가 엔진 서비스를 직접 쓴다
#include "Engine/Base/DevCallTable.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/SubLevelMemberComponent.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/IObjectPoolListener.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/GameMode/PrefabPool.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/PrefabPoolComponentSpawner.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestPrefabPool )

// PrefabPoolTest — 재사용 · 상한 · 미리 만들기 · 다시 내주기 · 조건 돌려받기 · 모두 지우기 · 풀 계약(되돌리기). 인스턴스는 대개 프리팹 대신 코드로 만든 오브젝트다(nogpu). 표시 검사 둘만 프리팹 파일을 읽는다.

using namespace sw;

namespace
{
    /** @struct PrefabPoolTestAccess @brief `PrefabPool` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PrefabPoolTestAccess
    {
        static constexpr const utf8* kGetInactiveCount = "getInactiveCount";
        static constexpr const utf8* kGetActiveCount = "getActiveCount";

        static uint32 getInactiveCount( const PrefabPool& self ) { return test::ReflectedMethod<uint32()>::call( self, kGetInactiveCount ); }
        static uint32 getActiveCount( const PrefabPool& self ) { return test::ReflectedMethod<uint32()>::call( self, kGetActiveCount ); }
    };

    /** @brief 마지막으로 알린 수를 듭니다. 키가 없는 풀에만 새 키를 줍니다. */
    class LatestPoolUsage final : public IObjectPoolListener
    {
    public:
        uint64 _keyCount{ 0 };
        uint32 _usedCount{ 0 };
        uint32 _idleCount{ 0 };

        void onPoolChanged( const GameObjectManager& /*manager*/, string_view /*name*/, uint32 usedCount, uint32 idleCount, uint64& inoutKey ) override
        {
            if ( inoutKey == 0 )
                inoutKey = ++_keyCount;
            _usedCount = usedCount;
            _idleCount = idleCount;
        }
        void onManagerDestroyed( const GameObjectManager& /*manager*/ ) override {}
    };

    struct PrefabPoolTestUtil
    {
        /** @brief 지워졌거나 지워지는 중이면 true 입니다. */
        static bool isGone( GameObjectManager& manager, GameObjectHandle handle )
        {
            const GameObject* pObject = manager.resolveGameObject( handle );
            return pObject == nullptr || pObject->isPendingDestroy();
        }
    };
    using Util = PrefabPoolTestUtil;
} // namespace

/** @brief [PrefabPoolTest] 돌려받은 인스턴스는 꺼 두었다가 같은 오브젝트로 다시 켜진다 */
SW_TEST_CASE( PrefabPoolTest, ReleasedInstanceIsReusedInsteadOfCreated )
{
    GameObjectManager manager;
    PrefabPool        pool    = PrefabPoolComponentSpawner<>::makePool( 4 );
    GameObject*       pObject = pool.acquire( manager, "Shot" );
    SW_REQUIRE_TRUE( pObject != nullptr );
    const GameObjectHandle handle = pObject->getHandle();
    SW_EXPECT_EQUAL( 1u, PrefabPoolTestAccess::getActiveCount( pool ) );

    pool.release( manager, handle );
    SW_EXPECT_EQUAL( 0u, PrefabPoolTestAccess::getActiveCount( pool ) );
    SW_EXPECT_EQUAL( 1u, PrefabPoolTestAccess::getInactiveCount( pool ) );
    SW_EXPECT_FALSE( pObject->isActiveInHierarchy() );
    pool.release( manager, handle ); // 같은 생을 두 번 돌려줘도 두 번 쉬지 않는다
    SW_EXPECT_EQUAL( 1u, PrefabPoolTestAccess::getInactiveCount( pool ) );

    GameObject* pAgain = pool.acquire( manager, "Shot" );
    SW_EXPECT_TRUE( pAgain == pObject );
    SW_EXPECT_TRUE( pAgain->isActiveInHierarchy() );
    SW_EXPECT_EQUAL( uint64{ 1 }, pool.getCreatedCount().get() );
}

/** @brief [PrefabPoolTest] 수가 바뀔 때마다 꺼낸 수 · 쉬는 수를 같은 키로 알리고, 모두 지우면 둘 다 0 이다 */
SW_TEST_CASE( PrefabPoolTest, UsageChangesAreReportedUnderOneKey )
{
    const decltype( DevCallTable::_objectPool )::Suspension               suspension{ DevCallTable::s_table._objectPool };
    LatestPoolUsage                                                         latest;
    const DevCallRegistration<&DevCallTable::_objectPool>::AutoRegister autoRegister{ &latest };
    GameObjectManager                                                       manager;
    PrefabPool                                                              pool = PrefabPoolComponentSpawner<>::makePool( 4 );
    SW_REQUIRE_TRUE( pool.acquire( manager, "Shot" ) != nullptr );
    SW_EXPECT_EQUAL( 1u, pool.prewarm( manager, 1, "Shot" ) );
    SW_EXPECT_EQUAL( 1u, latest._usedCount );
    SW_EXPECT_EQUAL( 1u, latest._idleCount );
    pool.destroyAll( manager );
    SW_EXPECT_EQUAL( 0u, latest._usedCount );
    SW_EXPECT_EQUAL( 0u, latest._idleCount );
    SW_EXPECT_EQUAL( uint64{ 1 }, latest._keyCount ); // 첫 알림에서 받은 키를 풀이 계속 든다
}

/** @brief [PrefabPoolTest] 쉬는 수가 상한이면 돌려받은 인스턴스를 지운다 */
SW_TEST_CASE( PrefabPoolTest, ReleaseBeyondTheIdleLimitDestroys )
{
    GameObjectManager manager;
    PrefabPool        pool   = PrefabPoolComponentSpawner<>::makePool( 1 );
    GameObject*       pFirst = pool.acquire( manager, "Shot" );
    GameObject*       pOther = pool.acquire( manager, "Shot" );
    SW_REQUIRE_TRUE( pFirst != nullptr && pOther != nullptr );
    const GameObjectHandle otherHandle = pOther->getHandle();
    pool.release( manager, pFirst->getHandle() );
    pool.release( manager, otherHandle );
    SW_EXPECT_EQUAL( 1u, PrefabPoolTestAccess::getInactiveCount( pool ) );
    SW_EXPECT_TRUE( Util::isGone( manager, otherHandle ) );
}

/** @brief [PrefabPoolTest] 미리 만든 수는 상한을 넘지 않고, 꺼내도 새로 만들지 않는다 */
SW_TEST_CASE( PrefabPoolTest, PrewarmFillsUpToTheLimit )
{
    GameObjectManager manager;
    PrefabPool        pool = PrefabPoolComponentSpawner<>::makePool( 3 );
    SW_EXPECT_EQUAL( 3u, pool.prewarm( manager, 5, "Shot" ) );
    SW_EXPECT_EQUAL( 3u, PrefabPoolTestAccess::getInactiveCount( pool ) );
    SW_REQUIRE_TRUE( pool.acquire( manager, "Shot" ) != nullptr );
    SW_EXPECT_EQUAL( uint64{ 3 }, pool.getCreatedCount().get() );
}

/** @brief [PrefabPoolTest] 한 번에 만들 수를 정하면 부를 때마다 그만큼만 만들고, 다 차면 0 이다(시작을 여러 프레임에 나누는 디렉터가 끝을 아는 값) */
SW_TEST_CASE( PrefabPoolTest, PrewarmStopsAtTheCreateLimit )
{
    GameObjectManager manager;
    PrefabPool        pool = PrefabPoolComponentSpawner<>::makePool( 3 );
    for ( uint32 idleCount = 1; idleCount <= 3; ++idleCount )
    {
        SW_EXPECT_EQUAL( 1u, pool.prewarm( manager, 3, "Shot", 1 ) );
        SW_EXPECT_EQUAL( idleCount, PrefabPoolTestAccess::getInactiveCount( pool ) );
    }
    SW_EXPECT_EQUAL( 0u, pool.prewarm( manager, 3, "Shot", 1 ) );
}

/** @brief [PrefabPoolTest] 꺼낸 수가 한도면 가장 오래 꺼낸 것을 다시 내주고 새로 만들지 않는다 */
SW_TEST_CASE( PrefabPoolTest, RecyclingHandsBackTheOldestWhenFull )
{
    GameObjectManager manager;
    PrefabPool        pool   = PrefabPoolComponentSpawner<>::makePool( 2 );
    GameObject*       pFirst = pool.acquireRecycling( manager, 2, "Shot" );
    GameObject*       pOther = pool.acquireRecycling( manager, 2, "Shot" );
    SW_REQUIRE_TRUE( pFirst != nullptr && pOther != nullptr && pFirst != pOther );
    SW_EXPECT_TRUE( pool.acquireRecycling( manager, 2, "Shot" ) == pFirst );
    SW_EXPECT_TRUE( pool.acquireRecycling( manager, 2, "Shot" ) == pOther );
    SW_EXPECT_EQUAL( uint64{ 2 }, pool.getCreatedCount().get() );
    SW_EXPECT_EQUAL( 2u, PrefabPoolTestAccess::getActiveCount( pool ) );
}

/** @brief [PrefabPoolTest] 결함: 다시 내주기가 되돌리기를 건너뛰어 앞 생에 붙은 태그(쓰러짐 표시)가 다음 생에 남았다 */
SW_TEST_CASE( PrefabPoolTest, RecycledInstanceStartsFromItsSpawnState )
{
    GameObjectManager manager;
    PrefabPool        pool    = PrefabPoolComponentSpawner<>::makePool( 1 );
    GameObject*       pObject = pool.acquireRecycling( manager, 1, "Shot" );
    SW_REQUIRE_TRUE( pObject != nullptr );
    pObject->addTag( "State.Test"_tag );
    SW_REQUIRE_TRUE( pool.acquireRecycling( manager, 1, "Shot" ) == pObject );
    SW_EXPECT_FALSE( pObject->getTags().hasTag( "State.Test"_tag ) );
}

/** @brief [PrefabPoolTest] 결함: 풀이 돌려받은 오브젝트는 id 가 같아 앞 생을 겨누던 핸들(잠금 조준 · 포탑 · 킬캠)이 다시 꺼낸 생을 가리켰다 — 돌려받기 · 다시 내주기가 핸들을 끊는다 */
SW_TEST_CASE( PrefabPoolTest, HandleOfAnEarlierLifeDoesNotSeeTheNext )
{
    GameObjectManager manager;
    PrefabPool        pool   = PrefabPoolComponentSpawner<>::makePool( 2 );
    GameObject*       pEnemy = pool.acquire( manager, "Enemy" );
    SW_REQUIRE_TRUE( pEnemy != nullptr );
    const GameObjectHandle firstLife = pEnemy->getHandle();
    SW_EXPECT_TRUE( manager.resolveGameObject( firstLife ) == pEnemy );
    pool.release( manager, firstLife );
    SW_EXPECT_TRUE( manager.resolveGameObject( firstLife ) == nullptr );

    SW_REQUIRE_TRUE( pool.acquire( manager, "Enemy" ) == pEnemy );
    const GameObjectHandle secondLife = pEnemy->getHandle();
    SW_EXPECT_TRUE( secondLife != firstLife );
    SW_EXPECT_EQUAL( firstLife.objectID(), secondLife.objectID() );
    SW_EXPECT_TRUE( manager.resolveGameObject( firstLife ) == nullptr );
    SW_EXPECT_TRUE( manager.resolveGameObject( secondLife ) == pEnemy );

    SW_REQUIRE_TRUE( pool.acquireRecycling( manager, 1, "Enemy" ) == pEnemy ); // 쓰던 것을 빼앗아 다시 내준다
    SW_EXPECT_TRUE( manager.resolveGameObject( secondLife ) == nullptr );
    SW_EXPECT_EQUAL( 1u, PrefabPoolTestAccess::getActiveCount( pool ) );
    pool.destroyAll( manager );
    SW_EXPECT_TRUE( manager.resolveGameObject( pEnemy->getHandle() ) == nullptr );
}

/** @brief [PrefabPoolTest] 조건이 참인 것만 돌려받고 모두 지우기는 꺼낸 것까지 지운다 */
SW_TEST_CASE( PrefabPoolTest, ReleaseBusyIfAndDestroyAll )
{
    GameObjectManager manager;
    PrefabPool        pool   = PrefabPoolComponentSpawner<>::makePool( 4 );
    GameObject*       pFirst = pool.acquire( manager, "First" );
    GameObject*       pOther = pool.acquire( manager, "Other" );
    SW_REQUIRE_TRUE( pFirst != nullptr && pOther != nullptr );
    const GameObjectHandle firstHandle = pFirst->getHandle();
    const GameObjectHandle otherHandle = pOther->getHandle();
    pool.releaseIf( manager, [firstHandle]( const GameObject& object )
    { return object.getHandle() == firstHandle; } );
    SW_EXPECT_EQUAL( 1u, PrefabPoolTestAccess::getInactiveCount( pool ) );
    SW_EXPECT_EQUAL( 1u, PrefabPoolTestAccess::getActiveCount( pool ) );

    pool.destroyAll( manager );
    SW_EXPECT_EQUAL( 0u, PrefabPoolTestAccess::getInactiveCount( pool ) );
    SW_EXPECT_EQUAL( 0u, PrefabPoolTestAccess::getActiveCount( pool ) );
    SW_EXPECT_TRUE( Util::isGone( manager, firstHandle ) );
    SW_EXPECT_TRUE( Util::isGone( manager, otherHandle ) );
}

/** @brief [PrefabPoolTest] 한꺼번에 돌려받으면 늦게 꺼낸 것이 먼저 쉬는 목록에 들고(오래 꺼낸 것이 먼저 다시 나온다), 상한을 넘으면 오래 꺼낸 것이 지워진다 */
SW_TEST_CASE( PrefabPoolTest, ReleaseBusyIfKeepsTheLatestWhenOverTheIdleLimit )
{
    GameObjectManager manager;
    PrefabPool        pool    = PrefabPoolComponentSpawner<>::makePool( 2 );
    GameObject*       pOldest = pool.acquire( manager, "Oldest" );
    GameObject*       pMiddle = pool.acquire( manager, "Middle" );
    GameObject*       pNewest = pool.acquire( manager, "Newest" );
    SW_REQUIRE_TRUE( pOldest != nullptr && pMiddle != nullptr && pNewest != nullptr );
    const GameObjectHandle oldestHandle = pOldest->getHandle();
    pool.releaseIf( manager, []( const GameObject& object )
    {
        (void)object;
        return true;
    } );
    SW_EXPECT_EQUAL( 2u, PrefabPoolTestAccess::getInactiveCount( pool ) );
    SW_EXPECT_EQUAL( 0u, PrefabPoolTestAccess::getActiveCount( pool ) );
    SW_EXPECT_TRUE( Util::isGone( manager, oldestHandle ) );
    SW_EXPECT_TRUE( pool.acquire( manager, "Middle" ) == pMiddle ); // 쉬는 목록 [Newest, Middle] 의 끝
    SW_EXPECT_TRUE( pool.acquire( manager, "Newest" ) == pNewest );
}

/** @brief [PrefabPoolTest] 되돌리기를 구현하지 않은 컴포넌트가 붙은 프리팹은 처음 만들 때 오류로 풀이 막히고, 다음 꺼내기도 새로 만들지 않는다(매번 스폰으로 물러서지 않는다) */
SW_TEST_CASE( PrefabPoolTest, ComponentWithoutSpawnStateResetRefusesThePool )
{
    SW_EXPECT_LOG( "PrefabPool.ComponentNotPoolable" ); // 계약 위반 오류가 이 테스트가 보려는 동작이다
    GameObjectManager manager;
    PrefabPool        pool = PrefabPoolComponentSpawner<SceneComponent>::makePool( 4 ); // 되돌리기를 구현하지 않은 컴포넌트
    SW_EXPECT_TRUE( pool.acquire( manager, "Bare" ) == nullptr );
    SW_EXPECT_TRUE( pool.acquire( manager, "Bare" ) == nullptr );
    SW_EXPECT_EQUAL( uint64{ 0 }, pool.getCreatedCount().get() );
    SW_EXPECT_EQUAL( 0u, PrefabPoolTestAccess::getActiveCount( pool ) );
    SW_EXPECT_EQUAL( 0u, pool.prewarm( manager, 2, "Bare" ) );
}

/** @brief [PrefabPoolTest] 링크를 넘어 세계가 적힌 몸도 풀이 돌려받아 바탕 씬에서 다시 내준다 */
SW_TEST_CASE( PrefabPoolTest, ReleasedInstanceForgetsTheLinkedWorld )
{
    GameObjectManager manager;
    PrefabPool        pool    = PrefabPoolComponentSpawner<>::makePool( 1 );
    GameObject*       pObject = pool.acquire( manager, "Traveller" );
    SW_REQUIRE_TRUE( pObject != nullptr );
    SubLevelMemberComponent::assign( *pObject, "Interior" );
    pool.release( manager, pObject->getHandle() );

    SW_REQUIRE_TRUE( pool.acquire( manager, "Traveller" ) == pObject );
    const SubLevelMemberComponent* pMember = pObject->getComponent<SubLevelMemberComponent>();
    SW_REQUIRE_TRUE( pMember != nullptr );
    SW_EXPECT_TRUE( pMember->getWorldName().empty() );
}

/** @brief [PrefabPoolTest] 프리팹으로 스폰하는 풀은 루트에 `PoolableComponent` 가 없는 프리팹을 거절한다(검사 테스트가 모으지 못하는 프리팹은 풀에 들지 못한다) */
SW_TEST_CASE( PrefabPoolTest, PrefabWithoutPoolableMarkRefusesThePool )
{
    SW_EXPECT_LOG( "PrefabPool.PrefabNotPoolable" );
    const test::ScopedScratchDomain domain;
    const string                    unmarked( "<Prefab formatVersion=\"0\" name=\"Unmarked\"><GameObject _schemaVersion=\"0\" _name=\"Unmarked\" _bActive=\"true\">"
                                              "<_listComponent></_listComponent></GameObject></Prefab>" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "unmarked.prefab.xml" ), unmarked ).has_value() );

    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ scope };
    Scene* const                pScene = sceneManager.createEmptyActiveScene( "scenes/unmarkedpool.scene" );
    SW_REQUIRE_NOT_NULL( pScene );
    GameObjectManager& manager = *pScene->getObjectManager();
    PrefabPool         pool{ test::ScopedScratchDomain::makeID( "unmarked.prefab.xml" ).str(), 1, SpawnLifetime::Derived };
    SW_EXPECT_TRUE( pool.acquire( manager, "Unmarked" ) == nullptr );
    SW_EXPECT_EQUAL( uint64{ 0 }, pool.getCreatedCount().get() );
}

/**
 * @brief [PrefabPoolTest] 풀에 드는 콘텐츠 프리팹(`PoolableComponent`)의 컴포넌트는 모두 되돌리기(`resetToSpawnState`)를 구현한다
 * @details 빠지면 그 풀은 첫 생성에서 막혀 적 · 탄 · 이펙트가 나오지 않는다(`PrefabPool.ComponentNotPoolable`). 대상은 콘텐츠의 프리팹 전부에서 표시로 모은다.
 */
SW_TEST_CASE( PrefabPoolTest, EveryComponentOfAPooledContentPrefabCanReset )
{
    if constexpr ( build::kWithClientCode == false )
        SW_TEST_SKIP( "client view components of the content prefabs do not exist in a server build" );
    const AbsolutePath   contentRoot = engine::EngineScopeUtil::getSubsystem<AssetPaths>().getRootFolderPath();
    vector<AbsolutePath> listFile;
    SW_REQUIRE_TRUE( AssetPaths::collectContentFiles( contentRoot, ".xml", listFile ) );

    vector<string> listPooled;
    for ( const AbsolutePath& file : listFile )
    {
        if ( StringUtil::endsWith( file.str(), ".prefab.xml", TextCase::IgnoreCase ) == false )
            continue;
        const string assetID = AssetPaths::normalizeAssetID( AssetPaths::toContentAssetID( contentRoot, file.str() ) );
        PrefabAsset  prefab;
        SW_REQUIRE_TRUE( prefab.loadFromSourceFile( AssetID{ assetID } ) );
        if ( prefab.getStateData().find( "<PoolableComponent" ) != string::npos )
            listPooled.push_back( assetID );
    }
    SW_REQUIRE_TRUE( listPooled.empty() == false );

    // 중첩 인스턴스의 원본은 표시가 없어도 풀이 계층째 되돌리므로 검사 목록에 뒤이어 더한다(도는 중에 늘어 색인으로 돈다).
    for ( size_t index = 0; index < listPooled.size(); ++index )
    {
        const string assetID = listPooled[index];
        PrefabAsset  prefab;
        SW_REQUIRE_TRUE( prefab.loadFromSourceFile( AssetID{ assetID } ) );
        GameObjectManager manager( GameObjectManager::TransientTag{} ); // 컴포넌트만 짓는다(훅 · 에셋 해석 없음)
        PrefabPool        pool{ assetID, 1, SpawnLifetime::Persistent };
        pool.setSpawner( SW_DELEGATE_LAMBDA( PrefabPool::SpawnDelegate, [&prefab]( GameObjectManager& target, const utf8* pName )
        {
            GameObject* pObject = target.createGameObject( hashed_string( pName ) );
            return prefab.applyStateTo( pObject ) ? pObject : nullptr;
        } ) );
        // 빠진 형식은 `PrefabPool.ComponentNotPoolable` 로그가 프리팹 · 컴포넌트 이름을 적는다
        SW_EXPECT_EQUAL( 1u, pool.prewarm( manager, 1, "Pooled" ) );
        for ( const PrefabInstanceNode& node : prefab.getNestedInstances() )
        {
            if ( node._prefabPath.empty() == false )
                listPooled.push_back( node._prefabPath );
        }
    }
}

SW_TEST_FILE_END()
