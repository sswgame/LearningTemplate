// AppearanceMergeHoldTest — 합친 메시를 처음 기다리는 몸은 나타나지 않고(렌더 후보 · 스킨 변형에서 빠진다), 걸리면 나타난다(nogpu, 메시 에셋 없음).
#include "pch.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Scene/AnimationSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterAppearanceComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAppearanceMergeHold )

using namespace sw;

namespace
{
    /** @brief 외형 컴포넌트의 소켓 작업과 같은 질의로 답하는 작업입니다 — 합칠 부품이 있고 조립이 도는 중이며, `_bMerged` 가 합친 메시가 걸렸는지입니다. */
    class AppearanceMergeHoldTestTask final
    {
    public:
        bool _bMerged{ false };

        bool                isAnimationActive() const { return false; }
        AnimationPoseAccess getPoseAccess() const { return AnimationPoseAccess::ReadsOnly; }
        void                runAnimationPhase( AnimationPhase /*phase*/, SkeletalMeshComponent& /*unit*/, const AnimationFrameContext& /*context*/ ) {}
        bool                pollAnimationAssetsReady() const { return CharacterAppearanceComponent::isMergedMeshAwaited( true, _bMerged, true ) == false; }
    };

    constexpr AnimationPhaseTaskTable kAppearanceMergeHoldTask =
        AnimationPhaseTaskTable::make<&AppearanceMergeHoldTestTask::isAnimationActive, &AppearanceMergeHoldTestTask::getPoseAccess, &AppearanceMergeHoldTestTask::runAnimationPhase>()
            .withAssetsReady<&AppearanceMergeHoldTestTask::pollAnimationAssetsReady>();

    /** @brief 씬 프레임의 도착 단계(등장 대기 · 진행) 한 번의 프레임 시간(초)입니다. */
    constexpr GameSeconds kAppearanceMergeHoldFrameSeconds{ 1.0f / 60.0f };
} // namespace

/** @brief [AppearanceMergeHoldTest] 피팅하는 부품은 조립이 도는 동안 베이크를 받기 전까지만 숨는다 — 끝났거나(베이크하지 못해도) 피팅이 없으면 그린다 */
SW_TEST_CASE( AppearanceMergeHoldTest, FittedPartHidesOnlyWhileItsBakeIsAwaited )
{
    SW_EXPECT_TRUE( CharacterAppearanceComponent::isFitAwaited( true, false, true ) );
    SW_EXPECT_FALSE( CharacterAppearanceComponent::isFitAwaited( true, true, true ) );
    SW_EXPECT_FALSE( CharacterAppearanceComponent::isFitAwaited( true, false, false ) );
    SW_EXPECT_FALSE( CharacterAppearanceComponent::isFitAwaited( false, false, true ) );
}

/** @brief [AppearanceMergeHoldTest] 몸은 합칠 부품이 있고, 아직 합친 메시를 그리지 않으며, 조립이 도는 중일 때만 기다린다 — 다시 조립하는 합친 몸 · 합치지 못하고 끝난 조립은 기다리지 않는다 */
SW_TEST_CASE( AppearanceMergeHoldTest, AwaitsOnlyTheFirstMerge )
{
    SW_EXPECT_TRUE( CharacterAppearanceComponent::isMergedMeshAwaited( true, false, true ) );
    SW_EXPECT_FALSE( CharacterAppearanceComponent::isMergedMeshAwaited( true, true, true ) );   // 지난 합친 메시(LOD 있음)를 그린다
    SW_EXPECT_FALSE( CharacterAppearanceComponent::isMergedMeshAwaited( true, false, false ) ); // 합치지 못하고 끝났다 — 원본 몸이 나타난다
    SW_EXPECT_FALSE( CharacterAppearanceComponent::isMergedMeshAwaited( false, false, true ) ); // 합치지 않는 캐릭터
}

/** @brief [AppearanceMergeHoldTest] 작업이 합친 메시를 기다리는 동안 몸 유닛의 등장 비율은 0(그리지 않음)이고, 걸리면 나타난다 */
SW_TEST_CASE( AppearanceMergeHoldTest, BodyStaysHiddenUntilMerged )
{
    AppearanceMergeHoldTestTask task;
    GameObjectManager           manager;
    GameObject*                 pObject = manager.createGameObject( hashed_string( "Actor" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    SkeletalMeshComponent* pBody = pObject->addComponent<SkeletalMeshComponent>();
    SW_REQUIRE_NOT_NULL( pBody );
    Subscription registration = pBody->registerAnimationPhaseTask( kAppearanceMergeHoldTask, task );

    pBody->holdUntilAnimationAssetsReady();
    PrimitiveRegistry& registry = manager.getPrimitiveRegistry();
    registry.updateAssetWaiters( kAppearanceMergeHoldFrameSeconds );
    registry.updateAssetWaiters( kAppearanceMergeHoldFrameSeconds );
    SW_EXPECT_TRUE( pBody->getAppearance() <= 0.0f ); // 렌더 후보가 아니다(`GPUSceneBuilder::fillCandidateFromPrimitive`) — 스킨 변형도 하지 않는다

    task._bMerged = true;
    registry.updateAssetWaiters( kAppearanceMergeHoldFrameSeconds );
    SW_EXPECT_TRUE( pBody->getAppearance() > 0.0f ); // 플레이 전 씬은 바로 다 보인다
    registration.reset();
}

/** @brief [AppearanceTickTest] 할 일 없는 외형 컴포넌트(입힌 것 없음)는 첫 틱 뒤에 주 틱에서 빠진다 */
SW_TEST_CASE( AppearanceTickTest, IdleComponentLeavesTick )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Idle" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    CharacterAppearanceComponent* pAppearance = pObject->addComponent<CharacterAppearanceComponent>();
    SW_REQUIRE_NOT_NULL( pAppearance );
    SW_EXPECT_TRUE( pAppearance->canEverTick() );

    manager.beginPlay();
    manager.update( kAppearanceMergeHoldFrameSeconds );
    SW_EXPECT_FALSE( pAppearance->canEverTick() );

    // 조립이 다시 켠다(몸이 없어 입히지는 못한다). 다음 틱이 할 일이 없으면 다시 끈다.
    {
        SW_EXPECT_LOG( "CharacterAppearance.NoSkeletalMeshWear" );
        pAppearance->setPreset( hashed_string( "missing" ) );
    }
    SW_EXPECT_TRUE( pAppearance->canEverTick() );
    manager.update( kAppearanceMergeHoldFrameSeconds );
    SW_EXPECT_FALSE( pAppearance->canEverTick() );
}

SW_TEST_FILE_END()
