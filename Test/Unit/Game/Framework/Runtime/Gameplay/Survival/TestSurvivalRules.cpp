#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Gameplay/Behavior/GameActionCall.h"
#include "Engine/Rendering/Visual/Component/PointLightComponent.h"
#include "Engine/World/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDocument.h"

#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Character/AI/AIStimulusSourceComponent.h"
#include "Game/Framework/Runtime/Character/AI/Director/AIDirectorProfile.h"
#include "Game/Framework/Runtime/Character/Control/Controller/FollowOwnerAIControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/RescueComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/NoiseEmitterComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedsComponent.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedStationComponent.h"
#include "Game/Framework/Runtime/Gameplay/Stealth/StealthObserverComponent.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedSet.h"
#include "Game/Framework/Runtime/Gameplay/Survival/BarricadeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/HordeSpawnerComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/CheckpointRetryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/SurvivorMeleeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/TrapComponent.h"
#include "Game/Framework/Runtime/Gameplay/Survival/InfectedComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Unit/Engine/Data/Asset/Cache/SharedAssetRefTestAccess.h"
#include "Unit/Engine/World/Navigation/NavTestSettings.h"
#include "Unit/Engine/World/Navigation/Scene/NavBoxSourceTestComponent.h"
#include "Unit/Engine/World/Navigation/Scene/SceneNavigationSubsystemTestAccess.h"
#include "Unit/Engine/World/Scene/SceneTestNode.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Gimmick/Trigger/NoiseEmitterComponentTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Survival/InfectedComponentTestAccess.h"

SW_TEST_FILE_BEGIN( TestSurvivalRules )

using namespace sw;

namespace
{
    /** @struct NeedsComponentTestAccess @brief `NeedsComponent` 의 비공개 값을 테스트에 엽니다. */
    struct NeedsComponentTestAccess
    {
        static constexpr const utf8* kActionCountField = "_actionCount";
        static constexpr const utf8* kUnreachableField = "_listUnreachableStation";

        static int32  getActionCount( const NeedsComponent& self ) { return test::ReflectedFieldRead::read<int32>( self, kActionCountField ); }
        static size_t getUnreachableCount( const NeedsComponent& self ) { return test::ReflectedFieldRead::readReference<vector<GameObjectHandle>>( self, kUnreachableField ).size(); }
    };

    /** @struct HordeSpawnerComponentTestAccess @brief `HordeSpawnerComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct HordeSpawnerComponentTestAccess
    {
        static constexpr const utf8* kAdvancePacing = "advancePacing";
        static constexpr const utf8* kComputeBatch = "computeBatch";
        static constexpr const utf8* kFindSpawnPoint = "findSpawnPoint";

        static void             advancePacing( HordeSpawnerComponent& self, const GameObjectManager& manager ) { test::ReflectedMethod<void( const GameObjectManager& )>::call( self, kAdvancePacing, manager ); }
        static int32            computeBatch( const HordeSpawnerComponent& self ) { return test::ReflectedMethod<int32()>::call( self, kComputeBatch ); }
        static optional<float3> findSpawnPoint( const HordeSpawnerComponent& self, const GameObjectManager& manager, int32 index ) { return test::ReflectedMethod<optional<float3>( const GameObjectManager&, int32 )>::call( self, kFindSpawnPoint, manager, index ); }

        static constexpr const utf8* kDirectorField = "_director";

        static string describePhase( const HordeSpawnerComponent& self ) { return string( test::ReflectedFieldRead::readReference<AIDirector>( self, kDirectorField ).getPhase().c_str() ); }
    };

    /** @struct RescueComponentTestAccess @brief `RescueComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RescueComponentTestAccess
    {
        static constexpr const utf8* kRescue = "rescue";

        static bool rescue( RescueComponent& self, const GameObject& rescuer ) { return test::ReflectedMethod<bool( const GameObject& )>::call( self, kRescue, rescuer ); }
    };

    /** @struct TrapComponentTestAccess @brief `TrapComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TrapComponentTestAccess
    {
        static constexpr const utf8* kSetOrRearm = "setOrRearm";

        static bool setOrRearm( TrapComponent& self, const GameObject& worker ) { return test::ReflectedMethod<bool( const GameObject& )>::call( self, kSetOrRearm, worker ); }
    };

    /** @struct SurvivorMeleeComponentTestAccess @brief `SurvivorMeleeComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SurvivorMeleeComponentTestAccess
    {
        static constexpr const utf8* kStrike = "strike";

        static bool strike( SurvivorMeleeComponent& self, GameObjectManager& manager, bool bKick ) { return test::ReflectedMethod<bool( GameObjectManager&, bool )>::call( self, kStrike, manager, bKick ); }
    };

    /** @struct NeedStationComponentTestAccess @brief `NeedStationComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct NeedStationComponentTestAccess
    {
        static constexpr const utf8* kApplyTo = "applyTo";
        static constexpr const utf8* kOfferField = "_listOffer";

        static bool applyTo( NeedStationComponent& self, GameObject& target ) { return test::ReflectedMethod<bool( GameObject& )>::call( self, kApplyTo, target ); }
        /** @brief 조건 없는 줄 하나를 더합니다. */
        static NeedStationOffer& addOffer( NeedStationComponent& self, const utf8* pAction )
        {
            NeedStationOffer& offer = test::ReflectedFieldRead::edit<vector<NeedStationOffer>>( self, kOfferField ).emplace_back();
            offer._action           = hashed_string( pAction );
            return offer;
        }
    };
} // namespace

constexpr float32 kSurvivalTolerance = MathUtil::kCoarseEpsilon;

namespace
{
    /** @brief 16 m × 16 m 바닥에 서쪽 끝부터 x 2 까지 막은 벽(z 0)을 세운 씬입니다. 남북으로 가려면 동쪽 끝을 돌아야 한다. */
    class WalledRoomWorld final
    {
    public:
        static constexpr float32 kWallEnd = 2.0f;

        /** @brief 씬을 세우고 내비메시를 굽습니다. 실패하면 false 입니다. */
        bool prepare()
        {
            SceneDocument document{};
            document._name   = "WalledRoom";
            document._bValid = true;
            document._listGameObjectNode.push_back( test::SceneTestNode::make( 1, "Ground", "0,0,0", {}, "<NavMeshSurfaceComponent _geometrySource=\"Both\" />" ) );
            if ( _scene.instantiate( document ) == false )
                return false;
            // 바닥과 벽을 바닥 오브젝트의 내비 기하로 낸다
            NavBoxSourceTestComponent::attach( getObjects().findGameObjectByName( hashed_string{ "Ground" } ),
                                               { NavTestBox{ float3{}, float3{ 8.0f, 0.5f, 8.0f } }, NavTestBox{ float3{ kWallEnd - 5.0f, 2.0f, 0.0f }, float3{ 5.0f, 2.0f, 0.5f } } } );
            const NavMeshSettings settings = test::NavTestSettings::makeSingleAgent();
            getNavigation().setSettings( settings );
            return SceneNavigationSubsystemTestAccess::ensureNavMesh( getNavigation(), settings._defaultAgentType ) != nullptr;
        }

        /** @brief 내비게이션 갱신 한 번(갱신 → 결과 쓰기)입니다. */
        void stepNavigation( float32 deltaTime ) const
        {
            getNavigation().update( GameSeconds{ deltaTime } );
            getNavigation().completeFrameJob();
        }

        GameObjectManager& getObjects() const { return *_scene.getObjectManager(); }

    private:
        SceneNavigationSubsystem& getNavigation() const { return getObjects().getSubsystem<SceneNavigationSubsystem>(); }

    private:
        Scene _scene{ "WalledRoom" };
    };
} // namespace

constexpr const utf8* kWoundXML = R"(<NeedCatalog>
  <Need id="wound" max="100" rate="-2" progressOnceHurt="true"/>
  <Action id="bitten"><Change need="wound" amount="-30"/></Action>
  <Action id="bandage"><Change need="wound" amount="100"/></Action>
</NeedCatalog>)";

