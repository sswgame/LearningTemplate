// GameModeReplayKeyTest — 디렉터가 `spawnPrefab` 으로 세운 바디 있는 적이 든 리플레이 키를 되돌린 뒤의 물리가 찍은 뒤와 같다(nogpu).
#include "pch.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처가 엔진 서비스(`AssetPaths`)를 직접 쓴다

#include "Core/File/FileUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Object/Component/ComponentStateCodec.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/Prefab/PrefabCache.h"
#include "Engine/Physics/Component/RigidBodyComponent.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Flow/GameInstance.h"
#include "Game/Framework/Runtime/Base/Save/Local/MemoryLocalStore.h"
#include "Game/Framework/Runtime/Base/Save/LocalStoreSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Controller/ControlSceneRewindWorld.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Content/ScopedScratchDomain.h"
#include "Unit/Game/Framework/Runtime/Character/Control/GameModeEnemyTestComponent.h"
#include "Game/Framework/Runtime/Base/Save/Local/MemoryLocalStoreBackend.h"

using namespace sw;

void sw::DerivedOwnerTestComponent::onBeginPlay()
{
    Component::onBeginPlay();
    AssetManager* const      pAssets  = game::findSubsystem<AssetManager>();
    GameObject* const        pOwner   = getOwner();
    GameObjectManager* const pManager = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
    GameObject* const        pBody    = pAssets != nullptr && pManager != nullptr ? pAssets->getAssetCache<PrefabCache>().spawnDerived( pManager, _bodyPrefab, *this, 0, "OwnedBody" ) : nullptr;
    GameModeBodyCounterTestComponent::decorate( pBody );
    _body = pBody != nullptr ? pBody->getHandle() : GameObjectHandle{};
}

namespace
{
    struct GameModeReplayKeyTestUtil
    {
        /** @brief @p pObject 의 첫 강체의 월드 자리입니다. 강체가 없으면 (-1e9, -1e9, -1e9) 입니다. */
        static float3 readBodyPosition( const GameObject* pObject )
        {
            const RigidBodyComponent* pBody = pObject != nullptr ? pObject->getComponent<RigidBodyComponent>() : nullptr;
            return pBody != nullptr ? pBody->getWorldPosition() : float3{ -1.0e9f, -1.0e9f, -1.0e9f };
        }

        static bool isSame( const float3& left, const float3& right ) { return left._x == right._x && left._y == right._y && left._z == right._z; }

        /** @brief @p pObject 의 몸 상태 수(`GameModeBodyCounterTestComponent`)입니다. 없으면 uint32 최댓값입니다. */
        static uint32 readBodyCount( const GameObject* pObject )
        {
            const GameModeBodyCounterTestComponent* pCounter = pObject != nullptr ? pObject->getComponent<GameModeBodyCounterTestComponent>() : nullptr;
            return pCounter != nullptr ? pCounter->_tickCount : ~uint32{ 0 };
        }
    };

    /** @brief 디렉터 상태를 리플레이 키에 싣는 게임 인스턴스입니다(플레이그라운드와 같은 등록 한 줄). 기동하지 않고 키 찍기 · 되돌리기만 쓴다. */
    class GameModeKeyTestGame final : public GameInstance
    {
    public:
        explicit GameModeKeyTestGame( MemoryLocalStoreBackend& database )
            : GameInstance( make_unique<LocalStoreSubsystem>( make_unique<MemoryLocalStore>( &database, LocalSealContext{} ) ) )
        {
            getStateSnapshot().registerStatefulComponent<GameModeComponent>();
            getStateSnapshot().registerStatefulComponent<GameModeBodyCounterTestComponent>();
        }
    };
} // namespace

/**
 * @brief [GameModeReplayKeyTest] 결함: 디렉터가 `spawnPrefab` 으로 세운 적은 찍을 때 걷고 다음 틱에 다시 세워, 바디가 있는 적이 리플레이 키에 들면
 *        물리 상태가 그 바디를 짝짓지 못했다(`PhysicsScene.SimulationStateUserDataUnmapped`). 짝 열쇠가 세운 차례였을 때는 상태 목록을 swap-and-pop 으로
 *        지우는 디렉터의 복원 차례가 세운 차례와 달라 짝이 바뀌었다.
 *        세우는 공용 길이 (디렉터, 상태의 스폰 번호)를 적어, 되돌리면 적이 복원 안에서 새 id 로 서고 300 스텝의 적 자리가 찍은 뒤의 300 스텝과 비트까지 같다.
 * @details 적 셋을 세우고 첫 칸을 지워(맨 끝이 그 칸을 메운다) 하나를 더 세운다. 상태 차례는 3, 2, 4 이고 세운 차례는 2, 3, 4 다.
 *          가운데 칸을 지우면 맨 끝이 앞으로 와도 차례가 그대로라 첫 칸을 지운다.
 *          적 사이에 바디 없는 효과도 세운다. 복원은 효과를 다시 세우지 않으므로 효과가 차례에 들면 뒤 적의 짝이 어긋난다.
 *          되돌릴 씬은 찍은 씬과 다른 id 차례로 매겨진다(빈 오브젝트를 먼저 만든다).
 */
