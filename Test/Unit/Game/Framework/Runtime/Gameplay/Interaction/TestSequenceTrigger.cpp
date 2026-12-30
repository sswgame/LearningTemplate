#include "pch.h"

#include "Engine/Gameplay/Sequencer/SequenceAsset.h"
#include "Engine/Gameplay/Sequencer/SequencePlayerComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Trigger/TriggerComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/SequenceTriggerComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Gameplay/Sequencer/ScopedSequenceHistory.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/SceneNetLinkTestBinding.h"
#include "Unit/Game/Framework/Runtime/Base/Trigger/TriggerComponentTestAccess.h"

SW_TEST_FILE_BEGIN( TestSequenceTrigger )

// SequenceTriggerTest — 들어오면 시퀀스 플레이어를 틀고(한 번 · 다시 재생), 재생 중 재진입은 다시 틀지 않으며, 플레이어가 없거나 틀지 못하면 발동한 것으로 치지 않는다(nogpu, 에셋 없음).

using namespace sw;

/** @brief [SequenceTriggerTest] 활성자가 들어오면 가리킨 오브젝트의 시퀀스를 틀고, 한 번만 하는 볼륨은 다시 틀지 않는다 */
SW_TEST_CASE( SequenceTriggerTest, ActivationPlaysTheSequenceOnce )
{
    GameObjectManager manager;
    GameObject*       pDirector = manager.createGameObject( hashed_string( "Director" ) );
    SW_REQUIRE_NOT_NULL( pDirector );
    SequencePlayerComponent* pPlayer = pDirector->addComponent<SequencePlayerComponent>();
    SW_REQUIRE_NOT_NULL( pPlayer );
    pPlayer->setSequence( SequenceAsset{} );

    GameObject* pVolumeObject = manager.createGameObject( hashed_string( "Gate" ) );
    SW_REQUIRE_NOT_NULL( pVolumeObject );
    (void)pVolumeObject->addComponent<SceneComponent>();
    SequenceTriggerComponent* pTrigger = pVolumeObject->addComponent<SequenceTriggerComponent>();
    SW_REQUIRE_NOT_NULL( pTrigger );
    pTrigger->setSequence( pDirector->getHandle() );

    GameObject* pRider = manager.createGameObject( hashed_string( "Rider" ) );
    SW_REQUIRE_NOT_NULL( pRider );

    SW_EXPECT_FALSE( pPlayer->isPlaying() );
    SW_EXPECT_TRUE( pTrigger->activate( pRider ) );
    SW_EXPECT_TRUE( pPlayer->isPlaying() );
    SW_EXPECT_TRUE( pTrigger->hasFired() );

    pPlayer->stop();
    SW_EXPECT_FALSE( pTrigger->activate( pRider ) );
    SW_EXPECT_FALSE( pPlayer->isPlaying() );
}

/** @brief [SequenceTriggerTest] 시퀀스 플레이어가 없는 오브젝트를 가리키면 틀지 못해 발동하지 않은 것으로 남는다 */
SW_TEST_CASE( SequenceTriggerTest, MissingPlayerDoesNotCountAsFired )
{
    SW_EXPECT_LOG( "SequenceTrigger.SequenceObjectNoPlayer" );
    GameObjectManager manager;
    GameObject*       pEmpty = manager.createGameObject( hashed_string( "Empty" ) );
    SW_REQUIRE_NOT_NULL( pEmpty );

    GameObject* pVolumeObject = manager.createGameObject( hashed_string( "Gate" ) );
    SW_REQUIRE_NOT_NULL( pVolumeObject );
    SequenceTriggerComponent* pTrigger = pVolumeObject->addComponent<SequenceTriggerComponent>();
    SW_REQUIRE_NOT_NULL( pTrigger );
    pTrigger->setSequence( pEmpty->getHandle() );

    GameObject* pRider = manager.createGameObject( hashed_string( "Rider" ) );
    SW_REQUIRE_NOT_NULL( pRider );
    SW_EXPECT_FALSE( pTrigger->activate( pRider ) );
    SW_EXPECT_FALSE( pTrigger->hasFired() );
}

