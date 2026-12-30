// TamingTest — 테이밍의 거절 차례 · 확률 · 카탈로그 읽기, 등록된 자극 원천의 팀 옮기기, 조종자의 주인 바꾸기(nogpu).
#include "pch.h"

#include "Core/Event/EventDispatcherSubsystem.h"
#include "Core/String/fixed_string.h"

#include "Engine/Gameplay/Time/RewindComponent.h"
#include "Engine/Gameplay/Time/TimeClockComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"

#include "Game/Framework/Runtime/Base/Flow/GameEventUtil.h"
#include "Game/Framework/Runtime/Character/AI/AIStimulusSourceComponent.h"
#include "Game/Framework/Runtime/Character/Control/Controller/FollowOwnerAIControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityEventData.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/CharacterGrowthComponent.h"
#include "Game/Framework/Runtime/Gameplay/Taming/TameableComponent.h"
#include "Game/Framework/Runtime/Gameplay/Taming/TamingCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Taming/TamingRosterComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleSeatComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Vehicle/VehicleSeatComponentTestAccess.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestTaming )

using namespace sw;

namespace
{
    /** @struct TamingRosterComponentTestAccess @brief `TamingRosterComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TamingRosterComponentTestAccess
    {
        static constexpr const utf8* kTakeBackStored = "takeBackStored";

        static bool takeBackStored( TamingRosterComponent& self, uint64 receipt, const hashed_string& speciesID ) { return test::ReflectedMethod<bool( uint64, const hashed_string& )>::call( self, kTakeBackStored, receipt, speciesID ); }
    };

    /** @struct TameableComponentTestAccess @brief `TameableComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TameableComponentTestAccess
    {
        static constexpr const utf8* kRestoreTamed = "restoreTamed";

        static void restoreTamed( TameableComponent& self, const GameObjectHandle& owner, const TamedCreatureRecord& record ) { test::ReflectedMethod<void( const GameObjectHandle&, const TamedCreatureRecord& )>::call( self, kRestoreTamed, owner, record ); }

        static constexpr const utf8* kLastResultField = "_lastResult";
        static constexpr const utf8* kAffinityField = "_affinity";
        static constexpr const utf8* kControllerField = "_controller";
        static constexpr const utf8* kLoyaltyField = "_loyalty";

        static string describeLastResult( const TameableComponent& self ) { return string( EnumNameCache::getEnumName( test::ReflectedFieldRead::readReference<TamingResult>( self, kLastResultField ) ) ); }
        static int32 getAffinity( const TameableComponent& self ) { return test::ReflectedFieldRead::read<int32>( self, kAffinityField ); }
        static int32 getDrivenValue( const TameableComponent& self )
        {
            const GameObjectManager* const   pManager = self.findManager();
            const PawnComponent* const       pPawn    = self.getOwner().getComponent<PawnComponent>();
            const ControllerComponent* const pCurrent = pManager != nullptr && pPawn != nullptr && pPawn->isPossessed() ? pManager->resolveComponent( pPawn->getController() ) : nullptr;
            return pCurrent != nullptr && pCurrent->getOwner().getHandle() == test::ReflectedFieldRead::readReference<GameObjectHandle>( self, kControllerField ) ? 1 : 0;
        }
        static int32 getLoyalty( const TameableComponent& self ) { return test::ReflectedFieldRead::read<int32>( self, kLoyaltyField ); }
    };

    struct TamingTestUtil
    {
        static constexpr const utf8* kCatalogText =
            "<Taming><Species id=\"wolf\" creaturePrefab=\"dev/editor/prefabs/gameplay/taming_wolf.prefab.xml\" controllerPrefab=\"common/prefabs/taming/tamed_controller.prefab.xml\" "
            "food=\"taming_meat\" tool=\"taming_rope\" maxHealthRatio=\"0.5\" baseChance=\"0.25\" chancePerAffinity=\"0.01\"/></Taming>";

        static TamedCreatureRecord makeRecord( int32 affinity, int32 loyalty )
        {
            TamedCreatureRecord record;
            record._affinity = affinity;
            record._loyalty  = loyalty;
            return record;
        }

        /** @brief @p ownTeam 이 아닌 팀의 원천 수입니다(원점 둘레). */
        static size_t countStimuli( const GameObjectManager& manager, uint8 ownTeam )
        {
            vector<AIStimulus> listStimulus;
            vector<Component*> listKey;
            AIStimulusSourceComponent::collectStimuli( manager, ownTeam, float3{}, 5.0f, 1.0f, listStimulus, listKey );
            size_t count = 0;
            for ( const AIStimulus& stimulus : listStimulus )
            {
                count += stimulus.getType() == AIStimulusType::Sight ? 1u : 0u;
            }
            return count;
        }
    };
    using Util = TamingTestUtil;
} // namespace

