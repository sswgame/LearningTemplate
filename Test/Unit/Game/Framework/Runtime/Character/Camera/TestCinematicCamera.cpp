#include "pch.h"

#include "Core/Base/Duration.h"

#include "Engine/Animation/Scene/AnimationSubsystem.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/Gameplay/Sequencer/SequenceTimelineUtil.h"

#include "Game/Framework/Runtime/Character/Camera/CameraManagerComponent.h"
#include "Game/Framework/Runtime/Character/Camera/CinematicCameraComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestCinematicCamera )

using namespace sw;

namespace
{
    struct CinematicCameraTestUtil
    {
        /** @brief 플레이어가 바인딩을 풀어 대상 핸들을 채운 신호입니다(신호는 이름이 아니라 묶인 오브젝트를 싣는다). */
        static SequenceCameraSignal makeSignal( SequenceCameraSignalType type, GameObjectHandle target, Duration blendSeconds )
        {
            SequenceCameraSignal signal;
            signal._type          = type;
            signal._item._binding = 1;
            signal._target        = target;
            signal._blend         = blendSeconds;
            return signal;
        }
    };
} // namespace

/** @brief [CinematicCameraTest] 대기 뷰는 플레이어의 카메라 매니저로 가고 컷이 오면 풀리며, 끝 신호는 마지막 컷 화면에서 게임 카메라로 섞어 나온다 */
SW_TEST_CASE( CinematicCameraTest, SignalsReachThePlayerCameraManager )
{
    using Util = CinematicCameraTestUtil;
    GameObjectManager manager;

    GameObject* pPlayer = manager.createGameObject( hashed_string( "Player" ) );
    SW_REQUIRE_NOT_NULL( pPlayer );
    CameraComponent* pPlayerCamera = pPlayer->addComponent<CameraComponent>();
    SW_REQUIRE_NOT_NULL( pPlayerCamera );
    pPlayerCamera->setRole( CameraRole::Game );
    CameraManagerComponent* pCameraManager = pPlayer->addComponent<CameraManagerComponent>();
    SW_REQUIRE_NOT_NULL( pCameraManager );

    GameObject* pCut = manager.createGameObject( hashed_string( "Cut" ) );
    SW_REQUIRE_NOT_NULL( pCut );
    CameraComponent* pCutCamera = pCut->addComponent<CameraComponent>();
    SW_REQUIRE_NOT_NULL( pCutCamera );
    pCutCamera->setRole( CameraRole::Custom );

    GameObject* pDirector = manager.createGameObject( hashed_string( "Director" ) );
    SW_REQUIRE_NOT_NULL( pDirector );
    CinematicCameraComponent* pCinematic = pDirector->addComponent<CinematicCameraComponent>();
    SW_REQUIRE_NOT_NULL( pCinematic );

    SW_EXPECT_TRUE( CameraManagerComponent::findForPlayer( manager, 0 ) == pCameraManager );

    pCinematic->handleCameraSignal( Util::makeSignal( SequenceCameraSignalType::CutPrewarm, pCut->getHandle(), Duration::zero() ) );
    SW_EXPECT_TRUE( pCameraManager->hasPendingView() );
    SW_EXPECT_TRUE( pCameraManager->getPendingView()._camera == pCut->getHandle() );
    SW_EXPECT_FALSE( pCinematic->isCinematicActive() );

    pCinematic->handleCameraSignal( Util::makeSignal( SequenceCameraSignalType::CutBegin, pCut->getHandle(), Duration::zero() ) );
    SW_EXPECT_FALSE( pCameraManager->hasPendingView() );
    SW_EXPECT_TRUE( pCinematic->isCinematicActive() );
    SW_EXPECT_TRUE( pCinematic->getCurrentCutCamera() == pCut->getHandle() );

    SW_EXPECT_FALSE( pCameraManager->isBlending() );
    pCinematic->handleCameraSignal( Util::makeSignal( SequenceCameraSignalType::CinematicEnd, pCut->getHandle(), Duration::fromMilliseconds( 500 ) ) );
    SW_EXPECT_FALSE( pCinematic->isCinematicActive() );
    SW_EXPECT_TRUE( pCameraManager->isBlending() );
}

