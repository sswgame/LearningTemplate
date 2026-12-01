// GameModeReplayKeyTest — 디렉터가 `spawnPrefab` 으로 세운 바디 있는 적이 든 리플레이 키를 되돌린 뒤의 물리가 찍은 뒤와 같다(nogpu).
#include "pch.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처가 엔진 서비스(`AssetPaths`)를 직접 쓴다

#include "Core/File/FileUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Content/Tests/ScopedScratchDomain.h"
#include "Engine/Object/Component/ComponentStateCodec.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Physics/Component/RigidBodyComponent.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSubsystem.h"

#include "GameFramework/Runtime/Character/Control/ControlSystem.h"
#include "GameFramework/Runtime/Character/Control/Controller/ControlSceneRewindWorld.h"
#include "GameFramework/Runtime/Character/Control/Tests/GameModeEnemyTestComponent.h"
#include "GameFramework/Runtime/Foundation/Flow/GameInstance.h"
#include "GameFramework/Runtime/Foundation/Save/Local/MemoryLocalStore.h"
#include "GameFramework/Runtime/Foundation/Save/LocalStoreSubsystem.h"
#include "GameFramework/Runtime/Foundation/Subsystem/GameSubsystems.h"

using namespace sw;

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
    };

    /** @brief 디렉터 상태를 리플레이 키에 싣는 게임 인스턴스입니다(플레이그라운드와 같은 등록 한 줄). 기동하지 않고 키 찍기 · 되돌리기만 쓴다. */
    class GameModeKeyTestGame final : public GameInstance
    {
    public:
        explicit GameModeKeyTestGame( MemoryLocalStoreBackend& database )
            : GameInstance( make_unique<LocalStoreSubsystem>( make_unique<MemoryLocalStore>( &database, LocalSealContext{} ) ) )
        {
            getStateSnapshot().registerStatefulComponent<GameModeComponent>();
        }
    };
} // namespace

/**
 * @brief [GameModeReplayKeyTest] 결함: 디렉터가 `spawnPrefab` 으로 세운 적은 찍을 때 걷고 다음 틱에 다시 세워, 바디가 있는 적이 리플레이 키에 들면
 *        물리 상태가 그 바디를 짝짓지 못했다(`PhysicsScene.SimulationStateUserDataUnmapped`).
 *        세우는 공용 길이 (디렉터, 차례)를 적어, 되돌리면 적이 복원 안에서 새 id 로 서고 300 스텝의 적 자리가 찍은 뒤의 300 스텝과 비트까지 같다.
 * @details 두 적 사이에 바디 없는 효과를 세운다. 복원은 효과를 다시 세우지 않으므로 효과가 차례에 들면 둘째 적의 짝이 어긋난다.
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
    pDirector->spawnEffect();
    pDirector->addEnemy();
    for ( uint32 step = 0; step < 20; ++step )
    {
        manager.update( kStep ); // 키는 적이 떨어지는 중에 찍는다
    }
    SW_REQUIRE_EQUAL( pDirector->_listEnemy.size(), size_t{ 2 } );
    const GameObjectHandle capturedFirst  = pDirector->_listEnemy[0];
    const GameObjectHandle capturedSecond = pDirector->_listEnemy[1];
    SW_REQUIRE_NOT_NULL( manager.resolveGameObject( capturedFirst ) );
    SW_REQUIRE_NOT_NULL( manager.resolveGameObject( capturedSecond ) );

    MemoryLocalStoreBackend store;
    GameModeKeyTestGame     instance{ store };
    ControlSceneRewindWorld world{ instance, manager, kStep };
    ControlSystem::getOrCreate( manager ).setTick( 0 );
    vector<uint8> key;
    SW_REQUIRE_TRUE( world.captureKey( key ) );
    SW_EXPECT_TRUE( pDirector->_listEnemy.size() == 2 && pDirector->_listEnemy[1] == capturedSecond ); // 찍기가 적을 걷고 다시 세우지 않는다
    vector<float3> listRecordedFirst;
    vector<float3> listRecordedSecond;
    for ( uint32 step = 0; step < kStepCount; ++step )
    {
        world.stepTick();
        listRecordedFirst.push_back( GameModeReplayKeyTestUtil::readBodyPosition( manager.resolveGameObject( capturedFirst ) ) );
        listRecordedSecond.push_back( GameModeReplayKeyTestUtil::readBodyPosition( manager.resolveGameObject( capturedSecond ) ) );
    }
    for ( uint32 index = 0; index < 5; ++index )
    {
        (void)manager.createGameObject( hashed_string( "Spacer" ) ); // 되돌린 씬의 id 가 찍은 씬과 다른 차례로 매겨진다
    }

    SW_REQUIRE_TRUE( world.restoreKey( 0, key ) );
    const GameObject* const                 pRestored         = manager.findGameObjectByName( hashed_string( "Director" ) );
    const GameModeEnemyTestComponent* const pRestoredDirector = pRestored != nullptr ? pRestored->getComponent<GameModeEnemyTestComponent>() : nullptr;
    SW_REQUIRE_NOT_NULL( pRestoredDirector );
    SW_REQUIRE_EQUAL( pRestoredDirector->_listEnemy.size(), size_t{ 2 } ); // 상태의 적 수만큼 복원 안에서 다시 섰다
    const GameObjectHandle restoredFirst  = pRestoredDirector->_listEnemy[0];
    const GameObjectHandle restoredSecond = pRestoredDirector->_listEnemy[1];
    SW_REQUIRE_NOT_NULL( manager.resolveGameObject( restoredFirst ) );
    SW_REQUIRE_NOT_NULL( manager.resolveGameObject( restoredSecond ) );
    SW_EXPECT_TRUE( restoredSecond.objectID() != capturedSecond.objectID() ); // 새 id 로 섰다. 짝은 (디렉터, 차례)가 맺는다
    for ( uint32 step = 0; step < kStepCount; ++step )
    {
        world.stepTick();
        SW_EXPECT_TRUE( GameModeReplayKeyTestUtil::isSame( GameModeReplayKeyTestUtil::readBodyPosition( manager.resolveGameObject( restoredFirst ) ), listRecordedFirst[step] ) );
        SW_EXPECT_TRUE( GameModeReplayKeyTestUtil::isSame( GameModeReplayKeyTestUtil::readBodyPosition( manager.resolveGameObject( restoredSecond ) ), listRecordedSecond[step] ) );
    }
    manager.endPlay();
}
