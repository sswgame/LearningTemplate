#include "pch.h"

#include "Core/String/StringUtil.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectRegistry.h"
#include "Engine/World/Object/GameObject/ObjectIDAllocatorSubsystem.h"
#include "Engine/World/Object/Prefab/PrefabInstanceRegistrySubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/String/HashedStringTestAccess.h"
#include "Unit/Engine/World/Object/GameObject/ObjectDestructionTestAccess.h"
#include "Unit/Engine/World/Object/GameObject/SceneIterationTestAccess.h"
#include "Unit/Engine/World/Object/GameObject/TickModeMoverTestComponent.h"

SW_TEST_FILE_BEGIN( TestObjectLifetime )

// ObjectLifetimeTest — 오브젝트 수명의 두 불변식: 씬을 비우는 중(`clear`) 해체 콜백이 만든 오브젝트도 함께 거두고,
// 삭제 대기 오브젝트에서 뺀 컴포넌트는 지연 파괴로 가 틱 레지스트리가 사라진 컴포넌트를 가리키지 않는다(nogpu).

using namespace sw;

namespace
{
    constexpr float32 kFrameSeconds = 1.0f / 60.0f;
} // namespace

/**
 * @brief [ObjectLifetimeTest] 비우는 중 해체 콜백이 만든 오브젝트도 비운 뒤에는 남지 않는다
 * @details 변이: 한 번만 거두면 해체 콜백이 만든 오브젝트가 대기 목록 · 이름 색인에 남은 채 풀이 비워져 풀린 메모리를 가리킨다(이름으로 찾으면 매달린 포인터).
 */
SW_TEST_CASE( ObjectLifetimeTest, ClearAlsoReapsObjectsCreatedByTeardownCallbacks )
{
    GameObjectManager                          manager;
    uint32                                     spawnCount      = 0;
    GameObject*                                pSpawner        = manager.createGameObject( hashed_string( "Spawner" ) );
    LifetimeSpawnOnDestroyTestComponent* const pSpawnComponent = pSpawner->addComponent<LifetimeSpawnOnDestroyTestComponent>();
    pSpawnComponent->_pSpawnCount                              = &spawnCount;
    manager.beginPlay();
    manager.update( GameSeconds{ kFrameSeconds } );

    manager.clear( ObjectDestructionTestAccess::getKey() );
    SW_EXPECT_EQUAL( 1u, spawnCount ); // 해체 콜백이 정말 만들었다
    SW_EXPECT_TRUE( manager.findGameObjectByName( hashed_string( LifetimeSpawnOnDestroyTestComponent::kSpawnedName ) ) == nullptr );
    manager.update( GameSeconds{ kFrameSeconds } ); // 대기 목록이 비었으니 합치기가 풀린 메모리를 읽지 않는다
    SW_EXPECT_TRUE( manager.findGameObjectByName( hashed_string( "Spawner" ) ) == nullptr );
}

/**
 * @brief [ObjectLifetimeTest] 해체가 해체를 낳는 사슬이 거두기 상한(`GameObjectRegistry::kMaxClearRounds`)을 다 쓰고 끝나면 남김없이 거두고 멈추지 않는다
 * @details 상한을 넘는 사슬은 멈춤(`FatalFormat::reportFatalError`)이라 프로세스 안에서 부를 수 없다. 여기서는 경계를 본다.
 *          변이: 남은 것이 있는지 보기 전에 라운드 수로 멈추게 바꾸면 이 사슬에서 멈춘다.
 */
SW_TEST_CASE( ObjectLifetimeTest, ClearReapsAChainThatUsesEveryRound )
{
    GameObjectManager                          manager;
    uint32                                     spawnCount      = 0;
    GameObject*                                pSpawner        = manager.createGameObject( hashed_string( "ChainSpawner" ) );
    LifetimeSpawnOnDestroyTestComponent* const pSpawnComponent = pSpawner->addComponent<LifetimeSpawnOnDestroyTestComponent>();
    pSpawnComponent->_pSpawnCount                              = &spawnCount;
    pSpawnComponent->_chainLength                              = GameObjectRegistry::kMaxClearRounds - 2; // 컴포넌트 든 오브젝트 15 개 + 맨 끝의 빈 오브젝트 = 16 라운드
    manager.beginPlay();
    manager.update( GameSeconds{ kFrameSeconds } );

    manager.clear( ObjectDestructionTestAccess::getKey() );
    SW_EXPECT_EQUAL( GameObjectRegistry::kMaxClearRounds - 1, spawnCount );
    SW_EXPECT_TRUE( manager.findGameObjectByName( hashed_string( LifetimeSpawnOnDestroyTestComponent::kSpawnedName ) ) == nullptr );
    manager.update( GameSeconds{ kFrameSeconds } );
}