SW_TEST_CASE( GameModeReplayKeyTest, SpawnedEnemyKeyReplaysExactly )
{
    constexpr uint32                kStepCount = 300;
    constexpr float32               kStep      = 1.0f / 60.0f;
    const test::ScopedScratchDomain domain;
    const string                    enemyPrefab( "<Prefab formatVersion=\"0\" name=\"Enemy\"><GameObject _schemaVersion=\"0\" _name=\"Enemy\" _bActive=\"true\"><_listComponent>"
                                                                    "<RigidBodyComponent _localID=\"7001\" _mass=\"2\"><_listShape><PhysicsShapeDesc3D _type=\"Box\" _halfExtents=\"0.5,0.5,0.5\"/></_listShape>"
                                                                    "</RigidBodyComponent></_listComponent></GameObject></Prefab>" );
    const string                    effectPrefab( "<Prefab formatVersion=\"0\" name=\"Effect\"><GameObject _schemaVersion=\"0\" _name=\"Effect\" _bActive=\"true\"><_listComponent>"
                                                                     "</_listComponent></GameObject></Prefab>" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "enemy.prefab.xml" ), enemyPrefab ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "effect.prefab.xml" ), effectPrefab ).has_value() );

    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ scope };
    Scene* const                pScene = sceneManager.createEmptyActiveScene( "scenes/gamemodekey.scene" );
    SW_REQUIRE_NOT_NULL( pScene );
    pScene->setSourcePath( "scenes/gamemodekey.scene" );
    GameObjectManager& manager = *pScene->getObjectManager();

    RigidBodyComponent* pFloor = manager.createGameObject( hashed_string( "Floor" ) )->addComponent<RigidBodyComponent>();
    SW_REQUIRE_NOT_NULL( pFloor );
    PhysicsShapeDesc3D floorShape;
    floorShape._halfExtents = float3{ 20.0f, 0.5f, 20.0f };
    pFloor->setShape( floorShape );
    pFloor->setBodyType( PhysicsBodyType::Static );
    pFloor->setLocalPosition( float3{ 0.0f, -1.5f, 0.0f } );
    GameModeEnemyTestComponent* pDirector = manager.createGameObject( hashed_string( "Director" ) )->addComponent<GameModeEnemyTestComponent>();
    SW_REQUIRE_NOT_NULL( pDirector );
    pDirector->_enemyPrefab  = test::ScopedScratchDomain::makeID( "enemy.prefab.xml" ).str();
    pDirector->_effectPrefab = test::ScopedScratchDomain::makeID( "effect.prefab.xml" ).str();
    if ( manager.hasBegunPlay() == false )
        manager.beginPlay(); // 판을 열며 첫 적을 세운다
    pDirector->addEnemy();
    pDirector->spawnEffect();
    pDirector->addEnemy();
    pDirector->removeEnemy( 0 ); // 첫 적을 지우고 맨 끝(3)이 그 칸을 메운다
    pDirector->addEnemy();
    for ( uint32 step = 0; step < 20; ++step )
    {
        manager.update( kStep ); // 키는 적이 떨어지는 중에 찍는다
    }
    constexpr size_t kEnemyCount = 3;
    SW_REQUIRE_EQUAL( pDirector->_listEnemy.size(), kEnemyCount );
    SW_REQUIRE_TRUE( pDirector->_listEnemyNumber.size() == kEnemyCount && pDirector->_listEnemyNumber[0] == 3 && pDirector->_listEnemyNumber[1] == 2 &&
                     pDirector->_listEnemyNumber[2] == 4 ); // 상태 차례가 세운 차례(2, 3, 4)와 다르다
    vector<GameObjectHandle> listCaptured = pDirector->_listEnemy;
    for ( const GameObjectHandle& handle : listCaptured )
    {
        SW_REQUIRE_NOT_NULL( manager.resolveGameObject( handle ) );
    }

    MemoryLocalStoreBackend store;
    GameModeKeyTestGame     instance{ store };
    ControlSceneRewindWorld world{ instance, manager, kStep };
    ControlSystem::getOrCreate( manager ).setTick( 0 );
    vector<uint8> key;
    SW_REQUIRE_TRUE( world.captureKey( key ) );
    SW_REQUIRE_EQUAL( pDirector->_listEnemy.size(), kEnemyCount );
    for ( size_t index = 0; index < kEnemyCount; ++index )
    {
        SW_EXPECT_TRUE( pDirector->_listEnemy[index] == listCaptured[index] ); // 찍기가 적을 걷고 다시 세우지 않는다
    }
    // 적마다(상태 칸 차례) 300 스텝의 자리. 복원 뒤에는 스폰 번호로 같은 적을 찾는다.
    const vector<uint32>   listCapturedNumber = pDirector->_listEnemyNumber;
    vector<vector<float3>> listRecorded( kEnemyCount );
    for ( uint32 step = 0; step < kStepCount; ++step )
    {
        world.stepTick();
        for ( size_t index = 0; index < kEnemyCount; ++index )
        {
            listRecorded[index].push_back( GameModeReplayKeyTestUtil::readBodyPosition( manager.resolveGameObject( listCaptured[index] ) ) );
        }
    }
    for ( uint32 index = 0; index < 5; ++index )
    {
        (void)manager.createGameObject( hashed_string( "Spacer" ) ); // 되돌린 씬의 id 가 찍은 씬과 다른 차례로 매겨진다
    }

    SW_REQUIRE_TRUE( world.restoreKey( 0, key ) );
    const GameObject* const                 pRestored         = manager.findGameObjectByName( hashed_string( "Director" ) );
    const GameModeEnemyTestComponent* const pRestoredDirector = pRestored != nullptr ? pRestored->getComponent<GameModeEnemyTestComponent>() : nullptr;
    SW_REQUIRE_NOT_NULL( pRestoredDirector );
    SW_REQUIRE_EQUAL( pRestoredDirector->_listEnemy.size(), kEnemyCount ); // 상태의 적 목록대로 복원 안에서 다시 섰다
    SW_REQUIRE_EQUAL( pRestoredDirector->_listEnemyNumber.size(), kEnemyCount );
    const vector<GameObjectHandle> listRestored = pRestoredDirector->_listEnemy;
    for ( size_t index = 0; index < kEnemyCount; ++index )
    {
        SW_REQUIRE_EQUAL( pRestoredDirector->_listEnemyNumber[index], listCapturedNumber[index] ); // 같은 칸이 같은 적이다
        SW_REQUIRE_NOT_NULL( manager.resolveGameObject( listRestored[index] ) );
        SW_EXPECT_TRUE( listRestored[index].objectID() != listCaptured[index].objectID() ); // 새 id 로 섰다. 짝은 (디렉터, 스폰 번호)가 맺는다
    }
    for ( uint32 step = 0; step < kStepCount; ++step )
    {
        world.stepTick();
        for ( size_t index = 0; index < kEnemyCount; ++index )
        {
            const float3 position = GameModeReplayKeyTestUtil::readBodyPosition( manager.resolveGameObject( listRestored[index] ) );
            SW_EXPECT_TRUE( GameModeReplayKeyTestUtil::isSame( position, listRecorded[index][step] ) );
        }
    }
    manager.endPlay();
}