SW_TEST_CASE( SurvivalRulesTest, WoundProgressesOnlyOnceHurt )
{
    NeedCatalog catalog{};
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kWoundXML, "WoundTest" ) );
    NeedSet needs{};
    needs.reset( catalog );
    const NeedSet::Environment environment{};
    const hashed_string   wound( "wound" );

    needs.advance( catalog, 5.0f, environment );
    SW_EXPECT_NEAR( 100.0f, needs.getValue( wound ), kSurvivalTolerance );
    SW_REQUIRE_TRUE( needs.applyAction( catalog, hashed_string( "bitten" ) ) );
    needs.advance( catalog, 5.0f, environment );
    SW_EXPECT_NEAR( 60.0f, needs.getValue( wound ), kSurvivalTolerance );
    SW_REQUIRE_TRUE( needs.applyAction( catalog, hashed_string( "bandage" ) ) );
    needs.advance( catalog, 5.0f, environment );
    SW_EXPECT_NEAR( 100.0f, needs.getValue( wound ), kSurvivalTolerance );
}

SW_TEST_CASE( SurvivalRulesTest, WatcherFacesOnlyWhatIsInsideTheCone )
{
    const float3  watcher{ 0.0f, 0.0f, 0.0f };
    const float3  forward{ 0.0f, 0.0f, 1.0f };
    const Radians half = Radians::fromDegrees( 45.0f );
    SW_EXPECT_TRUE( InfectedComponent::isFacing( watcher, forward, float3{ 2.0f, 5.0f, 8.0f }, half ) );
    SW_EXPECT_FALSE( InfectedComponent::isFacing( watcher, forward, float3{ 8.0f, 0.0f, 2.0f }, half ) );
    SW_EXPECT_FALSE( InfectedComponent::isFacing( watcher, forward, float3{ 0.0f, 0.0f, -4.0f }, half ) );
    SW_EXPECT_FALSE( InfectedComponent::isFacing( watcher, forward, watcher, half ) );
}

/** @brief [SurvivalRulesTest] 되돌아올 지점은 상태로 남는다 — 월드 원점이 옮겨진 뒤에 되살려도 같은 절대 자리로 돌아간다 */
SW_TEST_CASE( SurvivalRulesTest, RetryPointSurvivesRestoreAcrossOrigin )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Survivor" ) );
    SceneComponent*   pScene  = pObject->addComponent<SceneComponent>();
    pScene->setLocalPosition( float3{ 1010.0f, 0.0f, 5.0f } );
    CheckpointRetryComponent* pRetry = pObject->addComponent<CheckpointRetryComponent>();
    pRetry->setCheckpoint();
    Archive archive;
    pRetry->writeState( archive );
    vector<uint8> bytes;
    archive.writeData( bytes );

    GameObjectManager restoredManager;
    GameObject*       pRestoredObject = restoredManager.createGameObject( hashed_string( "Survivor" ) );
    SceneComponent*   pRestoredScene  = pRestoredObject->addComponent<SceneComponent>();
    CheckpointRetryComponent* pRestored = pRestoredObject->addComponent<CheckpointRetryComponent>();
    restoredManager.setWorldOrigin( double3{ 1000.0, 0.0, 0.0 } );
    ComponentStateCodec::restoreComponent( *pRestored, std::move( bytes ) );
    pRestored->retry();
    SW_EXPECT_NEAR( 10.0f, pRestoredScene->getWorldPosition()._x, 1.0e-3f );
    SW_EXPECT_NEAR( 5.0f, pRestoredScene->getWorldPosition()._z, 1.0e-3f );
}

/** @brief [SurvivalRulesTest] 저장 · 즉사 동작은 지점을 옮기고, 죽는 연출이 있으면 그 시간 뒤에 되돌린다 */
SW_TEST_CASE( SurvivalRulesTest, CheckpointAndStagedDeathActions )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Survivor" ) );
    SceneComponent*   pScene  = pObject->addComponent<SceneComponent>();
    CheckpointRetryComponent* pRetry = pObject->addComponent<CheckpointRetryComponent>();
    test::ReflectedFieldRead::write( *pRetry, "_deathDuration", Duration::fromSeconds( 0.5 ) );
    manager.beginPlay();

    ActionContext context;
    GameplayAuthorityInfo::setActionTarget( context._world, pObject );
    GameActionCall checkpoint;
    GameActionCall die;
    SW_REQUIRE_TRUE( GameActionCall::compileText( "survival.checkpoint", "test", checkpoint ) );
    SW_REQUIRE_TRUE( GameActionCall::compileText( "survival.die", "test", die ) );
    pScene->setWorldPosition( float3{ 4.0f, 0.0f, 0.0f } );
    SW_EXPECT_TRUE( checkpoint.invoke( context ) == ActionResult::Succeeded );
    pScene->setWorldPosition( float3{ 9.0f, 0.0f, 0.0f } );
    SW_EXPECT_TRUE( die.invoke( context ) == ActionResult::Succeeded );

    manager.update( GameSeconds{ 0.25f } );
    SW_EXPECT_TRUE( pRetry->isDying() );
    SW_EXPECT_NEAR( 9.0f, pScene->getWorldPosition()._x, kSurvivalTolerance );
    manager.update( GameSeconds{ 0.25f } );
    manager.update( GameSeconds{ 0.25f } );
    SW_EXPECT_FALSE( pRetry->isDying() );
    SW_EXPECT_NEAR( 4.0f, pScene->getWorldPosition()._x, kSurvivalTolerance );
}

/** @brief [SurvivalRulesTest] 관찰자의 단계 · 두 자리와 위협의 쫓던 자리는 원점이 옮겨진 뒤에 되살려도 남는다 */
SW_TEST_CASE( SurvivalRulesTest, SensedPositionsSurviveRestoreAcrossOrigin )
{
    GameObjectManager         manager;
    GameObject*               pObject   = manager.createGameObject( hashed_string( "Guard" ) );
    StealthObserverComponent* pObserver = pObject->addComponent<StealthObserverComponent>();
    InfectedComponent*          pThreat   = pObject->addComponent<InfectedComponent>();

    AwarenessState& awareness    = test::ReflectedFieldRead::edit<AwarenessState>( *pObserver, "_awareness" );
    awareness._stage             = AwarenessLevel::Searching;
    awareness._suspicion         = 0.5f;
    awareness._lastKnownPosition = float3{ 1010.0f, 0.0f, 5.0f };

    test::ReflectedFieldRead::edit<float3>( *pObserver, "_homePosition" ) = float3{ 1020.0f, 0.0f, 0.0f };
    test::ReflectedFieldRead::edit<float3>( *pThreat, "_goal" )           = float3{ 1030.0f, 0.0f, 0.0f };

    Archive observerArchive;
    pObserver->writeState( observerArchive );
    vector<uint8> observerBytes;
    observerArchive.writeData( observerBytes );
    Archive threatArchive;
    pThreat->writeState( threatArchive );
    vector<uint8> threatBytes;
    threatArchive.writeData( threatBytes );

    GameObjectManager         restoredManager;
    GameObject*               pRestoredObject = restoredManager.createGameObject( hashed_string( "Guard" ) );
    StealthObserverComponent* pRestored       = pRestoredObject->addComponent<StealthObserverComponent>();
    InfectedComponent*          pRestoredThreat = pRestoredObject->addComponent<InfectedComponent>();
    restoredManager.setWorldOrigin( double3{ 1000.0, 0.0, 0.0 } );
    ComponentStateCodec::restoreComponent( *pRestored, std::move( observerBytes ) );
    ComponentStateCodec::restoreComponent( *pRestoredThreat, std::move( threatBytes ) );

    const AwarenessState& restored = pRestored->getAwareness();
    SW_EXPECT_TRUE( restored._stage == AwarenessLevel::Searching );
    SW_EXPECT_NEAR( 0.5f, restored._suspicion, 1.0e-3f );
    SW_EXPECT_NEAR( 10.0f, restored._lastKnownPosition._x, 1.0e-3f );
    SW_EXPECT_NEAR( 20.0f, test::ReflectedFieldRead::edit<float3>( *pRestored, "_homePosition" )._x, 1.0e-3f );
    SW_EXPECT_NEAR( 30.0f, test::ReflectedFieldRead::edit<float3>( *pRestoredThreat, "_goal" )._x, 1.0e-3f );
}
/** @brief [SurvivalRulesTest] 다리가 부서지면 기고, 죽으면 더 맞지 않으며, 터지는 종류는 반경 안의 몸에만 폭발 행동을 건다 */
SW_TEST_CASE( SurvivalRulesTest, DamageCripplesKillsAndBlasts )
{
    NeedCatalog catalog{};
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kWoundXML, "BlastTest" ) );
    GameObjectManager manager;
    GameObject*       pThreatObject = manager.createGameObject( hashed_string( "Bloater" ) );
    (void)pThreatObject->addComponent<SceneComponent>();
    InfectedComponent* pThreat = pThreatObject->addComponent<InfectedComponent>();
    test::ReflectedFieldRead::write( *pThreat, "_legHealth", 40.0f );
    test::ReflectedFieldRead::write( *pThreat, "_blastRadius", 3.0f );
    test::ReflectedFieldRead::write( *pThreat, "_blastAction", hashed_string( "bitten" ) );

    NeedsComponent* arrNeeds[2]{};
    for ( int32 index = 0; index < 2; ++index )
    {
        GameObject*     pObject = manager.createGameObject( hashed_string( index == 0 ? "Near" : "Far" ) );
        SceneComponent* pScene  = pObject->addComponent<SceneComponent>();
        pScene->setLocalPosition( float3{ index == 0 ? 2.0f : 10.0f, 0.0f, 0.0f } );
        arrNeeds[index] = pObject->addComponent<NeedsComponent>();
        arrNeeds[index]->setCatalog( SharedAssetRefTestAccess::borrow( &catalog ) );
    }

    pThreat->damage( manager, 10.0f, 50.0f );
    SW_EXPECT_TRUE( InfectedComponentTestAccess::isCrawling( *pThreat ) );
    SW_EXPECT_FALSE( pThreat->isDead() );
    pThreat->damage( manager, 90.0f, 0.0f );
    SW_EXPECT_TRUE( pThreat->isDead() );
    pThreat->damage( manager, 90.0f, 0.0f ); // 두 번 터지지 않는다
    const hashed_string wound( "wound" );
    SW_EXPECT_NEAR( 0.7f, arrNeeds[0]->getRatio( wound ), kSurvivalTolerance );
    SW_EXPECT_NEAR( 1.0f, arrNeeds[1]->getRatio( wound ), kSurvivalTolerance );
}

