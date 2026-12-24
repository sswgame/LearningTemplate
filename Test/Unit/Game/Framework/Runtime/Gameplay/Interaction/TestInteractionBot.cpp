// InteractionBotTest — 봇이 반응 시간 뒤에 누르고 있기를 끝내는지(nogpu).
#include "pch.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractionBotComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractionCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractorComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestInteractionBot )

using namespace sw;

/** @brief [InteractionBotTest] 안내가 보여도 반응 시간(1 초) 전에는 누르지 않고, 뒤에 누르고 있어 완료한다 */
SW_TEST_CASE( InteractionBotTest, HoldsAfterTheReactionDelay )
{
    GameObjectManager manager;
    GameObject&       bot = *manager.createGameObject( hashed_string( "Bot" ) );
    (void)bot.addComponent<SceneComponent>();
    InteractorComponent* pInteractor = bot.addComponent<InteractorComponent>();
    (void)bot.addComponent<InteractionBotComponent>();

    GameObject* pSite = manager.createGameObject( hashed_string( "Site" ) );
    pSite->addComponent<SceneComponent>()->setWorldPosition( float3{ 0.0f, 0.0f, 1.0f } );
    InteractionDef def;
    def._id           = hashed_string( "plant" );
    def._maxDistance  = 5.0f;
    def._bLineOfSight = SW_FALSE;
    InteractionStepDef step;
    step._mode     = InteractionInputMode::Hold;
    step._duration = Duration::fromSeconds( 0.5 );
    def._listStep.push_back( step );
    InteractableComponent* pInteractable = pSite->addComponent<InteractableComponent>();
    pInteractable->setDefinition( def );
    manager.beginPlay();

    constexpr float32 kFrame = 1.0f / 60.0f;
    for ( int32 frame = 0; frame < 50; ++frame )
    {
        manager.update( GameSeconds{ kFrame } );
    }
    SW_EXPECT_FALSE( pInteractor->isInteracting() );
    SW_EXPECT_EQUAL( 0u, pInteractable->getCompletedCount() );
    for ( int32 frame = 0; frame < 60; ++frame )
    {
        manager.update( GameSeconds{ kFrame } );
    }
    SW_EXPECT_TRUE( pInteractable->getCompletedCount() >= 1u );
}

/** @brief [InteractionBotTest] 한 프레임에 고정 걸음이 둘 도는 30 fps 에서도 누르기가 끊기지 않고 완료한다 */
SW_TEST_CASE( InteractionBotTest, KeepsHoldingWithTwoStepsPerFrame )
{
    GameObjectManager manager;
    GameObject&       bot = *manager.createGameObject( hashed_string( "Bot" ) );
    (void)bot.addComponent<SceneComponent>();
    (void)bot.addComponent<InteractorComponent>();
    (void)bot.addComponent<InteractionBotComponent>();

    GameObject* pSite = manager.createGameObject( hashed_string( "Site" ) );
    pSite->addComponent<SceneComponent>()->setWorldPosition( float3{ 0.0f, 0.0f, 1.0f } );
    InteractionDef def;
    def._id           = hashed_string( "plant" );
    def._maxDistance  = 5.0f;
    def._bLineOfSight = SW_FALSE;
    InteractionStepDef step;
    step._mode     = InteractionInputMode::Hold;
    step._duration = Duration::fromSeconds( 0.5 );
    def._listStep.push_back( step );
    InteractableComponent* pInteractable = pSite->addComponent<InteractableComponent>();
    pInteractable->setDefinition( def );
    manager.beginPlay();

    constexpr float32 kSlowFrame = 1.0f / 30.0f;
    for ( int32 frame = 0; frame < 60; ++frame )
    {
        manager.update( GameSeconds{ kSlowFrame } );
    }
    SW_EXPECT_TRUE( pInteractable->getCompletedCount() >= 1u );
}

SW_TEST_FILE_END()