/** @brief [CinematicCameraTest] 컷이 오기 전에 재생이 끝나면 예고한 대기 뷰를 거두고, 그 사이 다른 쪽이 갈음한 대기 뷰는 지우지 않는다 */
SW_TEST_CASE( CinematicCameraTest, PlaybackEndReleasesThePendingView )
{
    using Util = CinematicCameraTestUtil;
    GameObjectManager       manager;
    GameObject*             pPlayer        = manager.createGameObject( hashed_string( "Player" ) );
    CameraComponent*        pPlayerCamera  = pPlayer->addComponent<CameraComponent>();
    CameraManagerComponent* pCameraManager = pPlayer->addComponent<CameraManagerComponent>();
    SW_REQUIRE_TRUE( pPlayerCamera != nullptr && pCameraManager != nullptr );
    GameObject*               pCut       = manager.createGameObject( hashed_string( "Cut" ) );
    CinematicCameraComponent* pCinematic = manager.createGameObject( hashed_string( "Director" ) )->addComponent<CinematicCameraComponent>();

    pCinematic->handleCameraSignal( Util::makeSignal( SequenceCameraSignalType::CutPrewarm, pCut->getHandle(), Duration::zero() ) );
    SW_REQUIRE_TRUE( pCameraManager->hasPendingView() );
    pCinematic->handleCameraSignal( Util::makeSignal( SequenceCameraSignalType::PlaybackEnd, GameObjectHandle{}, Duration::zero() ) );
    SW_EXPECT_FALSE( pCameraManager->hasPendingView() );

    pCinematic->handleCameraSignal( Util::makeSignal( SequenceCameraSignalType::CutPrewarm, pCut->getHandle(), Duration::zero() ) );
    CameraPendingView other;
    other._camera                   = pPlayer->getHandle();
    const Subscription otherPending = pCameraManager->setPendingView( other );
    pCinematic->handleCameraSignal( Util::makeSignal( SequenceCameraSignalType::PlaybackEnd, GameObjectHandle{}, Duration::zero() ) );
    SW_EXPECT_TRUE( pCameraManager->getPendingView()._camera == pPlayer->getHandle() );
}

/** @brief [CinematicCameraTest] 대기 뷰가 없는 다른 플레이어(분할 화면)의 매니저는 남이 넣은 LOD 대기 뷰를 지우지 않고, 넣은 매니저의 대기 뷰가 풀리면 지운다 */
SW_TEST_CASE( CinematicCameraTest, OtherPlayerKeepsThePendingLODView )
{
    GameObjectManager manager;
    GameObject*       pFirst  = manager.createGameObject( hashed_string( "First" ) );
    GameObject*       pSecond = manager.createGameObject( hashed_string( "Second" ) );
    GameObject*       pCut    = manager.createGameObject( hashed_string( "Cut" ) );
    SW_REQUIRE_TRUE( pFirst != nullptr && pSecond != nullptr && pCut != nullptr );
    CameraComponent*        pFirstCamera   = pFirst->addComponent<CameraComponent>();
    CameraManagerComponent* pFirstManager  = pFirst->addComponent<CameraManagerComponent>();
    CameraComponent*        pSecondCamera  = pSecond->addComponent<CameraComponent>();
    CameraManagerComponent* pSecondManager = pSecond->addComponent<CameraManagerComponent>();
    SW_REQUIRE_TRUE( pFirstCamera != nullptr && pFirstManager != nullptr && pSecondCamera != nullptr && pSecondManager != nullptr );
    SW_REQUIRE_NOT_NULL( pCut->addComponent<CameraComponent>() );
    pFirstCamera->setDrawnAspect( 1.5f );
    pSecondCamera->setDrawnAspect( 1.5f );

    CameraPendingView view;
    view._camera                 = pCut->getHandle();
    Subscription      pending    = pFirstManager->setPendingView( view );
    AnimationSubsystem& animation = manager.getSubsystem<AnimationSubsystem>();
    pFirstManager->updateCamera( 0.0f );
    SW_REQUIRE_TRUE( animation.hasPendingLODView() );
    // 뷰 목록의 대기 카메라(스트리밍 원점)도 같은 컷 카메라다. 화면 뷰 수에는 들지 않는다.
    SW_EXPECT_TRUE( manager.getPendingViewCamera() == pCut->getComponent<CameraComponent>() );
    SW_EXPECT_EQUAL( 0u, manager.getFrameViewCount() );
    pSecondManager->updateCamera( 0.0f );
    SW_EXPECT_TRUE( animation.hasPendingLODView() );
    SW_EXPECT_NOT_NULL( manager.getPendingViewCamera() );

    pending.reset();
    pFirstManager->updateCamera( 0.0f );
    SW_EXPECT_FALSE( animation.hasPendingLODView() );
    SW_EXPECT_NULL( manager.getPendingViewCamera() );
}

SW_TEST_FILE_END()