/** @brief [TamingTest] 거절은 쓰러짐 · 체력 · 도구 · 먹이 차례이고, 확률은 호감만큼 올라 1 에서 멈춘다 */
SW_TEST_CASE( TamingTest, RejectionOrderAndChance )
{
    TamingCatalog catalog;
    SW_EXPECT_TRUE( catalog.loadFromDetachedText( Util::kCatalogText, "test" ) );
    const TamingSpeciesDef* pSpecies = catalog.findSpecies( hashed_string( "wolf" ) );
    SW_EXPECT_TRUE( pSpecies != nullptr );
    if ( pSpecies == nullptr )
        return;

    SW_EXPECT_TRUE( pSpecies->findRejection( 0.0f, 9.0f, false, false ) == TamingResult::Dead );
    SW_EXPECT_TRUE( pSpecies->findRejection( 0.8f, 1.0f, false, false ) == TamingResult::TooHealthy );
    SW_EXPECT_TRUE( pSpecies->findRejection( 0.5f, 1.0f, false, false ) == TamingResult::NoTool );
    SW_EXPECT_TRUE( pSpecies->findRejection( 0.5f, 1.0f, true, false ) == TamingResult::NoFood );
    SW_EXPECT_FALSE( pSpecies->findRejection( 0.5f, 1.0f, true, true ).has_value() );
    SW_EXPECT_TRUE( pSpecies->findRejection( 0.5f, 4.5f, true, true ) == TamingResult::TooFar ); // reach 기본 4 m

    SW_EXPECT_TRUE( pSpecies->computeChance( 0 ) == 0.25f );
    SW_EXPECT_TRUE( pSpecies->computeChance( 50 ) == 0.75f );
    SW_EXPECT_TRUE( pSpecies->computeChance( 100 ) == 1.0f );
}

/** @brief [TamingTest] 진화 분기를 읽고(재료 분기는 저절로 진화하지 않는다), 길든 생물에게 없는 조건(시간대)은 로드 실패다 */
SW_TEST_CASE( TamingTest, CatalogReadsEvolutionAndRefusesTime )
{
    TamingCatalog catalog;
    SW_EXPECT_TRUE( catalog.loadFromDetachedText(
        "<Taming><Species id=\"wolf\" creaturePrefab=\"dev/editor/prefabs/gameplay/taming_wolf.prefab.xml\" controllerPrefab=\"common/prefabs/taming/tamed_controller.prefab.xml\" food=\"taming_meat\">"
        "<Evolve to=\"wolf\" friendship=\"25\" material=\"taming_meat\" revertible=\"true\"/></Species></Taming>",
        "test" ) );
    const TamingSpeciesDef* pSpecies = catalog.findSpecies( hashed_string( "wolf" ) );
    SW_EXPECT_TRUE( pSpecies != nullptr && pSpecies->_listEvolution.size() == 1 );
    SW_EXPECT_TRUE( pSpecies != nullptr && pSpecies->findEvolution( 1, 100 ) == nullptr );

    SW_EXPECT_LOG( "TamingCatalog.EvolutionConditionUnsupported" );
    TamingCatalog refused;
    SW_EXPECT_FALSE( refused.loadFromDetachedText(
        "<Taming><Species id=\"wolf\" creaturePrefab=\"dev/editor/prefabs/gameplay/taming_wolf.prefab.xml\" controllerPrefab=\"common/prefabs/taming/tamed_controller.prefab.xml\" food=\"taming_meat\">"
        "<Evolve to=\"wolf\" time=\"Night\"/></Species></Taming>",
        "test" ) );
}