/**
 * @brief [GameModeReplayKeyTest] 결함: 디렉터가 세운 몸의 컴포넌트 상태(코덱이 있는 칸)는 씬 섹션에 실리지 않아, 디렉터가 손으로 싣지 않으면 리플레이 키가 몸을 갓 스폰한 값으로 다시 세웠다.
 *        상태 코덱이 디렉터 오브젝트의 바이트에 세운 몸마다 (짝 열쇠, 몸 바이트)를 싣고 같은 열쇠로 다시 세운 몸에 입혀, 되돌린 몸 둘의 다음 60 틱 상태가 찍은 뒤와 같다.
 * @details 디렉터(`GameModeEnemyTestComponent`)는 몸 상태를 싣지 않는다 — 스폰 번호만 싣는다.
 */
SW_TEST_CASE( GameModeReplayKeyTest, SpawnedBodyStateFollowsTheKey )
{
    constexpr uint32                kStepCount = 60;
    constexpr float32               kStep      = 1.0f / 60.0f;
    const test::ScopedScratchDomain domain;
    const string                    bodyPrefab( "<Prefab formatVersion=\"0\" name=\"Body\"><GameObject _schemaVersion=\"0\" _name=\"Body\" _bActive=\"true\"><_listComponent>"
                                                                   "<RigidBodyComponent _localID=\"7001\" _mass=\"2\"><_listShape><PhysicsShapeDesc3D _type=\"Box\" _halfExtents=\"0.5,0.5,0.5\"/></_listShape>"
                                                                   "</RigidBodyComponent><GameModeBodyCounterTestComponent _localID=\"7002\"/></_listComponent></GameObject></Prefab>" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "body.prefab.xml" ), bodyPrefab ).has_value() );

    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ scope };
    Scene* const                pScene = sceneManager.createEmptyActiveScene( "scenes/gamemodebody.scene" );
    SW_REQUIRE_NOT_NULL( pScene );
    pScene->setSourcePath( "scenes/gamemodebody.scene" );
    GameObjectManager&          manager   = *pScene->getObjectManager();
    GameModeEnemyTestComponent* pDirector = manager.createGameObject( hashed_string( "Director" ) )->addComponent<GameModeEnemyTestComponent>();
    SW_REQUIRE_NOT_NULL( pDirector );
    pDirector->_enemyPrefab = test::ScopedScratchDomain::makeID( "body.prefab.xml" ).str();
    if ( manager.hasBegunPlay() == false )
        manager.beginPlay(); // 판을 열며 첫 몸을 세운다
    pDirector->addEnemy();
    for ( uint32 step = 0; step < 10; ++step )
    {
        manager.update( kStep ); // 몸 상태가 처음 값에서 멀어진 뒤에 찍는다
    }
    constexpr size_t kBodyCount = 2;
    SW_REQUIRE_EQUAL( pDirector->_listEnemy.size(), kBodyCount );
    const vector<GameObjectHandle> listCaptured = pDirector->_listEnemy;

    MemoryLocalStoreBackend store;
    GameModeKeyTestGame     instance{ store };
    ControlSceneRewindWorld world{ instance, manager, kStep };
    ControlSystem::getOrCreate( manager ).setTick( 0 );
    vector<uint8> key;
    SW_REQUIRE_TRUE( world.captureKey( key ) );
    vector<uint32> listAtKey;
    for ( const GameObjectHandle& handle : listCaptured )
    {
        listAtKey.push_back( GameModeReplayKeyTestUtil::readBodyCount( manager.resolveGameObject( handle ) ) );
        SW_REQUIRE_TRUE( listAtKey.back() != 0 && listAtKey.back() != ~uint32{ 0 } );
    }
    vector<vector<uint32>> listRecorded( kBodyCount );
    for ( uint32 step = 0; step < kStepCount; ++step )
    {
        world.stepTick();
        for ( size_t index = 0; index < kBodyCount; ++index )
        {
            listRecorded[index].push_back( GameModeReplayKeyTestUtil::readBodyCount( manager.resolveGameObject( listCaptured[index] ) ) );
        }
    }

    SW_REQUIRE_TRUE( world.restoreKey( 0, key ) );
    const GameObject* const                 pRestored         = manager.findGameObjectByName( hashed_string( "Director" ) );
    const GameModeEnemyTestComponent* const pRestoredDirector = pRestored != nullptr ? pRestored->getComponent<GameModeEnemyTestComponent>() : nullptr;
    SW_REQUIRE_NOT_NULL( pRestoredDirector );
    SW_REQUIRE_EQUAL( pRestoredDirector->_listEnemy.size(), kBodyCount );
    const vector<GameObjectHandle> listRestored = pRestoredDirector->_listEnemy;
    for ( size_t index = 0; index < kBodyCount; ++index )
    {
        SW_EXPECT_EQUAL( listAtKey[index], GameModeReplayKeyTestUtil::readBodyCount( manager.resolveGameObject( listRestored[index] ) ) ); // 다시 선 몸이 찍은 상태를 받았다
    }
    for ( uint32 step = 0; step < kStepCount; ++step )
    {
        world.stepTick();
        for ( size_t index = 0; index < kBodyCount; ++index )
        {
            SW_EXPECT_EQUAL( listRecorded[index][step], GameModeReplayKeyTestUtil::readBodyCount( manager.resolveGameObject( listRestored[index] ) ) );
        }
    }
    manager.endPlay();
}