/**
 * @brief [ObjectLifetimeTest] 해체 콜백이 같은 id 로 다시 만든 오브젝트의 id 는 소멸 알림(`onObjectsDestroyed`)에 들지 않는다
 * @details 받는 쪽은 알린 id 의 기록을 지운다. 다시 만든 오브젝트는 살아 있으니 그 기록이 남아야 한다.
 *          변이: 산 id 거르기를 오브젝트 해체(콜백) 앞으로 옮기면 그때는 아직 다시 만들기 전이라 id 가 알려지고 항목이 지워진다.
 */
SW_TEST_CASE( ObjectLifetimeTest, IDRecreatedByTeardownCallbackIsNotAnnouncedAsDestroyed )
{
    GameObjectManager                          manager;
    PrefabInstanceRegistrySubsystem&           registry        = manager.getSubsystem<PrefabInstanceRegistrySubsystem>();
    uint32                                     spawnCount      = 0;
    GameObject*                                pSpawner        = manager.createGameObject( hashed_string( "Respawner" ) );
    LifetimeSpawnOnDestroyTestComponent* const pSpawnComponent = pSpawner->addComponent<LifetimeSpawnOnDestroyTestComponent>();
    pSpawnComponent->_pSpawnCount                              = &spawnCount;
    pSpawnComponent->_bReuseOwnerID                            = SW_TRUE;
    const uint64 objectID                                      = pSpawner->getObjectID();
    registry.registerNestedPart( objectID, objectID, "prefabs/part.prefab.xml", "Respawner", 0 );
    manager.beginPlay();
    manager.update( GameSeconds{ kFrameSeconds } );

    manager.destroyGameObject( pSpawner );
    manager.processDeferredDestruction( ObjectDestructionTestAccess::getKey() );
    SW_EXPECT_EQUAL( 1u, spawnCount );
    const GameObject* const pRecreated = manager.findGameObjectByID( objectID );
    SW_REQUIRE_NOT_NULL( pRecreated ); // 같은 id 를 받았다(이름이 다르면 새 id 로 만든 것이다)
    SW_EXPECT_TRUE( pRecreated->getName() == hashed_string( LifetimeSpawnOnDestroyTestComponent::kSpawnedName ) );
    SW_EXPECT_NOT_NULL( registry.findNestedPart( objectID ) );
}

/**
 * @brief [ObjectLifetimeTest] 깊은 계층(4096 단)도 루트를 끄면 맨 끝 자손까지 꺼지고, 루트를 지우면 자손이 모두 지워진다
 * @details 활성 전파와 파괴는 자손을 명시적 스택으로 걷는다. 변이: 둘 중 하나를 자식마다 자기를 부르는 재귀로 되돌리면 호출 깊이가 계층 깊이가 되어 스택이 넘칠 수 있다.
 */
SW_TEST_CASE( ObjectLifetimeTest, DeepHierarchyActivationAndDestroyDoNotRecurse )
{
    constexpr uint32  kDepth = 4096;
    GameObjectManager manager;
    GameObject*       pRoot = manager.createGameObject( hashed_string( "DeepRoot" ) );
    (void)pRoot->addComponent<SceneComponent>();
    GameObject* pLeaf = pRoot;
    for ( uint32 depth = 1; depth < kDepth; ++depth )
    {
        GameObject* pChild = manager.createGameObject( hashed_string( "DeepNode" ) );
        (void)pChild->addComponent<SceneComponent>();
        SW_REQUIRE_TRUE( pChild->attachToParent( pLeaf ) );
        pLeaf = pChild;
    }
    manager.update( GameSeconds{ kFrameSeconds } );
    SW_REQUIRE_TRUE( pLeaf->isActiveInHierarchy() );

    pRoot->setActive( false );
    SW_EXPECT_FALSE( pLeaf->isActiveInHierarchy() );
    pRoot->setActive( true );
    SW_EXPECT_TRUE( pLeaf->isActiveInHierarchy() );

    const GameObjectHandle leafHandle = pLeaf->getHandle();
    manager.destroyGameObject( pRoot );
    SW_EXPECT_TRUE( pLeaf->isPendingDestroy() );
    manager.update( GameSeconds{ kFrameSeconds } );
    SW_EXPECT_TRUE( manager.resolveGameObject( leafHandle ) == nullptr );
}