/** @brief [TamingTest] 등록된 자극 원천의 팀을 바꾸면 색인의 층도 옮겨, 새 팀의 감각에서 빠진다 */
SW_TEST_CASE( TamingTest, TeamChangeMovesRegisteredStimulus )
{
    GameObjectManager manager;
    GameObject* const pObject = manager.createGameObject( hashed_string( "Creature" ) );
    pObject->addComponent<SceneComponent>();
    AIStimulusSourceComponent* const pSource = pObject->addComponent<AIStimulusSourceComponent>();
    manager.beginPlay();
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_TRUE( Util::countStimuli( manager, 0 ) == 0 ); // 자기 팀(0)은 고르지 않는다
    SW_EXPECT_TRUE( Util::countStimuli( manager, 2 ) == 1 );

    pSource->setTeam( 2 );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_TRUE( Util::countStimuli( manager, 0 ) == 1 );
    SW_EXPECT_TRUE( Util::countStimuli( manager, 2 ) == 0 );
}

/** @brief [TamingTest] 시작한 뒤 주인을 바꾸면 휘파람이 새 주인에게만 닿는다 */
SW_TEST_CASE( TamingTest, OwnerChangeMovesFollowIndex )
{
    GameObjectManager                       manager;
    const GameObjectHandle                  ownerA    = manager.createGameObject( hashed_string( "A" ) )->getHandle();
    const GameObjectHandle                  ownerB    = manager.createGameObject( hashed_string( "B" ) )->getHandle();
    FollowOwnerAIControllerComponent* const pFollower = manager.createGameObject( hashed_string( "Follower" ) )->addComponent<FollowOwnerAIControllerComponent>();
    manager.beginPlay();

    pFollower->setOwnerObject( ownerA );
    SW_EXPECT_TRUE( FollowOwnerAIControllerComponent::recallFollowers( manager, ownerA ) == 1 );
    pFollower->setOwnerObject( ownerB );
    SW_EXPECT_TRUE( FollowOwnerAIControllerComponent::recallFollowers( manager, ownerA ) == 0 );
    SW_EXPECT_TRUE( FollowOwnerAIControllerComponent::recallFollowers( manager, ownerB ) == 1 );
}

/** @brief [TamingTest] 길들지 않은 생물은 명령을 듣지 않는다 */
SW_TEST_CASE( TamingTest, WildCreatureRefusesOrder )
{
    GameObjectManager        manager;
    GameObject* const        pOwner    = manager.createGameObject( hashed_string( "Owner" ) );
    TameableComponent* const pTameable = manager.createGameObject( hashed_string( "Wolf" ) )->addComponent<TameableComponent>();
    SW_EXPECT_FALSE( pTameable->cycleOrder( *pOwner ) );
    SW_EXPECT_TRUE( pTameable->getOrder() == PartyOrder::Attack );
}

/** @brief [TamingTest] 다시 세운 생물은 어트리뷰트 · 성장이 열리기 전에도 기록의 체력 비율 · 레벨 · 경험치를 그대로 담는다 */
SW_TEST_CASE( TamingTest, RestoredCreatureKeepsRecordBeforeFirstTick )
{
    GameObjectManager        manager;
    const GameObjectHandle   owner     = manager.createGameObject( hashed_string( "Owner" ) )->getHandle();
    TameableComponent* const pTameable = manager.createGameObject( hashed_string( "Creature" ) )->addComponent<TameableComponent>();
    TamedCreatureRecord      record    = Util::makeRecord( 25, 60 );
    record._healthRatio                = 0.5f;
    record._level                      = 3;
    record._experience                 = 120;
    TameableComponentTestAccess::restoreTamed( *pTameable, owner, record );

    SW_REQUIRE_TRUE( pTameable->findHealthRatio().has_value() );
    SW_EXPECT_TRUE( *pTameable->findHealthRatio() == 0.5f );
    const TamedCreatureRecord stored = pTameable->makeRecord( *pTameable->findHealthRatio() );
    SW_EXPECT_TRUE( stored._level == 3 );
    SW_EXPECT_TRUE( stored._experience == 120 );
}