/**
 * @brief [GameModeReplayKeyTest] 결함: 아레나는 유닛 몸과 적 AI 조종자의 상태를 유닛 기록에 손으로 실었고, 베이스가 싣는 길로 옮기려 해도 풀로 받은 몸과 둘째 종류의 열쇠를 본 테스트가 없었다.
 *        아레나 모양(몸 · 조종자를 풀에서 서로 다른 종류의 열쇠로 세우고 디렉터는 상태를 싣지 않는다)에서 되돌린 넷의 다음 60 틱이 찍은 뒤와 같다.
 * @details 풀 길(`spawnPrefab` 의 `PrefabPoolPolicy`)은 꺼낸 뒤 열쇠를 적고, 상태는 다음 시작 단계 앞에서 입혀진다. 복원은 풀을 비우므로 다시 선 것은 새 인스턴스다.
 */
SW_TEST_CASE( GameModeReplayKeyTest, PooledBodyAndControllerStateFollowTheKey )
{
    constexpr uint32                kStepCount = 60;
    constexpr float32               kStep      = 1.0f / 60.0f;
    const test::ScopedScratchDomain domain;
    const string                    bodyPrefab( "<Prefab formatVersion=\"0\" name=\"Body\"><GameObject _schemaVersion=\"0\" _name=\"Body\" _bActive=\"true\"><_listComponent>"
                                                                   "<GameModeBodyCounterTestComponent _localID=\"7002\"/></_listComponent></GameObject></Prefab>" );
    const string                    controllerPrefab( "<Prefab formatVersion=\"0\" name=\"Controller\"><GameObject _schemaVersion=\"0\" _name=\"Controller\" _bActive=\"true\"><_listComponent>"
                                                                         "<GameModeBodyCounterTestComponent _localID=\"7003\"/></_listComponent></GameObject></Prefab>" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "body.prefab.xml" ), bodyPrefab ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "controller.prefab.xml" ), controllerPrefab ).has_value() );

    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ scope };
    Scene* const                pScene = sceneManager.createEmptyActiveScene( "scenes/gamemodepool.scene" );
    SW_REQUIRE_NOT_NULL( pScene );
    pScene->setSourcePath( "scenes/gamemodepool.scene" );
    GameObjectManager&          manager   = *pScene->getObjectManager();
    GameModeEnemyTestComponent* pDirector = manager.createGameObject( hashed_string( "Director" ) )->addComponent<GameModeEnemyTestComponent>();
    SW_REQUIRE_NOT_NULL( pDirector );
    pDirector->_enemyPrefab        = test::ScopedScratchDomain::makeID( "body.prefab.xml" ).str();
    pDirector->_controllerPrefab   = test::ScopedScratchDomain::makeID( "controller.prefab.xml" ).str();
    pDirector->_pool._maxIdleCount = 4;
    if ( manager.hasBegunPlay() == false )
        manager.beginPlay(); // 판을 열며 첫 유닛을 세운다
    pDirector->addEnemy();
    for ( uint32 step = 0; step < 10; ++step )
    {
        manager.update( kStep ); // 상태가 처음 값에서 멀어진 뒤에 찍는다
    }
    constexpr size_t kUnitCount = 2;
    SW_REQUIRE_EQUAL( pDirector->_listEnemy.size(), kUnitCount );
    SW_REQUIRE_EQUAL( pDirector->_listController.size(), kUnitCount );
    vector<GameObjectHandle> listCaptured = pDirector->_listEnemy; // 몸 둘 뒤에 조종자 둘
    listCaptured.insert( listCaptured.end(), pDirector->_listController.begin(), pDirector->_listController.end() );

    MemoryLocalStoreBackend store;
    GameModeKeyTestGame     instance{ store };
    ControlSceneRewindWorld world{ instance, manager, kStep };
    ControlSystem::getOrCreate( manager ).setTick( 0 );
    vector<uint8> key;
    SW_REQUIRE_TRUE( world.captureKey( key ) );
    vector<uint32> listAtKey;
    for ( const GameObjectHandle& handle : listCaptured )
    {
        listAtKey.push_back( GameModeReplayKeyTestUtil::readBodyCount( manager.resolveGameObject( handle ) ) );
        SW_REQUIRE_TRUE( listAtKey.back() != 0 && listAtKey.back() != ~uint32{ 0 } );
    }
    vector<vector<uint32>> listRecorded( listCaptured.size() );
    for ( uint32 step = 0; step < kStepCount; ++step )
    {
        world.stepTick();
        for ( size_t index = 0; index < listCaptured.size(); ++index )
        {
            listRecorded[index].push_back( GameModeReplayKeyTestUtil::readBodyCount( manager.resolveGameObject( listCaptured[index] ) ) );
        }
    }

    SW_REQUIRE_TRUE( world.restoreKey( 0, key ) );
    const GameObject* const                 pRestored         = manager.findGameObjectByName( hashed_string( "Director" ) );
    const GameModeEnemyTestComponent* const pRestoredDirector = pRestored != nullptr ? pRestored->getComponent<GameModeEnemyTestComponent>() : nullptr;
    SW_REQUIRE_NOT_NULL( pRestoredDirector );
    SW_REQUIRE_EQUAL( pRestoredDirector->_listEnemy.size(), kUnitCount );
    SW_REQUIRE_EQUAL( pRestoredDirector->_listController.size(), kUnitCount );
    vector<GameObjectHandle> listRestored = pRestoredDirector->_listEnemy;
    listRestored.insert( listRestored.end(), pRestoredDirector->_listController.begin(), pRestoredDirector->_listController.end() );
    for ( size_t index = 0; index < listRestored.size(); ++index )
    {
        SW_EXPECT_EQUAL( listAtKey[index], GameModeReplayKeyTestUtil::readBodyCount( manager.resolveGameObject( listRestored[index] ) ) ); // 몸 · 조종자가 찍은 상태를 받았다
    }
    for ( uint32 step = 0; step < kStepCount; ++step )
    {
        world.stepTick();
        for ( size_t index = 0; index < listRestored.size(); ++index )
        {
            SW_EXPECT_EQUAL( listRecorded[index][step], GameModeReplayKeyTestUtil::readBodyCount( manager.resolveGameObject( listRestored[index] ) ) );
        }
    }
    manager.endPlay();
}