/**
 * @brief [ObjectLifetimeTest] 삭제 대기 오브젝트에서 뺀 틱 컴포넌트는 지연 파괴로 가고, 그 사이 프레임이 돌아도 사라진 컴포넌트를 틱하지 않는다
 * @details 변이: 바로 해체하면 삭제 대기 오브젝트는 틱 레지스트리에 자기를 다시 알리지 않아, 틱 파도가 해체된 컴포넌트를 가리킨 채 남는다.
 */
SW_TEST_CASE( ObjectLifetimeTest, ComponentRemovedFromADyingObjectIsDeferred )
{
    GameObjectManager          manager;
    GameObject*                pObject        = manager.createGameObject( hashed_string( "Dying" ) );
    TickModeMainTestComponent* pTickComponent = pObject->addComponent<TickModeMainTestComponent>();
    manager.beginPlay();
    manager.update( GameSeconds{ kFrameSeconds } );
    const GameObjectHandle handle = pObject->getHandle();

    manager.destroyGameObject( pObject );
    SW_REQUIRE_TRUE( pObject->removeComponent( pTickComponent ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), pObject->getComponents().size() ); // 아직 해체하지 않았다(삭제 대기로 목록에 남는다) — 지연 파괴가 오브젝트와 함께 거둔다
    SW_EXPECT_TRUE( pTickComponent->isPendingDestroy() );

    manager.update( GameSeconds{ kFrameSeconds } );
    manager.update( GameSeconds{ kFrameSeconds } );
    SW_EXPECT_TRUE( manager.resolveGameObject( handle ) == nullptr );
}

/**
 * @brief [ObjectLifetimeTest] 오브젝트를 지울 때 컴포넌트를 모두 끝낸 뒤 소멸한다 — 뒤 컴포넌트의 onEndPlay 가 앞 형제를 아직 산 채로 본다
 * @details 변이: 컴포넌트마다 끝내기 → 소멸을 차례로 하면 하우징 부지의 onEndPlay 가 먼저 소멸한 판 상태의 땅에 반납한다(meadowvillage game.load 크래시).
 */
SW_TEST_CASE( ObjectLifetimeTest, AllComponentsEndPlayBeforeAnyIsDestroyed )
{
    bool                                 bFirstAlive      = true;
    bool                                 bSecondAlive     = true;
    bool                                 bFirstAliveAtEnd = false;
    GameObjectManager                    manager;
    GameObject*                          pObject = manager.createGameObject( hashed_string( "Village" ) );
    LifetimeEndPlaySiblingTestComponent* pFirst  = pObject->addComponent<LifetimeEndPlaySiblingTestComponent>();
    LifetimeEndPlaySiblingTestComponent* pSecond = pObject->addComponent<LifetimeEndPlaySiblingTestComponent>();
    pFirst->_pAlive                              = &bFirstAlive;
    pSecond->_pAlive                             = &bSecondAlive;
    pSecond->_pSibling                           = pFirst;
    pSecond->_pSiblingAliveAtEnd                 = &bFirstAliveAtEnd;
    manager.beginPlay();
    manager.update( GameSeconds{ kFrameSeconds } );

    manager.destroyGameObject( pObject );
    manager.update( GameSeconds{ kFrameSeconds } );
    SW_EXPECT_FALSE( bFirstAlive ); // 정말 소멸했다
    SW_EXPECT_TRUE( bFirstAliveAtEnd );
}

/**
 * @brief [ObjectLifetimeTest] 컴포넌트 풀 표는 같은 타입에 같은 항목을 주고, 타입 없는 요청에는 항목을 만들지 않는다
 * @details 변이: `getOrCreate` 가 매번 새 항목을 만들면 생성과 해제가 다른 풀을 가리키고 둘째 단언이 진다.
 */