/** @brief [TamingTest] 길든 생물의 피해가 적을 쓰러뜨리면 종의 처치 경험치를 쌓고, 남의 처치와 쓰러뜨리지 못한 피해는 주지 않는다 */
SW_TEST_CASE( TamingTest, OwnKillGrantsExperience )
{
    EventDispatcherSubsystem dispatcher;
    SubsystemCollection      scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed<EventDispatcherSubsystem>( &dispatcher ) );
    game::ScopedGameScope scopedScope( scope );

    GameObjectManager        manager;
    GameObject* const        pOwner    = manager.createGameObject( hashed_string( "Owner" ) );
    GameObject* const        pCreature = manager.createGameObject( hashed_string( "Creature" ) );
    TameableComponent* const pTameable = pCreature->addComponent<TameableComponent>();
    SW_REQUIRE_TRUE( test::ReflectedFieldRead::edit<AssetRef<TamingCatalog>>( *pTameable, "_catalogPath" ).assign( "dev/editor/definitions/gameplay/taming_demo.taming.xml" ) );
    test::ReflectedFieldRead::edit<hashed_string>( *pTameable, "_speciesID" ) = hashed_string( "cub" );
    TameableComponentTestAccess::restoreTamed( *pTameable, pOwner->getHandle(), Util::makeRecord( 0, 50 ) );

    DamageAppliedEvent event;
    event._instigator = pCreature->getHandle();
    GameEventUtil::send( event ); // 쓰러뜨리지 못한 피해
    event._bKilled    = SW_TRUE;
    event._instigator = pOwner->getHandle();
    GameEventUtil::send( event ); // 남의 처치
    SW_EXPECT_TRUE( pTameable->makeRecord( 1.0f )._experience == 0 );
    event._instigator = pCreature->getHandle();
    GameEventUtil::send( event );
    SW_EXPECT_TRUE( pTameable->makeRecord( 1.0f )._experience == 50 );
}

/** @brief [TamingTest] 상태를 정하지 않는 월드(서버의 사본)는 길들이기 · 먹이 · 명령 · 보관을 판정하지 않고 값이 그대로다 */
SW_TEST_CASE( TamingTest, WorldWithoutAuthorityDoesNotJudge )
{
    GameObjectManager            manager;
    GameObject* const            pOwner    = manager.createGameObject( hashed_string( "Owner" ) );
    GameObject* const            pCreature = manager.createGameObject( hashed_string( "Creature" ) );
    TameableComponent* const     pTameable = pCreature->addComponent<TameableComponent>();
    TamingRosterComponent* const pRoster   = pOwner->addComponent<TamingRosterComponent>();
    TameableComponentTestAccess::restoreTamed( *pTameable, pOwner->getHandle(), Util::makeRecord( 10, 50 ) );
    manager.getSubsystem<SceneNetContextSubsystem>().markServerWorld();

    SW_EXPECT_FALSE( pTameable->tame( *pOwner ) );
    SW_EXPECT_FALSE( pTameable->feed( *pOwner ) );
    SW_EXPECT_TRUE( TameableComponentTestAccess::describeLastResult( *pTameable ) == "NotAuthorized" );
    SW_EXPECT_FALSE( pTameable->cycleOrder( *pOwner ) );
    SW_EXPECT_FALSE( pRoster->store( *pCreature ) );
    SW_EXPECT_TRUE( pTameable->getOrder() == PartyOrder::Attack );
    SW_EXPECT_TRUE( TameableComponentTestAccess::getLoyalty( *pTameable ) == 50 );
    SW_EXPECT_TRUE( pRoster->getStoredCount() == 0 );
}