/** @brief [SurvivalRulesTest] 손이 모자라는 벽은 몰린 무리가 쌓인 만큼 넘고, 고치면 쌓인 것이 사라지며, 부서지면 막지 않는다 */
SW_TEST_CASE( SurvivalRulesTest, HordePilesUpAndBarrierBreaks )
{
    GameObjectManager   manager;
    GameObject*         pObject  = manager.createGameObject( hashed_string( "Wall" ) );
    BarricadeComponent* pBarrier = pObject->addComponent<BarricadeComponent>();
    test::ReflectedFieldRead::write( *pBarrier, "_height", 2.0f );
    SW_EXPECT_FALSE( pBarrier->allowsClimb( 1.0f ) );
    pBarrier->addPile( 0.5f );
    SW_EXPECT_FALSE( pBarrier->allowsClimb( 1.0f ) );
    pBarrier->addPile( 0.5f );
    SW_EXPECT_TRUE( pBarrier->allowsClimb( 1.0f ) );
    SW_EXPECT_FALSE( pBarrier->allowsClimb( 0.0f ) ); // 못 오르는 종류는 쌓여도 못 오른다
    pBarrier->repair( 1.0f );
    SW_EXPECT_FALSE( pBarrier->allowsClimb( 1.0f ) );
    pBarrier->damage( 100.0f );
    SW_EXPECT_FALSE( pBarrier->isStanding() );
}

/** @brief [SurvivalRulesTest] 빈 자리는 가방의 재료로 짓고, 상하면 재료를 내고 고치며, 재료가 모자라거나 할 일이 없으면 가방을 그대로 둔다 */
SW_TEST_CASE( SurvivalRulesTest, BarricadeIsBuiltAndRepairedWithMaterials )
{
    SW_EXPECT_LOG( "Barricade.NoMaterial" );
    ItemCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<ItemCatalog><Item id="wood_log" name="Wood Log" category="Material" maxStack="20"/></ItemCatalog>)", "BuildTest" ) );
    GameObjectManager   manager;
    GameObject*         pWorker = manager.createGameObject( hashed_string( "Builder" ) );
    InventoryComponent* pBag    = pWorker->addComponent<InventoryComponent>();
    InventoryDesc       settings;
    settings._slotCount = 4;
    SW_REQUIRE_TRUE( pBag->initialize( catalog, settings ) != GameStateInitResult::Refused );
    const hashed_string wood( "wood_log" );
    SW_REQUIRE_EQUAL( 4, pBag->requireInventory().addItem( wood, 4 ) );

    BarricadeComponent* pSite = manager.createGameObject( hashed_string( "Site" ) )->addComponent<BarricadeComponent>();
    test::ReflectedFieldRead::write( *pSite, "_bStartsAsSite", true );
    test::ReflectedFieldRead::write( *pSite, "_material", wood );
    test::ReflectedFieldRead::write( *pSite, "_materialCount", 2 );
    SW_EXPECT_FALSE( pSite->isStanding() );
    SW_EXPECT_TRUE( pSite->buildOrRepair( *pWorker ) );
    SW_EXPECT_TRUE( pSite->isStanding() );
    SW_EXPECT_FALSE( pSite->buildOrRepair( *pWorker ) ); // 온전한 벽에는 재료를 쓰지 않는다
    SW_EXPECT_EQUAL( 2, pBag->countItem( wood ) );
    pSite->damage( 100.0f );
    SW_EXPECT_TRUE( pSite->buildOrRepair( *pWorker ) );
    SW_EXPECT_TRUE( pSite->isStanding() );
    pSite->damage( 10.0f );
    SW_EXPECT_FALSE( pSite->buildOrRepair( *pWorker ) ); // 재료가 다 떨어졌다
    SW_EXPECT_EQUAL( 0, pBag->countItem( wood ) );

    // 실제 플레이어는 폰이고 가방은 쥔 조종자에 있다
    GameObject*    pPawnObject = manager.createGameObject( hashed_string( "Pawn" ) );
    PawnComponent* pPawn       = pPawnObject->addComponent<PawnComponent>();
    GameObject*    pHolder     = manager.createGameObject( hashed_string( "Holder" ) );
    pHolder->addComponent<FollowOwnerAIControllerComponent>()->possess( *pPawn );
    InventoryComponent* pHeld = pHolder->addComponent<InventoryComponent>();
    SW_REQUIRE_TRUE( pHeld->initialize( catalog, settings ) != GameStateInitResult::Refused );
    SW_REQUIRE_EQUAL( 2, pHeld->requireInventory().addItem( wood, 2 ) );
    SW_EXPECT_TRUE( pSite->buildOrRepair( *pPawnObject ) );
    SW_EXPECT_EQUAL( 0, pHeld->countItem( wood ) );
}