SW_TEST_CASE( ObjectLifetimeTest, ComponentPoolTableGivesOneEntryPerType )
{
    ComponentPoolTable        table;
    const TypeInfo* const     pType  = TickModeMainTestComponent::StaticType();
    constexpr size_t          kSize  = sizeof( TickModeMainTestComponent );
    constexpr size_t          kAlign = alignof( TickModeMainTestComponent );
    ComponentPoolEntry* const pEntry = table.getOrCreate( pType, kSize, kAlign );
    SW_REQUIRE_NOT_NULL( pEntry );
    SW_EXPECT_TRUE( table.getOrCreate( pType, kSize, kAlign ) == pEntry );
    SW_EXPECT_TRUE( table.getOrCreate( nullptr, kSize, kAlign ) == nullptr );
    SW_EXPECT_EQUAL( size_t( 1 ), table.getEntries().size() );
    SW_EXPECT_TRUE( pEntry->_pType == nullptr ); // 버킷에 넣은 것이 없으면 타입 포인터를 쥐지 않는다
    table.clearPools();
}

/**
 * @brief [ObjectLifetimeTest] 붙인 컴포넌트는 타입 버킷에 들고, 오브젝트를 지우면 버킷이 비어 타입 포인터를 놓는다
 * @details 변이: 버킷에서 빼지 않거나 빈 버킷이 타입 포인터를 쥐면 매니저를 없앨 때 `ComponentPoolTable::clearPools` 의 단언이 멈춘다.
 */
SW_TEST_CASE( ObjectLifetimeTest, ComponentBucketEmptiesWhenItsObjectIsDestroyed )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Bucketed" ) );
    SW_REQUIRE_NOT_NULL( pObject->addComponent<TickModeMainTestComponent>() );
    const auto countVisited = [&manager]()
    {
        uint32 visitedCount = 0;
        manager.forEachComponentOfType<TickModeMainTestComponent>( SceneIterationTestAccess::getKey(), [&visitedCount]( TickModeMainTestComponent* ) { ++visitedCount; } );
        return visitedCount;
    };
    SW_REQUIRE_EQUAL( 1u, countVisited() ); // 순회가 버킷을 본다 — 아래 0 이 빈 순회가 아니다

    manager.destroyGameObject( pObject );
    manager.update( GameSeconds{ kFrameSeconds } );
    SW_EXPECT_EQUAL( 0u, countVisited() );
}

/**
 * @brief [ObjectLifetimeTest] id 표의 칸 수(2^22)만큼 떨어진 id 둘이 함께 살면 나중 것은 넘침 맵에 들고, 둘 다 id 로 찾힌다. 지운 것은 찾히지 않는다.
 * @details 변이: 레지스트리가 넘침 수가 0 이 아닐 때 맵을 보지 않으면 둘째 오브젝트 찾기가, 파괴가 표에서 빼지 않으면 지운 id 찾기 단언이 진다.
 */
SW_TEST_CASE( ObjectLifetimeTest, ObjectIDTableOverflowsWhenTwoLiveIDsShareASlot )
{
    GameObjectManager manager;
    GameObject*       pFirst  = manager.createGameObject( hashed_string( "SlotOwner" ) );
    GameObject*       pSecond = manager.createGameObjectWithID( hashed_string( "SlotSharer" ), pFirst->getObjectID() + GameObjectRegistry::ObjectIDTable::kSlotCount );
    SW_REQUIRE_EQUAL( pFirst->getObjectID() + GameObjectRegistry::ObjectIDTable::kSlotCount, pSecond->getObjectID() );
    SW_EXPECT_TRUE( manager.findGameObjectByID( pFirst->getObjectID() ) == pFirst );
    SW_EXPECT_TRUE( manager.findGameObjectByID( pSecond->getObjectID() ) == pSecond );
    SW_EXPECT_TRUE( manager.resolveGameObject( pSecond->getHandle() ) == pSecond );

    const uint64 secondID = pSecond->getObjectID();
    manager.destroyGameObject( pSecond );
    manager.update( GameSeconds{ kFrameSeconds } );
    SW_EXPECT_TRUE( manager.findGameObjectByID( secondID ) == nullptr );
    SW_EXPECT_TRUE( manager.findGameObjectByID( pFirst->getObjectID() ) == pFirst );
}

/**
 * @brief [ObjectLifetimeTest] id 표는 id 의 아래 비트로 칸을 고르고, 같은 칸의 다른 id 는 칸에서 찾지 않는다
 * @details 변이: 감긴 id 가 들어온 뒤에도 오브젝트의 id 를 견주지 않으면 마지막 단언(옛 id 가 새 id 의 오브젝트로 풀린다)이 진다.
 */
