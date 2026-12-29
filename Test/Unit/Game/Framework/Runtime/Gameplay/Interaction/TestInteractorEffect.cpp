// InteractorEffectTest — 진행 동안만의 시작 효과: 대상이 진행 중에 사라져도 취소가 시작 효과를 지운다. 복원 전 누름은 복원한 판에서 쓰지 않는다(nogpu).
#include "pch.h"

#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractionCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractorComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/SceneNetLinkTestBinding.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/AbilityCatalogTestAccess.h"

SW_TEST_FILE_BEGIN( TestInteractorEffect )

using namespace sw;

/** @brief [InteractorEffectTest] 누르고 있기 도중 대상이 파괴되면 상호작용이 취소되고 시작 효과(이동 금지)가 지워진다 — 대상의 정의를 다시 찾던 예전에는 영영 남았다 */
SW_TEST_CASE( InteractorEffectTest, StartEffectEndsWhenTheTargetIsDestroyed )
{
    GameObjectManager manager;
    AbilityCatalog    catalog;
    AbilityEffectDef  lock;
    lock._id             = hashed_string( "GE_Test_ChannelLock" );
    lock._durationPolicy = EffectDurationPolicy::Infinite;
    SW_REQUIRE_TRUE( AbilityCatalogTestAccess::addEffect( catalog, lock ) );

    GameObject& hero = *manager.createGameObject( hashed_string( "Hero" ) );
    (void)hero.addComponent<SceneComponent>();
    AbilitySystemComponent* pAbility = hero.addComponent<AbilitySystemComponent>();
    pAbility->setCatalog( &catalog );
    InteractorComponent* pInteractor = hero.addComponent<InteractorComponent>();

    GameObject* pChest = manager.createGameObject( hashed_string( "Chest" ) );
    pChest->addComponent<SceneComponent>()->setWorldPosition( float3{ 0.0f, 0.0f, 1.0f } );
    InteractionDef def;
    def._id              = hashed_string( "open" );
    def._maxDistance     = 5.0f;
    def._startEffect     = lock._id;
    def._bLineOfSight    = SW_FALSE;
    def._bEndStartEffect = SW_TRUE;
    InteractionStepDef step;
    step._mode     = InteractionInputMode::Hold;
    step._duration = Duration::fromSeconds( 10 );
    def._listStep.push_back( step );
    pChest->addComponent<InteractableComponent>()->setDefinition( def );
    manager.beginPlay();

    constexpr float32 kFrame = 1.0f / 60.0f;
    pInteractor->setInput( true );
    manager.update( GameSeconds{ kFrame } );
    SW_REQUIRE_TRUE( pInteractor->isInteracting() );
    SW_EXPECT_EQUAL( 1u, pAbility->getActiveEffectCount() );

    manager.destroyGameObject( pChest );
    manager.update( GameSeconds{ kFrame } );
    manager.update( GameSeconds{ kFrame } );
    SW_EXPECT_FALSE( pInteractor->isInteracting() );
    SW_EXPECT_EQUAL( 0u, pAbility->getActiveEffectCount() );
}

/** @brief [InteractorEffectTest] 누르고 있기 도중 쓰러지면 누른 채여도 상호작용이 취소되고, 쓰러진 동안 새로 시작하지 않는다 */
SW_TEST_CASE( InteractorEffectTest, DeathEndsTheInteraction )
{
    GameObjectManager manager;
    GameObject&       hero = *manager.createGameObject( hashed_string( "Hero" ) );
    (void)hero.addComponent<SceneComponent>();
    InteractorComponent* pInteractor = hero.addComponent<InteractorComponent>();
    GameObject*          pChest      = manager.createGameObject( hashed_string( "Chest" ) );
    pChest->addComponent<SceneComponent>()->setWorldPosition( float3{ 0.0f, 0.0f, 1.0f } );
    InteractionDef def;
    def._id           = hashed_string( "open" );
    def._maxDistance  = 5.0f;
    def._bLineOfSight = SW_FALSE;
    InteractionStepDef step;
    step._mode     = InteractionInputMode::Hold;
    step._duration = Duration::fromSeconds( 10 );
    def._listStep.push_back( step );
    pChest->addComponent<InteractableComponent>()->setDefinition( def );
    manager.beginPlay();

    constexpr float32 kFrame = 1.0f / 60.0f;
    pInteractor->setInput( true );
    manager.update( GameSeconds{ kFrame } );
    SW_REQUIRE_TRUE( pInteractor->isInteracting() );
    hero.addTag( TargetFilter::getDeadTag() );
    manager.update( GameSeconds{ kFrame } );
    SW_EXPECT_FALSE( pInteractor->isInteracting() );
    pInteractor->setInput( false );
    pInteractor->setInput( true );
    manager.update( GameSeconds{ kFrame } );
    SW_EXPECT_FALSE( pInteractor->isInteracting() );
}