/** @brief [SurvivalRulesTest] 빈 함정 자리는 발동하지 않고, 재료를 내면 설치되며, 다 쓴 함정은 다시 채운다 */
SW_TEST_CASE( SurvivalRulesTest, TrapIsSetAndRearmedWithMaterials )
{
    SW_EXPECT_LOG( "Trap.NoMaterial" );
    ItemCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<ItemCatalog><Item id="wood_log" name="Wood Log" category="Material" maxStack="20"/></ItemCatalog>)", "TrapTest" ) );
    GameObjectManager   manager;
    GameObject*         pWorker = manager.createGameObject( hashed_string( "Builder" ) );
    InventoryComponent* pBag    = pWorker->addComponent<InventoryComponent>();
    InventoryDesc       settings;
    settings._slotCount = 4;
    SW_REQUIRE_TRUE( pBag->initialize( catalog, settings ) != GameStateInitResult::Refused );
    const hashed_string wood( "wood_log" );
    SW_REQUIRE_EQUAL( 4, pBag->requireInventory().addItem( wood, 4 ) );

    TrapComponent* pTrap = manager.createGameObject( hashed_string( "Trap" ) )->addComponent<TrapComponent>();
    test::ReflectedFieldRead::write( *pTrap, "_bStartsAsSite", true );
    test::ReflectedFieldRead::write( *pTrap, "_material", wood );
    test::ReflectedFieldRead::write( *pTrap, "_materialCount", 2 );
    test::ReflectedFieldRead::write( *pTrap, "_charges", 1 );
    SW_EXPECT_FALSE( pTrap->trigger() );
    SW_EXPECT_TRUE( TrapComponentTestAccess::setOrRearm( *pTrap, *pWorker ) );
    SW_EXPECT_FALSE( TrapComponentTestAccess::setOrRearm( *pTrap, *pWorker ) ); // 가득 찬 함정에는 재료를 쓰지 않는다
    SW_EXPECT_EQUAL( 2, pBag->countItem( wood ) );
    SW_EXPECT_TRUE( pTrap->trigger() );
    SW_EXPECT_FALSE( pTrap->isArmed() );
    SW_EXPECT_TRUE( TrapComponentTestAccess::setOrRearm( *pTrap, *pWorker ) );
    SW_EXPECT_TRUE( pTrap->isArmed() );
    SW_EXPECT_TRUE( pTrap->trigger() );
    SW_EXPECT_FALSE( TrapComponentTestAccess::setOrRearm( *pTrap, *pWorker ) ); // 재료가 다 떨어졌다
    SW_EXPECT_FALSE( pTrap->isArmed() );
}

/** @brief [SurvivalRulesTest] 원판 함정은 가운데까지, 인계철선은 로컬 X 로 뻗은 선까지의 평면 거리로 감지한다(메시 배율은 길이에 들지 않는다) */
SW_TEST_CASE( SurvivalRulesTest, TripwireSensesAlongItsLength )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Wire" ) );
    SceneComponent*   pScene  = pObject->addComponent<SceneComponent>();
    pScene->setLocalPosition( float3{ 10.0f, 0.25f, 0.0f } );
    pScene->setLocalScale( float3{ 3.0f, 0.02f, 0.02f } );
    TrapComponent* pTrap = pObject->addComponent<TrapComponent>();
    test::ReflectedFieldRead::write( *pTrap, "_radius", 0.4f );

    const float3 besideEnd{ 11.4f, 1.0f, 0.3f };
    const float3 across{ 10.0f, 0.0f, 1.0f };
    SW_EXPECT_FALSE( pTrap->isTouching( pScene->getWorldMatrix(), besideEnd ) ); // 원판: 가운데에서 1.4 m
    test::ReflectedFieldRead::write( *pTrap, "_wireLength", 3.0f );
    SW_EXPECT_TRUE( pTrap->isTouching( pScene->getWorldMatrix(), besideEnd ) );
    SW_EXPECT_FALSE( pTrap->isTouching( pScene->getWorldMatrix(), across ) );

    pScene->setLocalRotation( float3{ 0.0f, MathUtil::kHalfPi, 0.0f } ); // 선이 Z 로 돈다
    SW_EXPECT_TRUE( pTrap->isTouching( pScene->getWorldMatrix(), across ) );
    SW_EXPECT_FALSE( pTrap->isTouching( pScene->getWorldMatrix(), besideEnd ) );
}

/** @brief [SurvivalRulesTest] 동료는 둘레의 감염체를 치운 뒤에만 구해지고, 구한 사람을 주인으로 따른다 */
SW_TEST_CASE( SurvivalRulesTest, StrandedCompanionFollowsOnceTheAreaIsClear )
{
    GameObjectManager manager;
    const auto        makeAt = [&manager]( const utf8* pName, float32 x ) -> GameObject*
    {
        GameObject*     pObject = manager.createGameObject( hashed_string( pName ) );
        SceneComponent* pScene  = pObject->addComponent<SceneComponent>();
        pScene->setLocalPosition( float3{ x, 0.0f, 0.0f } );
        return pObject;
    };
    GameObject*                       pCompanion  = makeAt( "Companion", 0.0f );
    PawnComponent*                    pPawn       = pCompanion->addComponent<PawnComponent>();
    RescueComponent*                  pRescue     = pCompanion->addComponent<RescueComponent>();
    FollowOwnerAIControllerComponent* pController = manager.createGameObject( hashed_string( "Controller" ) )->addComponent<FollowOwnerAIControllerComponent>();
    pController->possess( *pPawn );
    InfectedComponent* pThreat  = makeAt( "Guard", 4.0f )->addComponent<InfectedComponent>();
    GameObject*      pRescuer = makeAt( "Rescuer", -2.0f );

    SW_EXPECT_FALSE( RescueComponentTestAccess::rescue( *pRescue, *pRescuer ) );
    SW_EXPECT_FALSE( pRescue->isFollowing() );
    pThreat->damage( manager, 100.0f, 0.0f );
    SW_EXPECT_TRUE( RescueComponentTestAccess::rescue( *pRescue, *pRescuer ) );
    SW_EXPECT_TRUE( pRescue->isFollowing() );
    SW_EXPECT_TRUE( pController->getOwnerObject() == pRescuer->getHandle() );

    // 조종자는 세이브에 없다. 되살린 동료는 새 조종자를 구한 사람에게 다시 맞춘다
    const expected<string> state = ObjectStateSerializer::save( pCompanion, SerializeFormat::XML, ObjectSaveParams{ SerializePurpose::Snapshot } );
    SW_REQUIRE_TRUE( state.has_value() );
    GameObject* pRestored = manager.createGameObject( hashed_string( "Restored" ) );
    SW_REQUIRE_TRUE( ObjectStateSerializer::load( pRestored, *state, SerializeFormat::XML, ObjectLoadContext{ SerializePurpose::Snapshot } ) );
    PawnComponent*   pRestoredPawn   = pRestored->getComponent<PawnComponent>();
    RescueComponent* pRestoredRescue = pRestored->getComponent<RescueComponent>();
    SW_REQUIRE_TRUE( pRestoredPawn != nullptr && pRestoredRescue != nullptr );
    FollowOwnerAIControllerComponent* pFresh = manager.createGameObject( hashed_string( "Fresh" ) )->addComponent<FollowOwnerAIControllerComponent>();
    pFresh->possess( *pRestoredPawn );
    SW_EXPECT_TRUE( ( test::ReflectedMethod<bool( const GameObjectManager& )>::call( *pRestoredRescue, "followRescuer", manager ) ) );
    SW_EXPECT_TRUE( pFresh->getOwnerObject() == pRescuer->getHandle() );
}

/** @brief [SurvivalRulesTest] 둘레에 감염체가 몰리면 감독이 쉼 단계로 넘어가 세우기를 멈추고, 그 단계는 상태로 남는다 */
SW_TEST_CASE( SurvivalRulesTest, HordePacingRestsWhenTensionIsHigh )
{
    shared_ptr<AIDirectorProfile> pProfile = make_shared<AIDirectorProfile>();
    SW_REQUIRE_TRUE( pProfile->loadFromDetachedText( R"(<AIDirector startPhase="BuildUp">
  <Intensity max="1" decayPerSecond="0">
    <Signal id="enemiesNear" type="Rate" scale="1" combat="true"/>
  </Intensity>
  <Phase id="BuildUp" spawnScale="1"><Exit to="Relax" intensityAbove="0.5"/></Phase>
  <Phase id="Relax" spawnScale="0"><Exit to="BuildUp" minTime="100"/></Phase>
</AIDirector>)",
                                                      "PacingTest" ) );

    GameObjectManager manager;
    const auto        makeSpawner = [&manager, &pProfile]( const utf8* pName ) -> HordeSpawnerComponent*
    {
        GameObject* pObject = manager.createGameObject( hashed_string( pName ) );
        (void)pObject->addComponent<SceneComponent>();
        HordeSpawnerComponent* pSpawner = pObject->addComponent<HordeSpawnerComponent>();

        test::ReflectedFieldRead::edit<shared_ptr<const AIDirectorProfile>>( *pSpawner, "_pProfile" ) = pProfile;
        test::ReflectedFieldRead::write( *pSpawner, "_frameTime", 1.0f );
        return pSpawner;
    };
    HordeSpawnerComponent* pSpawner = makeSpawner( "Shelter" );

    HordeSpawnerComponentTestAccess::advancePacing( *pSpawner, manager );
    SW_EXPECT_EQUAL( 5, HordeSpawnerComponentTestAccess::computeBatch( *pSpawner ) );
    GameObject* pThreatObject = manager.createGameObject( hashed_string( "Zombie" ) );
    (void)pThreatObject->addComponent<SceneComponent>();
    (void)pThreatObject->addComponent<InfectedComponent>();
    HordeSpawnerComponentTestAccess::advancePacing( *pSpawner, manager );
    SW_EXPECT_EQUAL( 0, HordeSpawnerComponentTestAccess::computeBatch( *pSpawner ) );
    SW_EXPECT_TRUE( HordeSpawnerComponentTestAccess::describePhase( *pSpawner ) == "Relax" );

    Archive archive;
    pSpawner->writeState( archive );
    vector<uint8> bytes;
    archive.writeData( bytes );
    HordeSpawnerComponent* pRestored = makeSpawner( "Restored" );
    ComponentStateCodec::restoreComponent( *pRestored, std::move( bytes ) );
    SW_EXPECT_TRUE( HordeSpawnerComponentTestAccess::describePhase( *pRestored ) == "Relax" );
}

