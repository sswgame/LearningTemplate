// AnimatorSpawnStateResetTest — 풀 반환(`SkeletalAnimatorComponent::resetToSpawnState`): 게임플레이가 쓴 파라미터(쓰러짐 · 트리거)가 걷혀 갓 스폰한 애니메이터와 같다(nogpu, 시작 전).
#include "pch.h"

#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAnimatorSpawnStateReset )

using namespace sw;

/** @brief [AnimatorSpawnStateResetTest] 쓰러짐(`Dead`) · 맞음 트리거를 쓴 애니메이터를 되돌리면 파라미터 · 상태 · 시각이 갓 스폰한 것과 같다 */
SW_TEST_CASE( AnimatorSpawnStateResetTest, DeadParametersAreCleared )
{
    GameObjectManager          manager;
    SkeletalAnimatorComponent* pFresh    = manager.createGameObject( hashed_string( "Fresh" ) )->addComponent<SkeletalAnimatorComponent>();
    SkeletalAnimatorComponent* pAnimator = manager.createGameObject( hashed_string( "Dead" ) )->addComponent<SkeletalAnimatorComponent>();
    SW_REQUIRE_TRUE( pFresh != nullptr && pAnimator != nullptr );
    static constexpr AnimationBoolParameter    kDead{ "Dead" };
    static constexpr AnimationTriggerParameter kHit{ "Hit" };
    static constexpr AnimationFloatParameter   kMove{ "Move" };
    // 그래프 파일이 하는 선언을 바로 준다(시작 전이라 그래프를 읽지 않는다).
    vector<AnimationParameterEntry> listDeclared( 3 );
    listDeclared[0]._name = hashed_string( "Dead" );
    listDeclared[0]._kind = AnimationParameterKind::Bool;
    listDeclared[1]._name = hashed_string( "Hit" );
    listDeclared[1]._kind = AnimationParameterKind::Trigger;
    listDeclared[2]._name  = hashed_string( "Move" );
    listDeclared[2]._value = 1.0f;
    SW_REQUIRE_TRUE( pFresh->getParameters().declare( listDeclared ) );
    SW_REQUIRE_TRUE( pAnimator->getParameters().declare( listDeclared ) );
    pAnimator->getParameters().set( kDead, true );
    pAnimator->getParameters().fire( kHit );
    pAnimator->getParameters().set( kMove, 2.0f );

    SW_EXPECT_TRUE( pAnimator->resetToSpawnState() == SpawnStateReset::Reset );
    SW_EXPECT_FALSE( pAnimator->getParameters().get( kDead ) );
    SW_EXPECT_FALSE( pAnimator->getParameters().isFired( kHit ) );
    SW_EXPECT_NEAR( pFresh->getParameters().get( kMove ), pAnimator->getParameters().get( kMove ), 1.0e-6f );
    SW_EXPECT_NEAR( 1.0f, pAnimator->getParameters().get( kMove ), 1.0e-6f ); // 선언의 기본값으로 돌아간다
    SW_EXPECT_TRUE( pAnimator->getCurrentStateName() == pFresh->getCurrentStateName() );
    SW_EXPECT_NEAR( pFresh->getStateTime(), pAnimator->getStateTime(), 1.0e-6f );
}

SW_TEST_FILE_END()