/** @brief [TamingTest] 접속한 클라이언트의 사본은 서버가 보낸 길든 상태 · 성장을 그대로 보이고, 같은 상태를 거듭 받아도 경험치가 늘지 않으며 조종자를 세우지 않는다 */
SW_TEST_CASE( TamingTest, ReplicatedCopyShowsTheServerState )
{
    SW_EXPECT_LOG( "CharacterGrowthComponent.NoAbilitySystem" ); // 레벨 · 경험치만 본다(성장이 거는 능력은 없다)
    GameObjectManager               manager;
    const GameObjectHandle          owner     = manager.createGameObject( hashed_string( "Owner" ) )->getHandle();
    GameObject* const               pCreature = manager.createGameObject( hashed_string( "Creature" ) );
    CharacterGrowthComponent* const pGrowth   = pCreature->addComponent<CharacterGrowthComponent>();
    TameableComponent* const        pTameable = pCreature->addComponent<TameableComponent>();
    manager.getSubsystem<SceneNetContextSubsystem>().markServerWorld();
    manager.beginPlay();

    TamedCreatureRecord record = Util::makeRecord( 10, 60 );
    record._order              = PartyOrder::Wait;
    record._healthRatio        = 0.5f;
    record._experience         = 100;
    for ( int32 frame = 0; frame < 3; ++frame )
    {
        pTameable->applyReplicated( owner, record, true );
        manager.update( GameSeconds{ 1.0f / 60.0f } );
    }
    SW_EXPECT_TRUE( pTameable->isTamed() && pTameable->getTamer() == owner );
    SW_EXPECT_EQUAL( 10, TameableComponentTestAccess::getAffinity( *pTameable ) );
    SW_EXPECT_EQUAL( 60, TameableComponentTestAccess::getLoyalty( *pTameable ) );
    SW_EXPECT_TRUE( pTameable->getOrder() == PartyOrder::Wait );
    SW_EXPECT_TRUE( pTameable->findHealthRatio() == 0.5f );
    SW_EXPECT_TRUE( pTameable->makeRecord( 1.0f )._experience == 100 );
    SW_EXPECT_EQUAL( 2, pGrowth->getLevel() );
    SW_EXPECT_EQUAL( 0, TameableComponentTestAccess::getDrivenValue( *pTameable ) );

    record._experience = 130; // 늘어난 30 만 더한다
    pTameable->applyReplicated( GameObjectHandle{}, record, true ); // 주인이 관심 영역 밖이어도 길든 것은 안다
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_TRUE( pTameable->isTamed() && pTameable->getTamer().isValid() == false );
    SW_EXPECT_TRUE( pTameable->makeRecord( 1.0f )._experience == 130 );
}

/** @brief [TamingTest] 결함: 길든 생물이 사라져도 그 생물을 쥐려고 세운 조종자 오브젝트가 씬에 남았다 */
SW_TEST_CASE( TamingTest, ControllerGoesWithTheCreature )
{
    GameObjectManager manager;
    GameObject* const pController = manager.createGameObject( hashed_string( "TamedController" ) );
    pController->addComponent<FollowOwnerAIControllerComponent>();
    GameObject* const        pCreature = manager.createGameObject( hashed_string( "Creature" ) );
    TameableComponent* const pTameable = pCreature->addComponent<TameableComponent>();
    manager.beginPlay();
    const GameObjectHandle controller                                         = pController->getHandle();
    test::ReflectedFieldRead::edit<GameObjectHandle>( *pTameable, "_controller" ) = controller;

    manager.destroyGameObject( pCreature );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_NULL( manager.resolveGameObject( controller ) );
}

/** @brief [TamingTest] 주인이 아니면 먹이 · 명령을 할 수 없다 */
SW_TEST_CASE( TamingTest, OnlyOwnerFeedsAndOrders )
{
    GameObjectManager        manager;
    GameObject* const        pOwner    = manager.createGameObject( hashed_string( "Owner" ) );
    GameObject* const        pStranger = manager.createGameObject( hashed_string( "Stranger" ) );
    TameableComponent* const pTameable = manager.createGameObject( hashed_string( "Creature" ) )->addComponent<TameableComponent>();
    TameableComponentTestAccess::restoreTamed( *pTameable, pOwner->getHandle(), Util::makeRecord( 0, 50 ) );

    SW_EXPECT_FALSE( pTameable->feed( *pStranger ) );
    SW_EXPECT_TRUE( TameableComponentTestAccess::describeLastResult( *pTameable ) == "NotTamed" );
    SW_EXPECT_FALSE( pTameable->cycleOrder( *pStranger ) );
    SW_EXPECT_TRUE( pTameable->getOrder() == PartyOrder::Attack );
}