/** @brief [SurvivalRulesTest] 산성 웅덩이는 1 초마다 안의 몸에만 걸리고, 시간이 다 되면 멈추며, 뱉은 쪽이 죽어도 남는다 */
SW_TEST_CASE( SurvivalRulesTest, AcidPoolPulsesUntilItDries )
{
    NeedCatalog catalog{};
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kWoundXML, "PoolTest" ) );
    GameObjectManager manager;
    GameObject*       pThreatObject = manager.createGameObject( hashed_string( "Spitter" ) );
    (void)pThreatObject->addComponent<SceneComponent>();
    InfectedComponent* pThreat = pThreatObject->addComponent<InfectedComponent>();
    test::ReflectedFieldRead::write( *pThreat, "_damageTaken", 100.0f ); // 죽은 몸
    test::ReflectedFieldRead::write( *pThreat, "_frameTime", 1.0f );
    test::ReflectedFieldRead::write( *pThreat, "_poolLeft", 2.0f );
    test::ReflectedFieldRead::write( *pThreat, "_poolRadius", 3.0f );
    test::ReflectedFieldRead::write( *pThreat, "_poolAction", hashed_string( "bitten" ) );

    NeedsComponent* arrNeeds[2]{};
    for ( int32 index = 0; index < 2; ++index )
    {
        GameObject*     pObject = manager.createGameObject( hashed_string( index == 0 ? "Near" : "Far" ) );
        SceneComponent* pScene  = pObject->addComponent<SceneComponent>();
        pScene->setLocalPosition( float3{ index == 0 ? 2.0f : 10.0f, 0.0f, 0.0f } );
        arrNeeds[index] = pObject->addComponent<NeedsComponent>();
        arrNeeds[index]->setCatalog( SharedAssetRefTestAccess::borrow( &catalog ) );
    }
    for ( int32 step = 0; step < 3; ++step )
    {
        pThreat->update( manager );
    }

    const hashed_string wound( "wound" );
    SW_EXPECT_NEAR( 0.4f, arrNeeds[0]->getRatio( wound ), kSurvivalTolerance );
    SW_EXPECT_NEAR( 1.0f, arrNeeds[1]->getRatio( wound ), kSurvivalTolerance );
}

/** @brief [SurvivalRulesTest] 아무것도 못 느끼면 켜진 등으로 가고, 끄면 그 자리에 선다 */
SW_TEST_CASE( SurvivalRulesTest, LampLuresUntilSwitchedOff )
{
    GameObjectManager manager;
    GameObject*       pLamp      = manager.createGameObject( hashed_string( "Lamp" ) );
    SceneComponent*   pLampScene = pLamp->addComponent<SceneComponent>();
    pLampScene->setLocalPosition( float3{ 0.0f, 0.0f, 8.0f } );
    PointLightComponent* pLight = pLamp->addComponent<PointLightComponent>();
    pLight->setWorldPosition( float3{ 0.0f, 0.0f, 8.0f } );
    pLight->setIntensity( 2.0f );
    pLight->setRadius( 6.0f );

    GameObject*      pThreatObject = manager.createGameObject( hashed_string( "Zombie" ) );
    SceneComponent*  pScene        = pThreatObject->addComponent<SceneComponent>();
    InfectedComponent* pThreat       = pThreatObject->addComponent<InfectedComponent>();
    test::ReflectedFieldRead::write( *pThreat, "_lightRange", 15.0f );
    test::ReflectedFieldRead::write( *pThreat, "_moveSpeed", 1.0f );
    test::ReflectedFieldRead::write( *pThreat, "_frameTime", 1.0f );

    pThreat->update( manager );
    SW_EXPECT_NEAR( 1.0f, pScene->getWorldPosition()._z, kSurvivalTolerance );
    pLight->setIntensity( 0.0f );
    pThreat->update( manager );
    SW_EXPECT_NEAR( 1.0f, pScene->getWorldPosition()._z, kSurvivalTolerance );
}

/** @brief [SurvivalRulesTest] 등이 여럿이면 가장 가까운 것으로 가고, 거리가 같으면 나중에 놓인 것으로 간다 */
SW_TEST_CASE( SurvivalRulesTest, NearestLampLuresAndTheLaterOneWinsATie )
{
    GameObjectManager manager;
    const auto        addLamp = [&manager]( const utf8* pName, const float3& position ) -> PointLightComponent*
    {
        PointLightComponent* pLight = manager.createGameObject( hashed_string( pName ) )->addComponent<PointLightComponent>();
        pLight->setWorldPosition( position );
        pLight->setIntensity( 2.0f );
        pLight->setRadius( 6.0f );
        return pLight;
    };
    (void)addLamp( "Front", float3{ 0.0f, 0.0f, 8.0f } );
    (void)addLamp( "Back", float3{ 0.0f, 0.0f, -8.0f } );
    PointLightComponent* pSide = addLamp( "Side", float3{ 6.0f, 0.0f, 0.0f } );

    GameObject*        pThreatObject = manager.createGameObject( hashed_string( "Zombie" ) );
    SceneComponent*    pScene        = pThreatObject->addComponent<SceneComponent>();
    InfectedComponent* pThreat       = pThreatObject->addComponent<InfectedComponent>();
    test::ReflectedFieldRead::write( *pThreat, "_lightRange", 15.0f );
    test::ReflectedFieldRead::write( *pThreat, "_moveSpeed", 1.0f );
    test::ReflectedFieldRead::write( *pThreat, "_frameTime", 1.0f );

    pThreat->update( manager );
    SW_EXPECT_NEAR( 1.0f, pScene->getWorldPosition()._x, kSurvivalTolerance );
    pSide->setIntensity( 0.0f );
    pScene->setWorldPosition( float3{} );
    pThreat->update( manager );
    SW_EXPECT_NEAR( -1.0f, pScene->getWorldPosition()._z, kSurvivalTolerance );
}

/** @brief [SurvivalRulesTest] 감염체는 닿은 산 이웃에게서만 물러난다 — 이웃이 색인에 오른 뒤 다가왔어도 지금 자리로 재고, 죽은 몸 · 먼 몸은 밀지 않는다 */
SW_TEST_CASE( SurvivalRulesTest, InfectedKeepsApartFromLivingNeighboursOnly )
{
    GameObjectManager manager;
    const auto        addInfected = [&manager]( const utf8* pName, const float3& position ) -> InfectedComponent*
    {
        GameObject* pObject = manager.createGameObject( hashed_string( pName ) );
        pObject->addComponent<SceneComponent>()->setWorldPosition( position );
        return pObject->addComponent<InfectedComponent>();
    };
    InfectedComponent* pMover     = addInfected( "Mover", float3{} );
    InfectedComponent* pNeighbour = addInfected( "Neighbour", float3{ 2.0f, 0.0f, 1.0f } );
    InfectedComponent* pCorpse    = addInfected( "Corpse", float3{ -0.5f, 0.0f, 1.0f } );
    (void)addInfected( "Far", float3{ 0.0f, 0.0f, 40.0f } );
    test::ReflectedFieldRead::write( *pCorpse, "_damageTaken", 100.0f );
    test::ReflectedFieldRead::write( *pMover, "_spacing", 1.0f );
    test::ReflectedFieldRead::write( *pMover, "_moveSpeed", 1.0f );
    test::ReflectedFieldRead::write( *pMover, "_frameTime", 1.0f );
    pMover->setGoal( float3{ 0.0f, 0.0f, 20.0f } );

    pNeighbour->getOwner().getComponent<SceneComponent>()->setWorldPosition( float3{ 0.5f, 0.0f, 1.0f } );
    pMover->update( manager );
    const float3 moved = pMover->getOwner().getComponent<SceneComponent>()->getWorldPosition();
    SW_EXPECT_NEAR( -0.25f, moved._x, kSurvivalTolerance ); // 모자란 0.5 m 의 절반
    SW_EXPECT_NEAR( 1.0f, moved._z, kSurvivalTolerance );
}

