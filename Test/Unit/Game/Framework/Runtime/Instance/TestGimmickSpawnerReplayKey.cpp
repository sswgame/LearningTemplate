// GimmickSpawnerReplayKeyTest — Spawner 가 세운 오브젝트의 표지(`GimmickSpawnedComponent`)가 리플레이 키(`ControlSceneRewindTarget::captureKey` · `restoreKey`)를 지나 제 기믹 · 노드로 다시 이어진다(nogpu).
// 키는 게임 인스턴스의 씬 스냅숏을 지난다 — 인스턴스를 픽스처로 드는 테스트라 인스턴스 층의 폴더에 둔다(Gameplay 층은 `GameInstance.h` 를 보지 못한다).
#include "pch.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처가 엔진 서비스(`AssetPaths`)를 직접 쓴다

#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Save/Local/MemoryLocalStoreBackend.h"
#include "Game/Framework/Runtime/Base/Save/LocalStoreSubsystem.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Controller/ControlSceneRewindTarget.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/GimmickTriggerComponent.h"
#include "Game/Framework/Runtime/Instance/GameInstance.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Game/Framework/Runtime/Base/Save/Local/ImmediateLocalStore.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Gimmick/GimmickComponentTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Gimmick/GimmickTestUtil.h"
#include "Unit/Game/Framework/Runtime/Instance/GameInstanceTestAccess.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestGimmickSpawnerReplayKey )

using namespace sw;

namespace
{
    struct GimmickSpawnerReplayKeyTestUtil
    {
        static constexpr const utf8* kOwnerName = "Dispenser";
        static constexpr const utf8* kSpawnNode = "spawn";
        /** @brief 씬 컴포넌트 하나만 든 프리팹 글입니다(Spawner 가 세우는 상자 자리). */
        static constexpr const utf8* kCratePrefab = R"(<Prefab formatVersion="0" name="Crate"><GameObject _schemaVersion="0" _name="Crate" _bActive="true"><_listComponent>)"
                                                    R"(<SceneComponent _localID="7001"/></_listComponent></GameObject></Prefab>)";

        /** @brief 기믹 오브젝트 @p spawner 의 노드 `spawn` 이 세워 지금 살아 있는 오브젝트들입니다(기믹이 세는 것과 같은 표지 목록 — `GimmickComponent::countLiveSpawns`). */
        static vector<GameObjectHandle> collectSpawned( const GameObjectManager& manager, GameObjectHandle spawner )
        {
            vector<GameObjectHandle> listSpawned;
            for ( const GimmickSpawnedComponent* pSpawned : manager.getComponentRegistry().getAll<GimmickSpawnedComponent>() )
            {
                if ( pSpawned->isPendingDestroy() == false && pSpawned->isSpawnedBy( spawner, hashed_string( kSpawnNode ) ) )
                    listSpawned.push_back( pSpawned->getOwner().getHandle() );
            }
            return listSpawned;
        }

        /** @brief 신호를 켰다 끄고, 켠 스텝에 Spawner 가 냈으면 true 입니다. 틱 밖이라 낸 스폰은 그 자리에서 선다. */
        static bool press( GimmickComponent& gimmick, GimmickTriggerComponent& trigger )
        {
            const sw::optional<int32> spawner = GimmickComponentTestAccess::findNode( gimmick, hashed_string( kSpawnNode ) );
            if ( spawner.has_value() == false )
                return false;
            trigger.setSignal( 1.0f );
            gimmick.stepOnce();
            const bool bSpawned = test::GimmickTestUtil::isOutputOn( gimmick.getCircuit(), *spawner, hashed_string( "OnSpawn" ) );
            trigger.setSignal( 0.0f );
            gimmick.stepOnce();
            return bSpawned;
        }
    };
    using Util = GimmickSpawnerReplayKeyTestUtil;

    /** @brief 세이브 슬롯이 메모리 저장소인 게임 인스턴스입니다. 기동하지 않고 리플레이 키 찍기 · 되돌리기만 쓴다(활성 씬은 테스트의 지역 씬 매니저). */
    class SpawnerKeyTestGame final : public GameInstance
    {
    public:
        explicit SpawnerKeyTestGame( MemoryLocalStoreBackend& database )
            : GameInstance( make_unique<LocalStoreSubsystem>( make_unique<test::ImmediateLocalStore>( &database, LocalSealContext{} ) ) )
        {
        }
    };
} // namespace

/**
 * @brief [GimmickSpawnerReplayKeyTest] Spawner 가 프리팹으로 세운 오브젝트의 표지는 리플레이 키를 되돌린 뒤에도 되살아난 기믹 · 노드를 가리켜, 살아 있는 수 상한(maxAlive)이 키 앞과 같게 선다
 * @details 앞선 테스트(`GimmickTest.SpawnerCountsLiveSpawnsByTheirMark`)는 오브젝트 상태 하나를 뜨고 읽는 데까지였다. 여기는 키 전체 길이다: 게임 인스턴스의 씬 스냅숏이 씬을 비우고
 *          오브젝트를 모두 다시 세우며(`ObjectStateBatch` 가 핸들을 잇는다), 키 뒤에 세운 것은 사라진다.
 *          차례: 하나를 세워 상한이 찬다 → 키 → 그것을 지우고 하나 더 세운다(버릴 시간선) → 키로 되돌린다 → 키 때의 하나만 살아 있고 상한이 차 있다 → 그것을 지우면 다시 낸다.
 *          변이: 표지의 핸들이 되돌린 기믹으로 이어지지 않으면 되돌린 뒤의 누름이 낸다(수 0 으로 센다). 표지가 키에 실리지 않으면 되살아난 표지 수가 0 이다.
 */