SW_TEST_CASE( ObjectLifetimeTest, ObjectIDTablePicksTheSlotByTheIDLowBits )
{
    GameObjectManager manager;
    GameObject*       pFirst    = manager.createGameObject( hashed_string( "TableFirst" ) );
    const uint64      firstID   = pFirst->getObjectID();
    const uint64      wrappedID = firstID + GameObjectRegistry::ObjectIDTable::kSlotCount;
    GameObject*       pWrapped  = manager.createGameObjectWithID( hashed_string( "TableWrapped" ), wrappedID );
    SW_REQUIRE_EQUAL( wrappedID, pWrapped->getObjectID() );

    GameObjectRegistry::ObjectIDTable table;
    table.insert( firstID, pFirst );
    SW_EXPECT_TRUE( table.findInSlot( firstID ) == pFirst );
    SW_EXPECT_TRUE( table.find( firstID ) == pFirst );
    SW_EXPECT_TRUE( table.findInSlot( wrappedID ) == nullptr ); // 같은 칸이지만 다른 id 다
    SW_EXPECT_TRUE( table.find( firstID + 1 ) == nullptr );
    SW_EXPECT_EQUAL( 0u, table.getOverflowCount() );

    table.erase( firstID, pFirst );
    SW_EXPECT_TRUE( table.find( firstID ) == nullptr );

    table.insert( wrappedID, pWrapped );
    SW_EXPECT_TRUE( table.findInSlot( wrappedID ) == pWrapped );
    SW_EXPECT_EQUAL( 0u, table.getOverflowCount() );
    SW_EXPECT_TRUE_MSG( table.findInSlot( firstID ) == nullptr, "감긴 id 가 든 칸을 옛 id 로 찾았습니다" );
}

/**
 * @brief [ObjectLifetimeTest] 칸을 다른 오브젝트가 쓰면 나중 것은 넘침 맵에 들고, 잠금 없는 찾기는 맵을 보지 않는다. 비우기는 칸과 맵을 함께 비운다
 * @details 변이: `insert` 가 막힌 칸을 덮어쓰면 첫 오브젝트 단언이, `erase` 가 넘침 수를 고치지 않으면 넘침 수 단언이 진다.
 */
SW_TEST_CASE( ObjectLifetimeTest, ObjectIDTableKeepsTheSecondObjectOfASlotInTheOverflowMap )
{
    GameObjectManager manager;
    GameObject*       pFirst  = manager.createGameObject( hashed_string( "SlotFirst" ) );
    const uint64      firstID = pFirst->getObjectID();
    const uint64      laterID = firstID + GameObjectRegistry::ObjectIDTable::kSlotCount;
    GameObject*       pLater  = manager.createGameObjectWithID( hashed_string( "SlotLater" ), laterID );
    SW_REQUIRE_EQUAL( laterID, pLater->getObjectID() );

    GameObjectRegistry::ObjectIDTable table;
    table.insert( firstID, pFirst );
    table.insert( laterID, pLater ); // 칸은 pFirst 가 쓰고 있다
    SW_EXPECT_EQUAL( 1u, table.getOverflowCount() );
    SW_EXPECT_TRUE( table.findInSlot( firstID ) == pFirst );
    SW_EXPECT_TRUE( table.findInSlot( laterID ) == nullptr );
    SW_EXPECT_TRUE( table.find( laterID ) == pLater );

    table.insert( firstID, pFirst ); // 같은 오브젝트를 다시 넣으면 칸에 그대로 둔다
    SW_EXPECT_EQUAL( 1u, table.getOverflowCount() );

    table.erase( laterID, pLater );
    SW_EXPECT_EQUAL( 0u, table.getOverflowCount() );
    SW_EXPECT_TRUE( table.find( laterID ) == nullptr );
    SW_EXPECT_TRUE( table.find( firstID ) == pFirst );

    table.insert( laterID, pLater );
    table.clear();
    SW_EXPECT_EQUAL( 0u, table.getOverflowCount() );
    SW_EXPECT_TRUE( table.find( firstID ) == nullptr && table.find( laterID ) == nullptr );
    table.insert( laterID, pLater ); // 비운 뒤에는 칸이 비어 칸에 든다
    SW_EXPECT_TRUE( table.findInSlot( laterID ) == pLater );
    SW_EXPECT_EQUAL( 0u, table.getOverflowCount() );
}