/** @brief [SurvivalRulesTest] 내비메시 에이전트가 있는 감염체는 곧장 가면 막히는 벽을 돌아 소리 난 자리에 닿고, 죽으면 군중에서 빠진다 */
SW_TEST_CASE( SurvivalRulesTest, InfectedWithAnAgentWalksAroundTheWall )
{
    constexpr float32 kStepTime = 1.0f / 30.0f;
    WalledRoomWorld   world;
    SW_REQUIRE_TRUE( world.prepare() );
    GameObjectManager& manager = world.getObjects();
    GameObject*        pBody   = manager.createGameObject( hashed_string( "Zombie" ) );
    SceneComponent*    pScene  = pBody->addComponent<SceneComponent>();
    pScene->setWorldPosition( float3{ 0.0f, 0.5f, -3.0f } );
    NavMeshAgentComponent* pAgent = pBody->addComponent<NavMeshAgentComponent>();
    pAgent->setDriveMode( NavAgentDriveMode::SteerOnly );
    InfectedComponent* pThreat = pBody->addComponent<InfectedComponent>();
    test::ReflectedFieldRead::write( *pThreat, "_moveSpeed", 4.0f );
    test::ReflectedFieldRead::write( *pThreat, "_frameTime", kStepTime );
    manager.beginPlay();
    pThreat->setGoal( float3{ 0.0f, 0.5f, 3.0f } );

    float32 farthestSide = 0.0f;
    float32 crossingSide = 0.0f; // 벽의 줄(z 0)을 넘을 때 옆으로 비켜선 거리
    for ( int32 step = 0; step < 300; ++step )
    {
        const float3 before = pScene->getWorldPosition();
        pThreat->update( manager );
        world.stepNavigation( kStepTime );
        const float3 after = pScene->getWorldPosition();
        farthestSide       = MathUtil::max( farthestSide, after._x );
        if ( before._z < 0.0f && after._z >= 0.0f )
            crossingSide = after._x;
    }
    SW_EXPECT_NEAR( 3.0f, pScene->getWorldPosition()._z, 1.3f ); // 공격 거리(1.2 m) 안에서 선다
    SW_EXPECT_TRUE( crossingSide > WalledRoomWorld::kWallEnd );
    SW_EXPECT_FALSE( pAgent->hasDestination() ); // 닿은 뒤에는 선다
    SW_EXPECT_TRUE( farthestSide >= crossingSide );

    pThreat->damage( manager, 100.0f, 0.0f );
    SW_EXPECT_FALSE( pAgent->isActiveSelf() );
}

/** @brief [SurvivalRulesTest] 에이전트가 있는 주민의 자율 행동은 벽 너머의 자리까지 걸어간 뒤에 하고, 재료를 받는 가까운 자리는 고르지 않는다 */
SW_TEST_CASE( SurvivalRulesTest, AutonomyWalksToTheStationFirst )
{
    constexpr float32 kStepTime = 1.0f / 30.0f;
    NeedCatalog       catalog{};
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<NeedCatalog>
  <Need id="hunger" max="100" startRatio="0.2" rate="0"/>
  <Action id="cook" timeUnits="1"><Change need="hunger" amount="50"/></Action>
</NeedCatalog>)",
                                                   "StationTest" ) );
    WalledRoomWorld world;
    SW_REQUIRE_TRUE( world.prepare() );
    GameObjectManager& manager    = world.getObjects();
    const auto         addStation = [&manager]( const utf8* pName, const float3& position )
    {
        GameObject* pObject = manager.createGameObject( hashed_string( pName ) );
        pObject->addComponent<SceneComponent>()->setWorldPosition( position );
        return &NeedStationComponentTestAccess::addOffer( *pObject->addComponent<NeedStationComponent>(), "cook" );
    };
    (void)addStation( "Stove", float3{ 0.0f, 0.5f, 3.0f } );
    addStation( "CookPot", float3{ -3.0f, 0.5f, -5.0f } )->_materialCount = 1;

    GameObject*     pObject = manager.createGameObject( hashed_string( "Villager" ) );
    SceneComponent* pScene  = pObject->addComponent<SceneComponent>();
    pScene->setWorldPosition( float3{ 0.0f, 0.5f, -3.0f } );
    (void)pObject->addComponent<NavMeshAgentComponent>();
    NeedsComponent* pNeeds = pObject->addComponent<NeedsComponent>();
    pNeeds->setCatalog( SharedAssetRefTestAccess::borrow( &catalog ) );
    test::ReflectedFieldRead::write( *pNeeds, "_bAutonomy", uint8{ SW_TRUE } );
    test::ReflectedFieldRead::write( *pNeeds, "_secondsPerUnit", 1.0f );
    manager.beginPlay();

    float32 actedDistance = -1.0f; // 행동의 효과가 난 때 자리까지의 거리
    for ( int32 step = 0; step < 400 && actedDistance < 0.0f; ++step )
    {
        manager.update( GameSeconds{ kStepTime } );
        if ( NeedsComponentTestAccess::getActionCount( *pNeeds ) > 0 )
            actedDistance = float3::getHorizontalDistance( pScene->getWorldPosition(), float3{ 0.0f, 0.5f, 3.0f } );
    }
    SW_EXPECT_EQUAL( 1, NeedsComponentTestAccess::getActionCount( *pNeeds ) );
    SW_EXPECT_TRUE( 0.0f <= actedDistance && actedDistance <= 1.6f );
}

/** @brief [SurvivalRulesTest] 가까워도 길이 없는 자리는 후보에서 빠져, 주민이 갈 수 있는 먼 자리에서 행동하고 나면 다시 후보가 된다 */
SW_TEST_CASE( SurvivalRulesTest, AutonomySkipsTheStationItCannotReach )
{
    SW_EXPECT_LOG( "Needs.StationUnreachable" );
    constexpr float32 kStepTime = 1.0f / 30.0f;
    NeedCatalog       catalog{};
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<NeedCatalog>
  <Need id="hunger" max="100" startRatio="0.2" rate="0"/>
  <Action id="cook" timeUnits="1" stationRequired="true"><Change need="hunger" amount="50"/></Action>
</NeedCatalog>)",
                                                   "StationTest" ) );
    WalledRoomWorld world;
    SW_REQUIRE_TRUE( world.prepare() );
    GameObjectManager& manager = world.getObjects();
    for ( const float32 z : { -13.0f, 3.0f } ) // 앞의 것은 바닥(±8 m) 밖이다
    {
        GameObject* pObject = manager.createGameObject( hashed_string( z < 0.0f ? "Island" : "Stove" ) );
        pObject->addComponent<SceneComponent>()->setWorldPosition( float3{ 0.0f, 0.5f, z } );
        (void)NeedStationComponentTestAccess::addOffer( *pObject->addComponent<NeedStationComponent>(), "cook" );
    }

    GameObject*     pObject = manager.createGameObject( hashed_string( "Villager" ) );
    SceneComponent* pScene  = pObject->addComponent<SceneComponent>();
    pScene->setWorldPosition( float3{ 0.0f, 0.5f, -6.0f } );
    (void)pObject->addComponent<NavMeshAgentComponent>();
    NeedsComponent* pNeeds = pObject->addComponent<NeedsComponent>();
    pNeeds->setCatalog( SharedAssetRefTestAccess::borrow( &catalog ) );
    test::ReflectedFieldRead::write( *pNeeds, "_bAutonomy", uint8{ SW_TRUE } );
    test::ReflectedFieldRead::write( *pNeeds, "_secondsPerUnit", 1.0f );
    manager.beginPlay();

    bool bSkipped = false;
    for ( int32 step = 0; step < 600 && NeedsComponentTestAccess::getActionCount( *pNeeds ) == 0; ++step )
    {
        manager.update( GameSeconds{ kStepTime } );
        bSkipped = bSkipped || NeedsComponentTestAccess::getUnreachableCount( *pNeeds ) == 1;
    }
    SW_EXPECT_TRUE( bSkipped );
    SW_EXPECT_EQUAL( 1, NeedsComponentTestAccess::getActionCount( *pNeeds ) );
    SW_EXPECT_TRUE( float3::getHorizontalDistance( pScene->getWorldPosition(), float3{ 0.0f, 0.5f, 3.0f } ) <= 1.6f );
    SW_EXPECT_EQUAL( size_t{ 0 }, NeedsComponentTestAccess::getUnreachableCount( *pNeeds ) );
}