/**
 * @brief [GameModeReplayKeyTest] 결함: 몸 상태를 `spawnPrefab` 안에서 입혀, 디렉터가 그 뒤에 몸을 꾸미면(사격장 `finishLaunch` 의 warp · 프리셋, 아레나의 바라보는 쪽) 입힌 코덱 칸을 덮었다.
 *        상태를 다음 시작 단계 앞(`GameObjectManager::dispatchPendingBeginPlay`)에서 입혀, 세운 뒤 수를 꾸미기 값으로 덮는 디렉터에서도 되돌린 몸 둘이 찍은 수를 받고 다음 60 틱이 같다.
 */
SW_TEST_CASE( GameModeReplayKeyTest, DecoratedBodyKeepsTheKeyState )
{
    constexpr uint32                kStepCount = 60;
    constexpr float32               kStep      = 1.0f / 60.0f;
    const test::ScopedScratchDomain domain;
    const string                    bodyPrefab( "<Prefab formatVersion=\"0\" name=\"Body\"><GameObject _schemaVersion=\"0\" _name=\"Body\" _bActive=\"true\"><_listComponent>"
                                                                   "<GameModeBodyCounterTestComponent _localID=\"7002\"/></_listComponent></GameObject></Prefab>" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "body.prefab.xml" ), bodyPrefab ).has_value() );

    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ scope };
    Scene* const                pScene = sceneManager.createEmptyActiveScene( "scenes/gamemodedecorate.scene" );
    SW_REQUIRE_NOT_NULL( pScene );
    pScene->setSourcePath( "scenes/gamemodedecorate.scene" );
    GameObjectManager&          manager   = *pScene->getObjectManager();
    GameModeEnemyTestComponent* pDirector = manager.createGameObject( hashed_string( "Director" ) )->addComponent<GameModeEnemyTestComponent>();
    SW_REQUIRE_NOT_NULL( pDirector );
    pDirector->_enemyPrefab   = test::ScopedScratchDomain::makeID( "body.prefab.xml" ).str();
    pDirector->_bDecorateBody = SW_TRUE;
    if ( manager.hasBegunPlay() == false )
        manager.beginPlay();
    pDirector->addEnemy();
    for ( uint32 step = 0; step < 10; ++step )
    {
        manager.update( kStep ); // 수가 꾸미기 값에서 멀어진 뒤에 찍는다
    }
    constexpr size_t kBodyCount = 2;
    SW_REQUIRE_EQUAL( pDirector->_listEnemy.size(), kBodyCount );
    const vector<GameObjectHandle> listCaptured = pDirector->_listEnemy;

    MemoryLocalStoreBackend store;
    GameModeKeyTestGame     instance{ store };
    ControlSceneRewindWorld world{ instance, manager, kStep };
    ControlSystem::getOrCreate( manager ).setTick( 0 );
    vector<uint8> key;
    SW_REQUIRE_TRUE( world.captureKey( key ) );
    vector<uint32> listAtKey;
    for ( const GameObjectHandle& handle : listCaptured )
    {
        listAtKey.push_back( GameModeReplayKeyTestUtil::readBodyCount( manager.resolveGameObject( handle ) ) );
        SW_REQUIRE_TRUE( listAtKey.back() != GameModeBodyCounterTestComponent::kPresetCount && listAtKey.back() != ~uint32{ 0 } );
    }
    vector<vector<uint32>> listRecorded( kBodyCount );
    for ( uint32 step = 0; step < kStepCount; ++step )
    {
        world.stepTick();
        for ( size_t index = 0; index < kBodyCount; ++index )
        {
            listRecorded[index].push_back( GameModeReplayKeyTestUtil::readBodyCount( manager.resolveGameObject( listCaptured[index] ) ) );
        }
    }

    SW_REQUIRE_TRUE( world.restoreKey( 0, key ) );
    const GameObject* const                 pRestored         = manager.findGameObjectByName( hashed_string( "Director" ) );
    const GameModeEnemyTestComponent* const pRestoredDirector = pRestored != nullptr ? pRestored->getComponent<GameModeEnemyTestComponent>() : nullptr;
    SW_REQUIRE_NOT_NULL( pRestoredDirector );
    SW_REQUIRE_TRUE( pRestoredDirector->_bDecorateBody == SW_TRUE ); // 복원한 디렉터도 다시 세우며 꾸몄다
    SW_REQUIRE_EQUAL( pRestoredDirector->_listEnemy.size(), kBodyCount );
    const vector<GameObjectHandle> listRestored = pRestoredDirector->_listEnemy;
    for ( size_t index = 0; index < kBodyCount; ++index )
    {
        SW_EXPECT_EQUAL( listAtKey[index], GameModeReplayKeyTestUtil::readBodyCount( manager.resolveGameObject( listRestored[index] ) ) ); // 꾸미기 뒤에 입혔다
    }
    for ( uint32 step = 0; step < kStepCount; ++step )
    {
        world.stepTick();
        for ( size_t index = 0; index < kBodyCount; ++index )
        {
            SW_EXPECT_EQUAL( listRecorded[index][step], GameModeReplayKeyTestUtil::readBodyCount( manager.resolveGameObject( listRestored[index] ) ) );
        }
    }
    manager.endPlay();
}