/** @brief [SequenceTriggerTest] 다시 재생하는 볼륨은 들어올 때마다 틀되, 재생 중 다시 들어오면 처음부터 다시 틀지 않는다 */
SW_TEST_CASE( SequenceTriggerTest, RepeatableVolumeDoesNotRestartWhilePlaying )
{
    const test::ScopedSequenceHistory history;
    GameObjectManager manager;
    GameObject*       pDirector = manager.createGameObject( hashed_string( "Director" ) );
    SW_REQUIRE_NOT_NULL( pDirector );
    SequencePlayerComponent* pPlayer = pDirector->addComponent<SequencePlayerComponent>();
    SW_REQUIRE_NOT_NULL( pPlayer );
    pPlayer->setSequence( SequenceAsset{} );

    GameObject* pVolumeObject = manager.createGameObject( hashed_string( "Gate" ) );
    SW_REQUIRE_NOT_NULL( pVolumeObject );
    SequenceTriggerComponent* pTrigger = pVolumeObject->addComponent<SequenceTriggerComponent>();
    SW_REQUIRE_NOT_NULL( pTrigger );
    pTrigger->setSequence( pDirector->getHandle() );
    TriggerComponentTestAccess::setOnce( *pTrigger, false );

    GameObject* pRider = manager.createGameObject( hashed_string( "Rider" ) );
    SW_REQUIRE_NOT_NULL( pRider );

    SW_EXPECT_TRUE( pTrigger->activate( pRider ) );
    SW_EXPECT_EQUAL( 1u, history.countOfType( *pPlayer, SequenceHistoryType::Started ) );
    SW_EXPECT_FALSE( pTrigger->activate( pRider ) ); // 재생 중 — 다시 틀지 않는다
    SW_EXPECT_EQUAL( 1u, history.countOfType( *pPlayer, SequenceHistoryType::Started ) );

    pPlayer->stop();
    SW_EXPECT_TRUE( pTrigger->activate( pRider ) ); // 끝난 뒤 다시 들어오면 다시 튼다
    SW_EXPECT_EQUAL( 2u, history.countOfType( *pPlayer, SequenceHistoryType::Started ) );
}

