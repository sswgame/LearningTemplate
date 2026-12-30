#include "pch.h"

#include "Core/Time/Duration.h"

#include "Engine/Animation/Scene/AnimationSubsystem.h"
#include "Engine/Gameplay/Sequencer/SequenceTimelineUtil.h"
#include "Engine/Rendering/Graphics/View/LODView.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Object/GameObject/SceneViewSet.h"

#include "Game/Framework/Runtime/Character/Camera/CameraManagerComponent.h"
#include "Game/Framework/Runtime/Character/Camera/CinematicCameraComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Runtime/Character/Camera/CameraManagerComponentTestAccess.h"

SW_TEST_FILE_BEGIN( TestCinematicCamera )

using namespace sw;

namespace
{
    /** @struct CinematicCameraComponentTestAccess @brief `CinematicCameraComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CinematicCameraComponentTestAccess
    {
        static constexpr const utf8* kHandleCameraSignal = "handleCameraSignal";
        static constexpr const utf8* kIsCinematicActive  = "isCinematicActive";

        static void handleCameraSignal( CinematicCameraComponent& self, const SequenceCameraSignal& signal ) { test::ReflectedMethod<void( const SequenceCameraSignal& )>::call( self, kHandleCameraSignal, signal ); }
        static bool isCinematicActive( const CinematicCameraComponent& self ) { return test::ReflectedMethod<bool()>::call( self, kIsCinematicActive ); }
    };

    /** @struct AnimationSubsystemTestAccess @brief `AnimationSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AnimationSubsystemTestAccess
    {
        static constexpr const utf8* kLODViewsField = "_lodViews";

        static bool hasPendingLODView( const AnimationSubsystem& self ) { return test::ReflectedFieldRead::readReference<LODViewSet>( self, kLODViewsField )._pendingView.has_value(); }
    };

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

    CinematicCameraComponentTestAccess::handleCameraSignal( *pCinematic, Util::makeSignal( SequenceCameraSignalType::CutPrewarm, pCut->getHandle(), Duration::zero() ) );
    SW_EXPECT_TRUE( CameraManagerComponentTestAccess::hasPendingView( *pCameraManager ) );
    SW_EXPECT_TRUE( pCameraManager->getPendingView()._camera == pCut->getHandle() );
    SW_EXPECT_FALSE( CinematicCameraComponentTestAccess::isCinematicActive( *pCinematic ) );

    CinematicCameraComponentTestAccess::handleCameraSignal( *pCinematic, Util::makeSignal( SequenceCameraSignalType::CutBegin, pCut->getHandle(), Duration::zero() ) );
    SW_EXPECT_FALSE( CameraManagerComponentTestAccess::hasPendingView( *pCameraManager ) );
    SW_EXPECT_TRUE( CinematicCameraComponentTestAccess::isCinematicActive( *pCinematic ) );
    SW_EXPECT_TRUE( pCinematic->getCurrentCutCamera() == pCut->getHandle() );

    SW_EXPECT_FALSE( pCameraManager->isBlending() );
    CinematicCameraComponentTestAccess::handleCameraSignal( *pCinematic, Util::makeSignal( SequenceCameraSignalType::CinematicEnd, pCut->getHandle(), Duration::fromMilliseconds( 500 ) ) );
    SW_EXPECT_FALSE( CinematicCameraComponentTestAccess::isCinematicActive( *pCinematic ) );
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

    CinematicCameraComponentTestAccess::handleCameraSignal( *pCinematic, Util::makeSignal( SequenceCameraSignalType::CutPrewarm, pCut->getHandle(), Duration::zero() ) );
    SW_REQUIRE_TRUE( CameraManagerComponentTestAccess::hasPendingView( *pCameraManager ) );
    CinematicCameraComponentTestAccess::handleCameraSignal( *pCinematic, Util::makeSignal( SequenceCameraSignalType::PlaybackEnd, GameObjectHandle{}, Duration::zero() ) );
    SW_EXPECT_FALSE( CameraManagerComponentTestAccess::hasPendingView( *pCameraManager ) );

    CinematicCameraComponentTestAccess::handleCameraSignal( *pCinematic, Util::makeSignal( SequenceCameraSignalType::CutPrewarm, pCut->getHandle(), Duration::zero() ) );
    CameraManagerComponent::PendingView other;
    other._camera                   = pPlayer->getHandle();
    const Subscription otherPending = pCameraManager->setPendingView( other );
    CinematicCameraComponentTestAccess::handleCameraSignal( *pCinematic, Util::makeSignal( SequenceCameraSignalType::PlaybackEnd, GameObjectHandle{}, Duration::zero() ) );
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

    CameraManagerComponent::PendingView view;
    view._camera                  = pCut->getHandle();
    Subscription        pending   = pFirstManager->setPendingView( view );
    AnimationSubsystem& animation = manager.getSubsystem<AnimationSubsystem>();
    CameraManagerComponentTestAccess::updateCamera( *pFirstManager, 0.0f );
    SW_REQUIRE_TRUE( AnimationSubsystemTestAccess::hasPendingLODView( animation ) );
    // 뷰 목록의 대기 카메라(스트리밍 원점)도 같은 컷 카메라다. 화면 뷰 수에는 들지 않는다.
    SW_EXPECT_TRUE( manager.getViews().findPendingCamera() == pCut->getComponent<CameraComponent>() );
    SW_EXPECT_EQUAL( 0u, manager.getViews().getCount() );
    CameraManagerComponentTestAccess::updateCamera( *pSecondManager, 0.0f );
    SW_EXPECT_TRUE( AnimationSubsystemTestAccess::hasPendingLODView( animation ) );
    SW_EXPECT_NOT_NULL( manager.getViews().findPendingCamera() );

    pending.reset();
    CameraManagerComponentTestAccess::updateCamera( *pFirstManager, 0.0f );
    SW_EXPECT_FALSE( AnimationSubsystemTestAccess::hasPendingLODView( animation ) );
    SW_EXPECT_NULL( manager.getViews().findPendingCamera() );
}

SW_TEST_FILE_END()