SW_TEST_CASE( GimmickSpawnerReplayKeyTest, LiveCountCapSurvivesAReplayKey )
{
    constexpr float32               kStep = 1.0f / 60.0f;
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "crate.prefab.xml" ), Util::kCratePrefab ).has_value() );
    const string crateID = test::ScopedScratchDomain::makeID( "crate.prefab.xml" ).str();

    SubsystemCollection scope;
    SceneSubsystem&     sceneManager = scope.emplaceSubsystem<SceneSubsystem>();
    SW_REQUIRE_TRUE( sceneManager.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const game::ScopedGameScope scoped{ scope };
    Scene* const                pScene = sceneManager.createEmptyActiveScene( "scenes/gimmickspawnerkey.scene" );
    SW_REQUIRE_NOT_NULL( pScene );
    pScene->setSourcePath( "scenes/gimmickspawnerkey.scene" );
    GameObjectManager& manager = *pScene->getObjectManager();

    GameObject* const        pOwner   = manager.createGameObject( hashed_string( Util::kOwnerName ) );
    SceneComponent* const    pPlace   = pOwner->addComponent<SceneComponent>(); // Spawner 는 대상(주인)의 자리에 세운다
    GimmickTriggerComponent* pTrigger = pOwner->addComponent<GimmickTriggerComponent>();
    GimmickComponent*        pGimmick = pOwner->addComponent<GimmickComponent>();
    SW_REQUIRE_TRUE( pPlace != nullptr && pTrigger != nullptr && pGimmick != nullptr );
    StringBuilder<constant::buffer::kMax256> spawnParams;
    spawnParams.appendFormat( "prefab=%#; maxCount=9; maxAlive=1", crateID.c_str() );
    pGimmick->addNode( hashed_string( "signal" ), hashed_string( "Signal" ), "" );
    pGimmick->addNode( hashed_string( Util::kSpawnNode ), hashed_string( "Spawner" ), spawnParams.view() );
    pGimmick->addWire( "signal.Active", "spawn.Spawn" );
    SW_REQUIRE_TRUE( GimmickComponentTestAccess::rebuild( *pGimmick ) );
    if ( manager.hasBegunPlay() == false )
        manager.beginPlay();
    manager.update( GameSeconds{ kStep } );

    SW_REQUIRE_TRUE( Util::press( *pGimmick, *pTrigger ) ); // 하나를 세운다
    SW_EXPECT_FALSE( Util::press( *pGimmick, *pTrigger ) ); // 상한(1)이 찼다
    const vector<GameObjectHandle> listBeforeKey = Util::collectSpawned( manager, pOwner->getHandle() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listBeforeKey.size() );

    MemoryLocalStoreBackend  store;
    SpawnerKeyTestGame       instance{ store };
    ControlSceneRewindTarget world{ GameInstanceTestAccess::getStateHost( instance ), manager, kStep };
    ControlSystem::getOrCreate( manager ).setTick( 0 );
    vector<uint8> key;
    SW_REQUIRE_TRUE( world.captureKey( key ) );

    // 버릴 시간선: 세운 것을 지우면 자리가 나 하나를 더 세운다.
    manager.destroyGameObject( manager.resolveGameObject( listBeforeKey[0] ) );
    SW_EXPECT_TRUE( Util::press( *pGimmick, *pTrigger ) );
    world.stepTick();

    SW_REQUIRE_TRUE( world.restoreKey( 0, key ) );
    world.stepTick(); // 되살아난 컴포넌트가 플레이를 시작한다(신호는 꺼져 있어 내지 않는다)
    GameObject* const              pRestoredOwner   = manager.findGameObjectByName( hashed_string( Util::kOwnerName ) );
    GimmickComponent* const        pRestoredGimmick = pRestoredOwner != nullptr ? pRestoredOwner->getComponent<GimmickComponent>() : nullptr;
    GimmickTriggerComponent* const pRestoredTrigger = pRestoredOwner != nullptr ? pRestoredOwner->getComponent<GimmickTriggerComponent>() : nullptr;
    SW_REQUIRE_TRUE( pRestoredGimmick != nullptr && pRestoredTrigger != nullptr );
    const vector<GameObjectHandle> listRestored = Util::collectSpawned( manager, pRestoredOwner->getHandle() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listRestored.size() );                    // 키 때의 하나만 — 버린 시간선의 것은 없다
    SW_EXPECT_FALSE( Util::press( *pRestoredGimmick, *pRestoredTrigger ) ); // 되살아난 표지가 되살아난 기믹 · 노드를 가리킨다

    manager.destroyGameObject( manager.resolveGameObject( listRestored[0] ) );
    SW_EXPECT_TRUE( Util::press( *pRestoredGimmick, *pRestoredTrigger ) ); // 대조: 회로는 살아 있고, 자리가 나면 다시 낸다
    manager.endPlay();
}

SW_TEST_FILE_END()