/** @brief [SurvivalRulesTest] 냄비는 가방의 날고기를 받고 허기를 채우며, 고기가 없으면 아무것도 하지 않는다 */
SW_TEST_CASE( SurvivalRulesTest, CookingStationSpendsItsMaterial )
{
    SW_EXPECT_LOG( "NeedStation.NoMaterial" );
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( R"(<ItemCatalog><Item id="taming_meat" name="Raw Meat" category="Food" maxStack="10"/></ItemCatalog>)", "CookTest" ) );
    NeedCatalog catalog{};
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<NeedCatalog>
  <Need id="hunger" max="100" startRatio="0.2" rate="0"/>
  <Action id="eatStew"><Change need="hunger" amount="50"/></Action>
</NeedCatalog>)",
                                                   "CookTest" ) );
    GameObjectManager   manager;
    GameObject*         pCook = manager.createGameObject( hashed_string( "Cook" ) );
    InventoryComponent* pBag  = pCook->addComponent<InventoryComponent>();
    InventoryDesc       settings;
    settings._slotCount = 4;
    SW_REQUIRE_TRUE( pBag->initialize( items, settings ) != GameStateInitResult::Refused );
    const hashed_string material( "taming_meat" );
    SW_REQUIRE_EQUAL( 1, pBag->requireInventory().addItem( material, 1 ) );
    NeedsComponent* pNeeds = pCook->addComponent<NeedsComponent>();
    pNeeds->setCatalog( SharedAssetRefTestAccess::borrow( &catalog ) );

    NeedStationComponent* pPot = manager.createGameObject( hashed_string( "CookPot" ) )->addComponent<NeedStationComponent>();
    NeedStationOffer& offer = NeedStationComponentTestAccess::addOffer( *pPot, "eatStew" );
    offer._material         = material;
    offer._materialCount    = 1;
    const hashed_string hunger( "hunger" );
    SW_EXPECT_TRUE( NeedStationComponentTestAccess::applyTo( *pPot, *pCook ) );
    SW_EXPECT_NEAR( 0.7f, pNeeds->getRatio( hunger ), kSurvivalTolerance );
    SW_EXPECT_EQUAL( 0, pBag->countItem( material ) );
    SW_EXPECT_FALSE( NeedStationComponentTestAccess::applyTo( *pPot, *pCook ) );
    SW_EXPECT_NEAR( 0.7f, pNeeds->getRatio( hunger ), kSurvivalTolerance );
}

/** @brief [SurvivalRulesTest] 살금살금은 조용하고, 빨리 움직이면 소리를 낸다 */
SW_TEST_CASE( SurvivalRulesTest, FootstepsAreLoudOnlyWhenFast )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Runner" ) );
    SceneComponent*   pScene  = pObject->addComponent<SceneComponent>();
    (void)pObject->addComponent<AIStimulusSourceComponent>();
    NoiseEmitterComponent* pNoise = pObject->addComponent<NoiseEmitterComponent>();
    test::ReflectedFieldRead::write( *pNoise, "_radiusPerSpeed", 3.0f );
    test::ReflectedFieldRead::write( *pNoise, "_silentSpeed", 1.5f );

    const auto stride = [pNoise]()
    {
        for ( int32 step = 0; step < 30; ++step )
        {
            NoiseEmitterComponentTestAccess::stepOnce( *pNoise );
        }
    };
    stride();
    pScene->setLocalPosition( float3{ 0.2f, 0.0f, 0.0f } );
    stride();
    SW_EXPECT_EQUAL( 0, test::ReflectedFieldRead::read<int32>( *pNoise, "_emitCount" ) );
    pScene->setLocalPosition( float3{ 3.2f, 0.0f, 0.0f } );
    stride();
    SW_EXPECT_EQUAL( 1, test::ReflectedFieldRead::read<int32>( *pNoise, "_emitCount" ) );
}

/** @brief [SurvivalRulesTest] 구급함은 쓴 몸에 행동을 걸고, 수치가 다 떨어진 감염자만 감염체로 일어나 팀을 옮긴다 */
SW_TEST_CASE( SurvivalRulesTest, UntreatedBodyTurnsAndTreatedStaysHuman )
{
    NeedCatalog catalog{};
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kWoundXML, "TurnTest" ) );
    GameObjectManager manager;
    GameObject*       pBody = manager.createGameObject( hashed_string( "Patient" ) );
    (void)pBody->addComponent<SceneComponent>();
    AIStimulusSourceComponent* pStimulus = pBody->addComponent<AIStimulusSourceComponent>();
    NeedsComponent*            pNeeds    = pBody->addComponent<NeedsComponent>();
    pNeeds->setCatalog( SharedAssetRefTestAccess::borrow( &catalog ) );
    InfectedComponent* pThreat = pBody->addComponent<InfectedComponent>();
    test::ReflectedFieldRead::write( *pThreat, "_turnNeed", hashed_string( "wound" ) );
    test::ReflectedFieldRead::write( *pThreat, "_frameTime", 1.0f );

    GameObject*           pShelf   = manager.createGameObject( hashed_string( "Shelf" ) );
    NeedStationComponent* pStation = pShelf->addComponent<NeedStationComponent>();
    (void)NeedStationComponentTestAccess::addOffer( *pStation, "bandage" );

    for ( int32 bite = 0; bite < 3; ++bite )
    {
        SW_REQUIRE_TRUE( pNeeds->applyAction( hashed_string( "bitten" ) ) );
    }
    SW_EXPECT_TRUE( NeedStationComponentTestAccess::applyTo( *pStation, *pBody ) );
    pThreat->update( manager );
    SW_EXPECT_TRUE( pThreat->isDormant() );
    SW_EXPECT_EQUAL( 0, static_cast<int32>( pStimulus->getTeam() ) );

    for ( int32 bite = 0; bite < 4; ++bite )
    {
        SW_REQUIRE_TRUE( pNeeds->applyAction( hashed_string( "bitten" ) ) );
    }
    pThreat->update( manager );
    SW_EXPECT_FALSE( pThreat->isDormant() );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( pStimulus->getTeam() ) );
}

/** @brief [SurvivalRulesTest] 잡혀 재시도 연출 중인 몸은 보여도 쫓지 않는다 — 되돌린 추격자가 제자리에 남는다 */
SW_TEST_CASE( SurvivalRulesTest, ThreatDoesNotChaseACaughtBody )
{
    GameObjectManager manager;
    GameObject*       pVictim = manager.createGameObject( hashed_string( "Survivor" ) );
    SceneComponent*   pBody   = pVictim->addComponent<SceneComponent>();
    pBody->setLocalPosition( float3{ 0.0f, 0.0f, 6.0f } ); // 위협이 보는 +z
    (void)pVictim->addComponent<AIStimulusSourceComponent>();
    CheckpointRetryComponent* pRetry = pVictim->addComponent<CheckpointRetryComponent>();
    test::ReflectedFieldRead::write( *pRetry, "_deathDuration", Duration::fromSeconds( 10.0 ) );

    GameObject*     pThreatObject = manager.createGameObject( hashed_string( "Chaser" ) );
    SceneComponent* pScene        = pThreatObject->addComponent<SceneComponent>();
    (void)pThreatObject->addComponent<InfectedComponent>();
    manager.beginPlay();

    pRetry->retry();
    manager.update( GameSeconds{ 0.25f } );
    manager.update( GameSeconds{ 0.25f } );
    SW_EXPECT_NEAR( 0.0f, pScene->getWorldPosition()._z, kSurvivalTolerance );

    // 연출이 끝나면 다시 쫓는다(위의 판정이 감각 실패가 아님을 보인다).
    test::ReflectedFieldRead::write( *pRetry, "_deathLeft", 0.0f );
    manager.update( GameSeconds{ 0.25f } );
    manager.update( GameSeconds{ 0.25f } );
    SW_EXPECT_TRUE( pScene->getWorldPosition()._z > 0.0f );
}