/**
 * @brief [GameModeReplayKeyTest] 결함: 키 복원은 파생 가운데 물리 바디가 있는 것만 찍은 id → 이번 id 표에 올려, 바디 없는 파생(아레나 유닛 몸 · 적 AI 조종자)의
 *        씬 서브시스템 상태(내비 군중 에이전트의 속도 · 경로)가 짝을 못 찾아 버려졌다. 웨이브 중간에 찍은 아레나 리플레이가 몇 틱 뒤 감독 상태 해시에서 갈렸다.
 *        짝 열쇠를 몸 상태와 같은 (주인, 세운 컴포넌트 차례, 차례 열쇠)로 바꿔, 바디 없는 몸 · 조종자는 같은 열쇠로 다시 선 오브젝트로 짝지어지고 다시 세우지 않은 효과는 짝이 없다.
 */
SW_TEST_CASE( GameModeReplayKeyTest, DerivedWithoutBodyMapsToRespawnedObject )
{
    const test::ScopedScratchDomain domain;
    const string                    bodyPrefab( "<Prefab formatVersion=\"0\" name=\"Body\"><GameObject _schemaVersion=\"0\" _name=\"Body\" _bActive=\"true\"><_listComponent>"
                                                                   "<GameModeBodyCounterTestComponent _localID=\"7002\"/></_listComponent></GameObject></Prefab>" );
    const string                    controllerPrefab( "<Prefab formatVersion=\"0\" name=\"Controller\"><GameObject _schemaVersion=\"0\" _name=\"Controller\" _bActive=\"true\"><_listComponent>"
                                                                         "</_listComponent></GameObject></Prefab>" );
    const string                    effectPrefab( "<Prefab formatVersion=\"0\" name=\"Effect\"><GameObject _schemaVersion=\"0\" _name=\"Effect\" _bActive=\"true\"><_listComponent>"
                                                                     "</_listComponent></GameObject></Prefab>" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "body.prefab.xml" ), bodyPrefab ).has_value() );
    // 빈 조종자는 다른 케이스의 `controller.prefab.xml`(상태 컴포넌트가 있다)과 이름을 나누지 않는다 — 프리팹 캐시가 id 로 쥐어 섞인 차례에서 앞 케이스의 판을 준다.
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "emptycontroller.prefab.xml" ), controllerPrefab ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "effect.prefab.xml" ), effectPrefab ).has_value() );

    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ scope };
    Scene* const                pScene = sceneManager.createEmptyActiveScene( "scenes/gamemodemap.scene" );
    SW_REQUIRE_NOT_NULL( pScene );
    pScene->setSourcePath( "scenes/gamemodemap.scene" );
    GameObjectManager&          manager   = *pScene->getObjectManager();
    GameModeEnemyTestComponent* pDirector = manager.createGameObject( hashed_string( "Director" ) )->addComponent<GameModeEnemyTestComponent>();
    SW_REQUIRE_NOT_NULL( pDirector );
    pDirector->_enemyPrefab        = test::ScopedScratchDomain::makeID( "body.prefab.xml" ).str();
    pDirector->_controllerPrefab   = test::ScopedScratchDomain::makeID( "emptycontroller.prefab.xml" ).str();
    pDirector->_effectPrefab       = test::ScopedScratchDomain::makeID( "effect.prefab.xml" ).str();
    pDirector->_pool._maxIdleCount = 4;
    if ( manager.hasBegunPlay() == false )
        manager.beginPlay();  // 판을 열며 첫 유닛을 세운다
    pDirector->spawnEffect(); // 복원이 다시 세우지 않는 파생
    pDirector->addEnemy();
    manager.update( 1.0f / 60.0f );
    constexpr size_t kUnitCount = 2;
    SW_REQUIRE_EQUAL( pDirector->_listEnemy.size(), kUnitCount );
    SW_REQUIRE_EQUAL( pDirector->_listController.size(), kUnitCount );
    vector<GameObjectHandle> listCaptured = pDirector->_listEnemy; // 몸 둘 뒤에 조종자 둘
    listCaptured.insert( listCaptured.end(), pDirector->_listController.begin(), pDirector->_listController.end() );
    const GameObject* const pEffect = manager.findGameObjectByName( hashed_string( "Effect" ) );
    SW_REQUIRE_NOT_NULL( pEffect );
    const uint64 effectID = pEffect->getObjectID();

    MemoryLocalStoreBackend store;
    GameModeKeyTestGame     instance{ store };
    vector<uint8>           snapshot;
    SW_REQUIRE_TRUE( instance.captureSnapshot( SerializePurpose::Snapshot, snapshot ) );
    for ( uint32 index = 0; index < 5; ++index )
    {
        (void)manager.createGameObject( hashed_string( "Spacer" ) ); // 되돌린 씬의 id 가 찍은 씬과 다른 차례로 매겨진다
    }
    unordered_map<uint64, uint64> mapObjectID;
    SW_REQUIRE_TRUE( instance.restoreSnapshot( SerializePurpose::Snapshot, snapshot, &mapObjectID ) );

    const GameObject* const                 pRestored         = manager.findGameObjectByName( hashed_string( "Director" ) );
    const GameModeEnemyTestComponent* const pRestoredDirector = pRestored != nullptr ? pRestored->getComponent<GameModeEnemyTestComponent>() : nullptr;
    SW_REQUIRE_NOT_NULL( pRestoredDirector );
    SW_REQUIRE_EQUAL( pRestoredDirector->_listEnemy.size(), kUnitCount );
    SW_REQUIRE_EQUAL( pRestoredDirector->_listController.size(), kUnitCount );
    vector<GameObjectHandle> listRestored = pRestoredDirector->_listEnemy;
    listRestored.insert( listRestored.end(), pRestoredDirector->_listController.begin(), pRestoredDirector->_listController.end() );
    for ( size_t index = 0; index < listCaptured.size(); ++index )
    {
        const auto found = mapObjectID.find( listCaptured[index].objectID() );
        SW_REQUIRE_TRUE( found != mapObjectID.end() ); // 바디 없는 몸 · 조종자도 짝이 있다
        SW_EXPECT_EQUAL( found->second, listRestored[index].objectID() );
    }
    SW_EXPECT_TRUE( mapObjectID.find( effectID ) == mapObjectID.end() ); // 다시 서지 않은 효과는 짝이 없다
    manager.endPlay();
}