/** @brief [TamingTest] 진화 분기는 레벨 · 친밀도를 모두 채운 첫 줄이고, 모르는 대상 종 · 받지 않는 조건은 카탈로그 읽기가 진다 */
SW_TEST_CASE( TamingTest, EvolutionSelectionAndRejectedData )
{
    const auto makeText = []( const utf8* pEvolve )
    {
        static constexpr const utf8* kPrefabs = "creaturePrefab=\"dev/editor/prefabs/gameplay/taming_wolf.prefab.xml\" controllerPrefab=\"common/prefabs/taming/tamed_controller.prefab.xml\" food=\"taming_meat\"";
        fixed_string<1024> text;
        (void)formatstring( text, "<Taming><Species id=\"cub\" %#>%#</Species><Species id=\"grown\" %#/></Taming>", kPrefabs, pEvolve, kPrefabs );
        return text;
    };

    TamingCatalog catalog;
    SW_EXPECT_TRUE( catalog.loadFromDetachedText( makeText( "<Evolve to=\"grown\" level=\"2\" friendship=\"60\"/>" ).c_str(), "test" ) );
    const TamingSpeciesDef* pYoung = catalog.findSpecies( hashed_string( "cub" ) );
    SW_EXPECT_TRUE( pYoung != nullptr );
    if ( pYoung == nullptr )
        return;
    SW_EXPECT_TRUE( pYoung->findEvolution( 1, 100 ) == nullptr );
    SW_EXPECT_TRUE( pYoung->findEvolution( 2, 59 ) == nullptr );
    SW_EXPECT_TRUE( pYoung->findEvolution( 2, 60 ) != nullptr );

    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    TamingCatalog unknown;
    SW_EXPECT_FALSE( unknown.loadFromDetachedText( makeText( "<Evolve to=\"dragon\" level=\"2\"/>" ).c_str(), "test" ) );
    SW_EXPECT_LOG( "TamingCatalog.EvolutionConditionUnsupported" );
    TamingCatalog unsupported;
    SW_EXPECT_FALSE( unsupported.loadFromDetachedText( makeText( "<Evolve to=\"grown\" trade=\"true\"/>" ).c_str(), "test" ) );
}

/** @brief [TamingTest] 야생 생물의 좌석에는 아무도 못 앉고, 길든 뒤에는 주인만 앉는다 */
SW_TEST_CASE( TamingTest, SeatsBelongToTheOwner )
{
    GameObjectManager           manager;
    const GameObjectHandle      owner     = manager.createGameObject( hashed_string( "Owner" ) )->getHandle();
    const GameObjectHandle      stranger  = manager.createGameObject( hashed_string( "Stranger" ) )->getHandle();
    GameObject* const           pCreature = manager.createGameObject( hashed_string( "Creature" ) );
    VehicleSeatComponent* const pSeat     = pCreature->addComponent<VehicleSeatComponent>();
    TameableComponent* const    pTameable = pCreature->addComponent<TameableComponent>();
    manager.beginPlay();
    SW_EXPECT_FALSE( VehicleSeatComponentTestAccess::allowsRider( *pSeat, owner ) );

    TameableComponentTestAccess::restoreTamed( *pTameable, owner, Util::makeRecord( 0, 50 ) );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_TRUE( VehicleSeatComponentTestAccess::allowsRider( *pSeat, owner ) );
    SW_EXPECT_FALSE( VehicleSeatComponentTestAccess::allowsRider( *pSeat, stranger ) );
}

/** @brief [TamingTest] 되감기가 보관한 생물을 되살리면 기록은 한 번만 빠지고, 소환했거나 진화시킨 기록은 거절한다 */
SW_TEST_CASE( TamingTest, RewoundStoreTakesTheRecordBackOnce )
{
    GameObjectManager            manager;
    TamingRosterComponent* const pRoster = manager.createGameObject( hashed_string( "Owner" ) )->addComponent<TamingRosterComponent>();
    TamedCreatureRecord          record  = Util::makeRecord( 10, 50 );
    record._speciesID                    = hashed_string( "wolf" );
    record._receipt                      = 7;
    test::ReflectedFieldRead::edit<vector<TamedCreatureRecord>>( *pRoster, "_listRecord" ).push_back( record );

    SW_EXPECT_FALSE( TamingRosterComponentTestAccess::takeBackStored( *pRoster, 7, hashed_string( "dire_wolf" ) ) ); // 진화시켰다
    SW_EXPECT_FALSE( TamingRosterComponentTestAccess::takeBackStored( *pRoster, 8, hashed_string( "wolf" ) ) );
    SW_EXPECT_TRUE( pRoster->getStoredCount() == 1 );
    SW_EXPECT_TRUE( TamingRosterComponentTestAccess::takeBackStored( *pRoster, 7, hashed_string( "wolf" ) ) );
    SW_EXPECT_TRUE( pRoster->getStoredCount() == 0 );
    SW_EXPECT_FALSE( TamingRosterComponentTestAccess::takeBackStored( *pRoster, 7, hashed_string( "wolf" ) ) ); // 소환해 이미 없다
}