/** @brief [SurvivalRulesTest] 습격은 생존자가 보지 않는 고리 위 자리에 선다 */
SW_TEST_CASE( SurvivalRulesTest, HordeSpawnsOutOfView )
{
    GameObjectManager manager;
    GameObject*       pShelter = manager.createGameObject( hashed_string( "Shelter" ) );
    (void)pShelter->addComponent<SceneComponent>();
    HordeSpawnerComponent* pSpawner = pShelter->addComponent<HordeSpawnerComponent>();
    test::ReflectedFieldRead::write( *pSpawner, "_spawnRadius", 10.0f );

    GameObject* pWatcher = manager.createGameObject( hashed_string( "Watcher" ) );
    (void)pWatcher->addComponent<SceneComponent>(); // 원점에서 +z 를 본다
    (void)pWatcher->addComponent<NeedsComponent>();

    for ( int32 index = 0; index < 20; ++index )
    {
        const optional<float3> point = HordeSpawnerComponentTestAccess::findSpawnPoint( *pSpawner, manager, index );
        SW_REQUIRE_TRUE( point.has_value() );
        SW_EXPECT_NEAR( 10.0f, point->getLength(), kSurvivalTolerance );
        SW_EXPECT_FALSE( InfectedComponent::isFacing( float3{}, float3{ 0.0f, 0.0f, 1.0f }, *point, Radians::fromDegrees( 70.0f ) ) );
    }
}

/** @brief [SurvivalRulesTest] 근접 공격은 손이 닿는 가장 가까운 산 감염체를 맞히고, 다리 차기는 기어 오게 만들며, 쓰러뜨린 수를 센다 */
SW_TEST_CASE( SurvivalRulesTest, MeleeHitsTheNearestThreatInReach )
{
    GameObjectManager manager;
    const auto        makeAt = [&manager]( const utf8* pName, float32 z ) -> GameObject*
    {
        GameObject*     pObject = manager.createGameObject( hashed_string( pName ) );
        SceneComponent* pScene  = pObject->addComponent<SceneComponent>();
        pScene->setLocalPosition( float3{ 0.0f, 0.0f, z } );
        return pObject;
    };
    SurvivorMeleeComponent* pMelee = makeAt( "Survivor", 0.0f )->addComponent<SurvivorMeleeComponent>();
    InfectedComponent*        pNear  = makeAt( "Near", 1.0f )->addComponent<InfectedComponent>();
    InfectedComponent*        pFar   = makeAt( "Far", 5.0f )->addComponent<InfectedComponent>();
    test::ReflectedFieldRead::write( *pNear, "_legHealth", 40.0f );

    SW_EXPECT_TRUE( SurvivorMeleeComponentTestAccess::strike( *pMelee, manager, true ) );
    SW_EXPECT_TRUE( InfectedComponentTestAccess::isCrawling( *pNear ) );
    SW_EXPECT_FALSE( SurvivorMeleeComponentTestAccess::strike( *pMelee, manager, false ) ); // 다음 공격까지의 시간
    for ( int32 hit = 0; hit < 2; ++hit )
    {
        test::ReflectedFieldRead::write( *pMelee, "_cooldownLeft", 0.0f );
        SW_EXPECT_TRUE( SurvivorMeleeComponentTestAccess::strike( *pMelee, manager, false ) );
    }
    SW_EXPECT_TRUE( pNear->isDead() );
    SW_EXPECT_EQUAL( 1, test::ReflectedFieldRead::read<int32>( *pMelee, "_killCount" ) );
    test::ReflectedFieldRead::write( *pMelee, "_cooldownLeft", 0.0f );
    SW_EXPECT_FALSE( pMelee->canStrike() ); // 남은 것은 손이 닿지 않는다
    SW_EXPECT_FALSE( SurvivorMeleeComponentTestAccess::strike( *pMelee, manager, false ) );
    SW_EXPECT_FALSE( pFar->isDead() );
}

/** @brief [SurvivalRulesTest] 물결을 다 쓰러뜨리면 다음 물결로 넘어가고 마지막 물결 뒤에 끝나며, 생존자가 쓰러지면 진 판을 세고 감염체를 치운 뒤 시작 자리에서 처음부터 한다 */
SW_TEST_CASE( SurvivalRulesTest, HordeWavesAdvanceAndRestartWhenDown )
{
    NeedCatalog catalog{};
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<NeedCatalog>
  <Need id="health" max="100"/>
  <Action id="maul"><Change need="health" amount="-100"/></Action>
  <Action id="recover"><Change need="health" amount="100"/></Action>
</NeedCatalog>)",
                                                 "WaveTest" ) );
    GameObjectManager manager;
    GameObject*       pShelter = manager.createGameObject( hashed_string( "Shelter" ) );
    (void)pShelter->addComponent<SceneComponent>();
    HordeSpawnerComponent* pSpawner = pShelter->addComponent<HordeSpawnerComponent>();
    test::ReflectedFieldRead::write( *pSpawner, "_count", 0 ); // 세우지 않고 물결만 넘긴다
    test::ReflectedFieldRead::write( *pSpawner, "_bNightOnly", false );
    test::ReflectedFieldRead::write( *pSpawner, "_waveCount", 2 );
    test::ReflectedFieldRead::write( *pSpawner, "_downNeed", hashed_string( "health" ) );
    test::ReflectedFieldRead::write( *pSpawner, "_recoverAction", hashed_string( "recover" ) );

    GameObject* pSurvivor = manager.createGameObject( hashed_string( "Survivor" ) );
    SceneComponent* pBody  = pSurvivor->addComponent<SceneComponent>();
    NeedsComponent* pNeeds = pSurvivor->addComponent<NeedsComponent>();
    pNeeds->setCatalog( SharedAssetRefTestAccess::borrow( &catalog ) );
    pSurvivor->addComponent<CheckpointRetryComponent>()->setCheckpoint();
    GameObject* pEnemy = manager.createGameObject( hashed_string( "Enemy" ) );
    (void)pEnemy->addComponent<SceneComponent>();
    InfectedComponent* pThreat = pEnemy->addComponent<InfectedComponent>();

    using Update = test::ReflectedMethod<void( GameObjectManager& )>;
    Update::call( *pSpawner, "update", manager );
    SW_EXPECT_EQUAL( 1, pSpawner->getWave() ); // 산 감염체가 있으면 넘어가지 않는다
    pThreat->damage( manager, 100.0f, 0.0f );
    Update::call( *pSpawner, "update", manager );
    SW_EXPECT_EQUAL( 2, pSpawner->getWave() );
    Update::call( *pSpawner, "update", manager );
    SW_EXPECT_TRUE( pSpawner->isCleared() );
    SW_EXPECT_EQUAL( 0, test::ReflectedFieldRead::read<int32>( *pSpawner, "_lossCount" ) );

    pBody->setWorldPosition( float3{ 0.0f, 0.0f, 3.0f } );
    SW_REQUIRE_TRUE( pNeeds->applyAction( hashed_string( "maul" ) ) );
    Update::call( *pSpawner, "update", manager );
    SW_EXPECT_EQUAL( 1, pSpawner->getWave() );
    SW_EXPECT_FALSE( pSpawner->isCleared() );
    SW_EXPECT_EQUAL( 1, test::ReflectedFieldRead::read<int32>( *pSpawner, "_lossCount" ) );
    SW_EXPECT_NEAR( 0.0f, pBody->getWorldPosition()._z, kSurvivalTolerance );
    SW_EXPECT_NEAR( 1.0f, pNeeds->getRatio( hashed_string( "health" ) ), kSurvivalTolerance );
}

SW_TEST_FILE_END()