/**
 * @brief [GameModeReplayKeyTest] 결함: 몸 상태를 싣고 입히는 길이 `GameModeComponent` 안에만 있어, 디렉터가 아닌 주인(외형 부품 · 절단 조각 · 플레이어 몸)이 세운 파생은
 *        키 복원이 갓 스폰한 값으로 다시 세웠다. 길을 상태 코덱(`ComponentStateCodec::captureObject`)과 매니저로 올려, 코덱도 몸 상태도 싣지 않는 주인
 *        (`DerivedOwnerTestComponent`)이 시작에서 세우고 꾸민 몸이 찍은 수를 받고 다음 60 틱이 같다.
 */
SW_TEST_CASE( GameModeReplayKeyTest, NonDirectorOwnerBodyFollowsTheKey )
{
    constexpr uint32                kStepCount = 60;
    constexpr float32               kStep      = 1.0f / 60.0f;
    const test::ScopedScratchDomain domain;
    const string                    bodyPrefab( "<Prefab formatVersion=\"0\" name=\"Body\"><GameObject _schemaVersion=\"0\" _name=\"Body\" _bActive=\"true\"><_listComponent>"
                                                                   "<GameModeBodyCounterTestComponent _localID=\"7002\"/></_listComponent></GameObject></Prefab>" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "body.prefab.xml" ), bodyPrefab ).has_value() );

    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ scope };
    Scene* const                pScene = sceneManager.createEmptyActiveScene( "scenes/derivedowner.scene" );
    SW_REQUIRE_NOT_NULL( pScene );
    pScene->setSourcePath( "scenes/derivedowner.scene" );
    GameObjectManager&         manager = *pScene->getObjectManager();
    DerivedOwnerTestComponent* pOwner  = manager.createGameObject( hashed_string( "Owner" ) )->addComponent<DerivedOwnerTestComponent>();
    SW_REQUIRE_NOT_NULL( pOwner );
    pOwner->_bodyPrefab = test::ScopedScratchDomain::makeID( "body.prefab.xml" ).str();
    if ( manager.hasBegunPlay() == false )
        manager.beginPlay(); // 주인이 시작하며 몸을 세운다
    for ( uint32 step = 0; step < 10; ++step )
    {
        manager.update( kStep );
    }
    const GameObjectHandle captured = pOwner->_body;
    SW_REQUIRE_NOT_NULL( manager.resolveGameObject( captured ) );

    MemoryLocalStoreBackend store;
    GameModeKeyTestGame     instance{ store };
    ControlSceneRewindWorld world{ instance, manager, kStep };
    ControlSystem::getOrCreate( manager ).setTick( 0 );
    vector<uint8> key;
    SW_REQUIRE_TRUE( world.captureKey( key ) );
    const uint32 atKey = GameModeReplayKeyTestUtil::readBodyCount( manager.resolveGameObject( captured ) );
    SW_REQUIRE_TRUE( atKey != GameModeBodyCounterTestComponent::kPresetCount && atKey != ~uint32{ 0 } );
    vector<uint32> listRecorded;
    for ( uint32 step = 0; step < kStepCount; ++step )
    {
        world.stepTick();
        listRecorded.push_back( GameModeReplayKeyTestUtil::readBodyCount( manager.resolveGameObject( captured ) ) );
    }

    SW_REQUIRE_TRUE( world.restoreKey( 0, key ) );
    const GameObject* const                pRestored      = manager.findGameObjectByName( hashed_string( "Owner" ) );
    const DerivedOwnerTestComponent* const pRestoredOwner = pRestored != nullptr ? pRestored->getComponent<DerivedOwnerTestComponent>() : nullptr;
    SW_REQUIRE_NOT_NULL( pRestoredOwner );
    const GameObjectHandle restored = pRestoredOwner->_body;
    SW_REQUIRE_NOT_NULL( manager.resolveGameObject( restored ) ); // 복원 안에서 주인이 다시 시작하며 몸을 세웠다
    SW_EXPECT_EQUAL( atKey, GameModeReplayKeyTestUtil::readBodyCount( manager.resolveGameObject( restored ) ) );
    for ( uint32 step = 0; step < kStepCount; ++step )
    {
        world.stepTick();
        SW_EXPECT_EQUAL( listRecorded[step], GameModeReplayKeyTestUtil::readBodyCount( manager.resolveGameObject( restored ) ) );
    }
    manager.endPlay();
}