/** @brief [SequenceTriggerTest] 혼자 도는 월드는 화면이 하나라 Activator 여도 재생은 하나다 — 다른 활성자가 들어와도 따로 틀지 않는다 */
SW_TEST_CASE( SequenceTriggerTest, ActivatorAudienceSharesThePlayerWithoutANetLink )
{
    GameObjectManager manager;
    GameObject*       pDirector = manager.createGameObject( hashed_string( "Director" ) );
    SW_REQUIRE_NOT_NULL( pDirector );
    SequencePlayerComponent* pPlayer = pDirector->addComponent<SequencePlayerComponent>();
    SW_REQUIRE_NOT_NULL( pPlayer );
    pPlayer->setSequence( SequenceAsset{} );

    GameObject* pVolumeObject = manager.createGameObject( hashed_string( "Gate" ) );
    SW_REQUIRE_NOT_NULL( pVolumeObject );
    SequenceTriggerComponent* pTrigger = pVolumeObject->addComponent<SequenceTriggerComponent>();
    SW_REQUIRE_NOT_NULL( pTrigger );
    pTrigger->setSequence( pDirector->getHandle() );
    pTrigger->setAudience( SequenceTriggerAudience::Activator );
    TriggerComponentTestAccess::setOnce( *pTrigger, false );

    GameObject* pRider = manager.createGameObject( hashed_string( "Rider" ) );
    GameObject* pOther = manager.createGameObject( hashed_string( "Other" ) );
    SW_REQUIRE_NOT_NULL( pRider );
    SW_REQUIRE_NOT_NULL( pOther );
    SW_EXPECT_TRUE( pTrigger->activate( pRider ) );
    SW_EXPECT_FALSE( pTrigger->activate( pOther ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, pTrigger->getPlays().size() );
    SW_EXPECT_TRUE( pTrigger->getPlays()[0]._activator == pRider->getHandle() );
    SW_EXPECT_TRUE( pTrigger->getPlays()[0]._director == pDirector->getHandle() );
}

/** @brief [SequenceTriggerTest] 플레이어가 데이터 결함(범위 제한 칸 없음)으로 틀지 못하면 발동하지 않은 것으로 남는다 */
SW_TEST_CASE( SequenceTriggerTest, PlayerThatCannotPlayDoesNotCountAsFired )
{
    SW_EXPECT_LOG( "SequencePlayer.ConfineIncomplete" );
    GameObjectManager manager;
    GameObject*       pDirector = manager.createGameObject( hashed_string( "Director" ) );
    SW_REQUIRE_NOT_NULL( pDirector );
    SequencePlayerComponent* pPlayer = pDirector->addComponent<SequencePlayerComponent>();
    SW_REQUIRE_NOT_NULL( pPlayer );
    pPlayer->setSequence( SequenceAsset{} );
    pPlayer->setPlayerMovement( SequencePlayerMovement::Confined ); // 대상 · 중심 · 반지름이 없다

    GameObject* pVolumeObject = manager.createGameObject( hashed_string( "Gate" ) );
    SW_REQUIRE_NOT_NULL( pVolumeObject );
    SequenceTriggerComponent* pTrigger = pVolumeObject->addComponent<SequenceTriggerComponent>();
    SW_REQUIRE_NOT_NULL( pTrigger );
    pTrigger->setSequence( pDirector->getHandle() );

    GameObject* pRider = manager.createGameObject( hashed_string( "Rider" ) );
    SW_REQUIRE_NOT_NULL( pRider );
    SW_EXPECT_FALSE( pTrigger->activate( pRider ) );
    SW_EXPECT_FALSE( pPlayer->isPlaying() );
    SW_EXPECT_FALSE( pTrigger->hasFired() );
}

/** @brief [SequenceTriggerTest] `sequence.play` 동작은 이름이 가리킨 시퀀스를 튼다. 재생 중이면 다시 틀지 않고, 클라이언트 월드에서는 틀지 않으며, 플레이어가 없는 이름은 오류다 */
SW_TEST_CASE( SequenceTriggerTest, PlayActionStartsTheNamedSequence )
{
    const test::ScopedSequenceHistory history;
    SW_EXPECT_LOG( "SequenceActions.NoPlayer" );
    GameObjectManager              manager;
    SequencePlayerComponent* const pPlayer = manager.createGameObject( hashed_string( "Director" ) )->addComponent<SequencePlayerComponent>();
    SW_REQUIRE_NOT_NULL( pPlayer );
    pPlayer->setSequence( SequenceAsset{} );
    TriggerComponent* const pSwitch = manager.createGameObject( hashed_string( "Switch" ) )->addComponent<TriggerComponent>();
    SW_REQUIRE_NOT_NULL( pSwitch );
    TriggerComponentTestAccess::setOnce( *pSwitch, false );
    GameObject* const pRider = manager.createGameObject( hashed_string( "Rider" ) );
    SW_REQUIRE_TRUE( pSwitch->setEnterActions( "sequence.play(Director)" ) );
    {
        SceneNetLinkTestBinding client( manager, NetPeerRole::Client );
        SW_EXPECT_FALSE( pSwitch->activate( pRider ) );
        SW_EXPECT_FALSE( pPlayer->isPlaying() );
    }
    SceneNetLinkTestBinding server( manager, NetPeerRole::Server ); // 클라이언트였던 월드는 링크가 비어도 정하지 않는다
    SW_EXPECT_TRUE( pSwitch->activate( pRider ) );
    SW_EXPECT_TRUE( pPlayer->isPlaying() );
    SW_EXPECT_FALSE( pSwitch->activate( pRider ) );
    SW_EXPECT_EQUAL( 1u, history.countOfType( *pPlayer, SequenceHistoryType::Started ) );

    SW_REQUIRE_TRUE( pSwitch->setEnterActions( "sequence.play(Rider)" ) );
    SW_EXPECT_FALSE( pSwitch->activate( pRider ) );
}

SW_TEST_FILE_END()