/** @brief [TamingTest] 보관해 지운 생물을 되감으면 기록이 빠져 생물은 하나뿐이고, 그 기록을 이미 썼으면 되살리지 않는다 */
SW_TEST_CASE( TamingTest, RewoundStoreRevivesTheCreatureOrStaysGone )
{
    static constexpr const utf8* kCatalogID = "dev/editor/definitions/gameplay/taming_demo.taming.xml";
    for ( const bool bUsedBeforeRewind : { false, true } )
    {
        GameObjectManager            manager;
        GameObject* const            pOwner    = manager.createGameObject( hashed_string( "Owner" ) );
        TamingRosterComponent* const pRoster   = pOwner->addComponent<TamingRosterComponent>();
        GameObject* const            pCreature = manager.createGameObject( hashed_string( "Creature" ) );
        pCreature->addComponent<SceneComponent>();
        TimeClockComponent* const pClock    = pCreature->addComponent<TimeClockComponent>();
        TameableComponent* const  pTameable = pCreature->addComponent<TameableComponent>();
        pCreature->addComponent<RewindComponent>()->setUndoLifetime( true, false );
        SW_REQUIRE_TRUE( test::ReflectedFieldRead::edit<AssetRef<TamingCatalog>>( *pRoster, "_catalogPath" ).assign( kCatalogID ) );
        SW_REQUIRE_TRUE( test::ReflectedFieldRead::edit<AssetRef<TamingCatalog>>( *pTameable, "_catalogPath" ).assign( kCatalogID ) );
        test::ReflectedFieldRead::edit<hashed_string>( *pTameable, "_speciesID" ) = hashed_string( "wolf" );
        TamedCreatureRecord record                                                = Util::makeRecord( 10, 50 );
        record._healthRatio                                                       = 0.5f;
        TameableComponentTestAccess::restoreTamed( *pTameable, pOwner->getHandle(), record );
        const GameObjectHandle creature = pCreature->getHandle();
        manager.beginPlay();
        manager.update( GameSeconds{ 0.1f } );
        manager.update( GameSeconds{ 0.1f } );

        SW_REQUIRE_TRUE( pRoster->store( *pCreature ) );
        manager.update( GameSeconds{ 0.1f } );
        SW_EXPECT_EQUAL( 1, pRoster->getStoredCount() );
        SW_EXPECT_FALSE( pRoster->store( *pCreature ) ); // 되감기가 꺼 둔 생물을 다시 담지 않는다
        if ( bUsedBeforeRewind )
            SW_REQUIRE_TRUE( TamingRosterComponentTestAccess::takeBackStored( *pRoster, pCreature->getObjectID(), hashed_string( "wolf" ) ) );

        SW_EXPECT_TRUE( pClock->setTimeScale( -1.0f ) );
        manager.update( GameSeconds{ 0.3f } );
        manager.update( GameSeconds{ 0.1f } );
        SW_EXPECT_EQUAL( 0, pRoster->getStoredCount() );
        if ( bUsedBeforeRewind )
        {
            SW_EXPECT_NULL( manager.resolveGameObject( creature ) );
        }
        else
        {
            SW_REQUIRE_NOT_NULL( manager.resolveGameObject( creature ) );
            SW_EXPECT_FALSE( pCreature->isDestroyed() );
            SW_EXPECT_TRUE( pTameable->isTamed() && TameableComponentTestAccess::getLoyalty( *pTameable ) == 50 );
        }
    }
}

SW_TEST_FILE_END()