/**
 * @brief [ObjectLifetimeTest] 순회 콜백 안에서 같은 매니저를 이름 · 넘침 맵 id · 밑 이름 · 전체 목록 · 중첩 순회로 찾아도 공유 잠금을 다시 잡지 않는다
 * @details 같은 스레드가 공유 잠금을 다시 잡으면 그 사이 기다리기 시작한 배타 잠금 뒤에 서서 자기를 기다린다(SRWLOCK 은 쓰기 우선).
 *          변이: 찾기가 `ScopedIteration::isIterating( *this )` 를 보지 않고 늘 잠그면 검사 빌드의 `sw::spin_lock` 재진입 검사에 걸려 멈춘다.
 */
SW_TEST_CASE( ObjectLifetimeTest, LookupsInsideIterationDoNotLockTheRegistryAgain )
{
    GameObjectManager manager;
    GameObject*       pFirst  = manager.createGameObject( hashed_string( "IterOwner" ) );
    GameObject*       pSecond = manager.createGameObjectWithID( hashed_string( "IterSharer" ), pFirst->getObjectID() + GameObjectRegistry::ObjectIDTable::kSlotCount );
    SW_REQUIRE_EQUAL( pFirst->getObjectID() + GameObjectRegistry::ObjectIDTable::kSlotCount, pSecond->getObjectID() ); // 같은 칸이라 넘침 맵 찾기(잠그는 길)를 탄다
    manager.update( GameSeconds{ kFrameSeconds } );

    uint32 visitCount = 0;
    uint32 foundCount = 0;
    manager.forEachGameObject( SceneIterationTestAccess::getKey(), [&]( GameObject* )
    {
        ++visitCount;
        foundCount += manager.findGameObjectByID( pSecond->getObjectID() ) == pSecond ? 1u : 0u;
        foundCount += manager.findGameObjectByName( hashed_string( "IterOwner" ) ) == pFirst ? 1u : 0u;
        vector<GameObject*> listObject;
        manager.getAllGameObjects( SceneIterationTestAccess::getKey(), listObject );
        foundCount += listObject.size() == 2u ? 1u : 0u;
        uint32 innerCount = 0;
        manager.forEachGameObject( SceneIterationTestAccess::getKey(), [&innerCount]( GameObject* ) { ++innerCount; } );
        foundCount += innerCount == 2u ? 1u : 0u;
    } );
    SW_EXPECT_EQUAL( 2u, visitCount );
    SW_EXPECT_EQUAL( 8u, foundCount );
}

/**
 * @brief [ObjectLifetimeTest] 핸들로 지우면 그 생만 지운다. 빈 핸들, 다른 생을 가리키는 핸들, 이미 지운 핸들은 아무것도 하지 않고, 목록 지우기는 목록을 비운다
 * @details 변이: 핸들 지우기가 세대를 보지 않고 id 로만 찾으면 남긴 오브젝트 단언이, 목록을 비우지 않으면 목록 크기 단언이 진다.
 */
SW_TEST_CASE( ObjectLifetimeTest, DestroyByHandleRemovesOnlyThatLife )
{
    GameObjectManager      manager;
    GameObject*            pKept        = manager.createGameObject( hashed_string( "Kept" ) );
    GameObject*            pTarget      = manager.createGameObject( hashed_string( "Target" ) );
    const GameObjectHandle keptHandle   = pKept->getHandle();
    const GameObjectHandle targetHandle = pTarget->getHandle();
    const GameObjectHandle otherLife    = GameObjectHandle::make( keptHandle.objectID(), static_cast<uint16>( keptHandle.generation() + 1 ) );

    manager.destroyGameObject( GameObjectHandle{} );
    manager.destroyGameObject( otherLife );
    manager.destroyGameObject( targetHandle );
    manager.update( GameSeconds{ kFrameSeconds } );
    SW_EXPECT_TRUE( manager.resolveGameObject( keptHandle ) == pKept );
    SW_EXPECT_TRUE( manager.resolveGameObject( targetHandle ) == nullptr );

    vector<GameObjectHandle> listHandle;
    listHandle.push_back( keptHandle );
    listHandle.push_back( targetHandle ); // 이미 지운 대상
    manager.destroyGameObjects( listHandle );
    SW_EXPECT_TRUE( listHandle.empty() );
    manager.update( GameSeconds{ kFrameSeconds } );
    SW_EXPECT_TRUE( manager.resolveGameObject( keptHandle ) == nullptr );
}