/**
 * @brief [InteractorEffectTest] 결함: 복원 전에 들어와 아직 쓰지 않은 누름이 복원한 판에서 상호작용을 열었다. 복원은 그 누름을 비우고, 다음 누름은 그대로 연다
 * @details 변이: `onStateApplied` 가 `_bPressed` 를 비우지 않으면 복원 뒤 첫 틱에 상호작용이 선다.
 */
SW_TEST_CASE( InteractorEffectTest, PressBeforeRestoreDoesNotStartInTheRestoredState )
{
    GameObjectManager manager;
    GameObject&       hero = *manager.createGameObject( hashed_string( "Hero" ) );
    (void)hero.addComponent<SceneComponent>();
    InteractorComponent* pInteractor = hero.addComponent<InteractorComponent>();
    GameObject*          pChest      = manager.createGameObject( hashed_string( "Chest" ) );
    pChest->addComponent<SceneComponent>()->setWorldPosition( float3{ 0.0f, 0.0f, 1.0f } );
    InteractionDef def;
    def._id           = hashed_string( "open" );
    def._maxDistance  = 5.0f;
    def._bLineOfSight = SW_FALSE;
    InteractionStepDef step;
    step._mode     = InteractionInputMode::Hold;
    step._duration = Duration::fromSeconds( 10 );
    def._listStep.push_back( step );
    pChest->addComponent<InteractableComponent>()->setDefinition( def );
    manager.beginPlay();

    constexpr float32 kFrame = 1.0f / 60.0f;
    manager.update( GameSeconds{ kFrame } );
    Archive archive;
    StateIO::writeObject( *pInteractor, archive );
    vector<uint8> bytes;
    archive.writeData( bytes );

    pInteractor->setInput( true );
    ComponentStateCodec::restoreComponent( *pInteractor, std::move( bytes ) );
    manager.update( GameSeconds{ kFrame } );
    SW_EXPECT_FALSE( pInteractor->isInteracting() );

    pInteractor->setInput( false );
    pInteractor->setInput( true );
    manager.update( GameSeconds{ kFrame } );
    SW_EXPECT_TRUE( pInteractor->isInteracting() );
}

/** @brief [InteractorEffectTest] 권한 훅이 없으면 `Server` 상호작용은 서버 월드에서만 시작한다. 접속한 클라이언트의 월드는 시작하지 않는다 */
SW_TEST_CASE( InteractorEffectTest, ServerInteractionStartsOnlyInTheAuthorityWorld )
{
    for ( const NetPeerRole role : { NetPeerRole::Client, NetPeerRole::Server } )
    {
        GameObjectManager       manager;
        SceneNetLinkTestBinding link( manager, role );
        GameObject&             hero = *manager.createGameObject( hashed_string( "Hero" ) );
        (void)hero.addComponent<SceneComponent>();
        InteractorComponent* pInteractor = hero.addComponent<InteractorComponent>();
        GameObject*          pChest      = manager.createGameObject( hashed_string( "Chest" ) );
        pChest->addComponent<SceneComponent>()->setWorldPosition( float3{ 0.0f, 0.0f, 1.0f } );
        InteractionDef def;
        def._id           = hashed_string( "open" );
        def._maxDistance  = 5.0f;
        def._bLineOfSight = SW_FALSE;
        def._authority    = GameplayAuthority::Server;
        InteractionStepDef step;
        step._mode     = InteractionInputMode::Hold;
        step._duration = Duration::fromSeconds( 10 );
        def._listStep.push_back( step );
        pChest->addComponent<InteractableComponent>()->setDefinition( def );
        manager.beginPlay();

        pInteractor->setInput( true );
        manager.update( GameSeconds{ 1.0f / 60.0f } );
        SW_EXPECT_EQUAL( role == NetPeerRole::Server, pInteractor->isInteracting() );
    }
}

SW_TEST_FILE_END()