/**
 * @brief [ObjectLifetimeTest] 핸들 세대는 끝에서 감기지 않는다 — 끝에 닿으면 `invalidateHandles` 가 거절해 풀이 그 오브젝트를 지운다
 * @details 변이: 세대를 그대로 올리면 65,536 번째에 0 으로 감겨 첫 생의 핸들이 다시 풀리고, 이 케이스의 첫 핸들 단언이 진다.
 */
SW_TEST_CASE( ObjectLifetimeTest, HandleGenerationDoesNotWrap )
{
    GameObjectManager      manager;
    GameObject*            pObject   = manager.createGameObject( hashed_string( "Pooled" ) );
    const GameObjectHandle firstLife = pObject->getHandle();
    uint32                 bumpCount = 0;
    while ( pObject->invalidateHandles() )
    {
        ++bumpCount;
    }
    SW_EXPECT_EQUAL( uint32{ GameObjectHandle::kMaxGeneration } - firstLife.generation(), bumpCount );
    SW_EXPECT_EQUAL( uint32{ GameObjectHandle::kMaxGeneration }, uint32{ pObject->getHandle().generation() } );
    SW_EXPECT_TRUE( manager.resolveGameObject( firstLife ) == nullptr );
    SW_EXPECT_TRUE( manager.resolveGameObject( pObject->getHandle() ) == pObject );
}

/** @brief [ObjectLifetimeTest] 결함: 번호를 붙이려고 긴 이름을 바이트 96 에서 잘라 한글 글자 한가운데가 잘린 이름이 생겼다. 밑 이름은 글자 경계에서 잘린다 */
SW_TEST_CASE( ObjectLifetimeTest, LongNameIsCutAtCharacterBoundary )
{
    string name{ "a" };
    for ( uint32 charIndex = 0; charIndex < 40; ++charIndex )
    {
        name += "\xEA\xB0\x80"; // 가(3 바이트) — 1 + 3k 바이트라 96 은 글자 한가운데다
    }
    GameObjectManager manager;
    const string_view   nameView{ name.c_str(), name.size() };
    const hashed_string requested{ nameView };
    (void)manager.createGameObject( requested );
    GameObject* const pRenamed = manager.createGameObject( requested );
    SW_REQUIRE_NOT_NULL( pRenamed );
    const size_t baseSize = StringUtil::floorToUTF8Boundary( nameView, GameObjectRegistry::kMaxBaseNameBytes );
    SW_EXPECT_EQUAL( size_t{ 94 }, baseSize );
    const string_view renamed = pRenamed->getName().view();
    SW_EXPECT_TRUE( renamed.substr( 0, baseSize ) == nameView.substr( 0, baseSize ) );
    SW_EXPECT_TRUE( renamed.substr( baseSize ) == string_view{ "_2" } );
}

/**
 * @brief [ObjectLifetimeTest] 번호 이름은 지운 오브젝트의 번호를 다시 써 전역 이름 풀을 채우지 않고, 풀이 상한에 닿으면 새 번호 이름을 만들지 않는다.
 * @details 풀이 차면 엔진의 새 이름이 모두 None 이 된다. id 표는 풀보다 많은 오브젝트를 받으므로 번호 이름의 상한은 풀 쪽이 정한다.
 */
SW_TEST_CASE( ObjectLifetimeTest, NumberedNamesStayInsideTheNamePool )
{
    SW_EXPECT_TRUE( HashedStringPool::kNumberedNameBudget < HashedStringPool::kCapacity );

    GameObjectManager manager;
    // 센 수는 프로세스 몫이라 앞서 돈 케이스가 남긴 값이 있다. 이 케이스의 루프가 더한 차이만 본다
    const uint32 internCountBefore = HashedStringTestAccess::getNumberedNameCount();
    (void)manager.createGameObject( hashed_string( "PoolChurnBullet" ) );
    for ( uint32 spawnIndex = 0; spawnIndex < 200; ++spawnIndex )
    {
        GameObject* const pBullet = manager.createGameObject( hashed_string( "PoolChurnBullet" ) );
        SW_REQUIRE_NOT_NULL( pBullet );
        manager.destroyGameObject( pBullet );
        manager.update( GameSeconds{ kFrameSeconds } );
    }
    SW_EXPECT_TRUE( hashed_string::findInterned( "PoolChurnBullet_3" ).empty() ); // 번호 2 만 돌려 썼다
    // 상한은 풀 전체가 아니라 번호 이름이 새로 넣은 몫을 센다. 돌려 쓴 번호는 다시 세지 않는다(앞 실행이 이미 넣었으면 0).
    SW_EXPECT_TRUE( HashedStringTestAccess::getNumberedNameCount() - internCountBefore <= 1u );
}

/**
 * @brief [ObjectLifetimeTest] 같은 밑 이름으로 만든 오브젝트 여럿을 병합 전에 반만 지워도 나머지는 밑 이름 · id 로 그대로 찾힌다
 * @details 대기 목록 · 밑 이름 색인에서 빼기를 오브젝트마다 목록 훑기에서 한 번 훑기 · 집합으로 바꿨다. 변이: 모은 집합으로 대기 목록을 거르지 않으면
 *          지운 오브젝트가 대기 목록에 남아 병합이 풀린 메모리를 목록에 올리고, 집합에서 빼지 않으면 밑 이름 찾기가 64 개를 돌려준다.
 */
SW_TEST_CASE( ObjectLifetimeTest, DestroyingHalfOfUnmergedSameNameObjectsKeepsTheRest )
{
    constexpr uint32    kCount = 64;
    GameObjectManager   manager;
    vector<GameObject*> listBullet;
    for ( uint32 index = 0; index < kCount; ++index )
    {
        GameObject* const pBullet = manager.createGameObject( hashed_string( "MassBullet" ) );
        SW_REQUIRE_NOT_NULL( pBullet );
        listBullet.push_back( pBullet );
    }
    vector<uint64> listKeptID;
    for ( uint32 index = 0; index < kCount; ++index )
    {
        if ( index % 2 == 0 )
            manager.destroyGameObject( listBullet[index] );
        else
            listKeptID.push_back( listBullet[index]->getObjectID() );
    }
    manager.update( GameSeconds{ kFrameSeconds } );

    vector<GameObject*> listFound;
    manager.collectGameObjectsByBaseName( "MassBullet", listFound );
    SW_EXPECT_EQUAL( size_t{ kCount / 2 }, listFound.size() );
    for ( const uint64 objectID : listKeptID )
    {
        SW_EXPECT_NOT_NULL( manager.findGameObjectByID( objectID ) );
    }
    manager.update( GameSeconds{ kFrameSeconds } ); // 병합 · 틱이 지운 오브젝트를 다시 보지 않는다
}

/**
 * @brief [ObjectLifetimeTest] id 공간이 다른 두 매니저의 번호 이름이 풀의 한 몫에서 세인다
 * @details 변이: 몫을 id 공간(엔진 · 엔진 없는 매니저마다)이 세면 공간마다 풀의 3/4 를 받아 합이 풀을 넘고, 이 케이스에서 한 매니저의 이름이 다른 매니저의 수에 보이지 않는다.
 */
SW_TEST_CASE( ObjectLifetimeTest, NumberedNamesOfEveryManagerShareOnePoolBudget )
{
    // 번호 공간 칸을 비우면 매니저가 제 것을 갖는다(엔진이 여럿인 프로세스와 같은 꼴)
    SceneEngineSubsystems services = SceneEngineSubsystems::makeFromBoundEngine();
    services._pObjectIDAllocator   = nullptr;
    GameObjectManager managerA{ services };
    GameObjectManager managerB{ services };
    SW_EXPECT_TRUE( &managerA.getObjectIDAllocator() != &managerB.getObjectIDAllocator() );
    // 같은 실행에서 앞서 넣은 번호 이름은 다시 세지 않는다
    const uint32 expectedNew = ( hashed_string::findInterned( "BudgetShareA_2" ).empty() ? 1u : 0u ) + ( hashed_string::findInterned( "BudgetShareB_2" ).empty() ? 1u : 0u );
    const uint32 countBefore = HashedStringTestAccess::getNumberedNameCount();
    for ( uint32 spawnIndex = 0; spawnIndex < 2; ++spawnIndex )
    {
        SW_REQUIRE_NOT_NULL( managerA.createGameObject( hashed_string( "BudgetShareA" ) ) );
        SW_REQUIRE_NOT_NULL( managerB.createGameObject( hashed_string( "BudgetShareB" ) ) );
    }
    SW_EXPECT_EQUAL( expectedNew, HashedStringTestAccess::getNumberedNameCount() - countBefore );
}

SW_TEST_FILE_END()
