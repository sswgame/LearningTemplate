// GimmickFrameRateTest — 걸음 수로 지연 · 간격을 세는 기믹이 프레임률(30 · 60 · 144 Hz)과 무관하게 같은 게임 시간에 같은 수를 내는지 본다(nogpu).
// 결함: 기믹이 주기(`kTickInterval = kFixedStepTickInterval`)를 잃으면 걸음 수가 프레임 수가 되어 144 Hz 에서 2.4 배 빨라진다. 1/60 고정 dt 시나리오로는 드러나지 않는다.
#include "pch.h"

#include "Core/Base/Duration.h"
#include "Core/Event/EventDispatcherSubsystem.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/AI/AIStimulusSourceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/ExplosiveBarrelComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/NoiseEmitterComponent.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestGimmickFrameRate )

using namespace sw;

namespace
{
    struct TestGimmickFrameRateInternal
    {
        /** @brief 고정 걸음(60 Hz) 열 개가 어느 쪽에서나 정수 프레임이다. */
        static constexpr int32 kFrameRates[] = { 30, 60, 144 };

        /** @brief @p manager 를 초당 @p frameRate 프레임으로 고정 걸음 @p fixedStepCount 개만큼의 게임 시간 동안 돌립니다(10 의 배수). */
        static void runFixedSteps( GameObjectManager& manager, int32 frameRate, int32 fixedStepCount )
        {
            const float32 deltaTime  = 1.0f / static_cast<float32>( frameRate );
            const int32   frameCount = fixedStepCount * frameRate / 60;
            for ( int32 frame = 0; frame < frameCount; ++frame )
            {
                manager.update( GameSeconds{ deltaTime } );
            }
        }

        /** @brief 반사 칸 @p name 의 Duration 을 @p value 로 둡니다(편집기에서 적는 설정 칸). 칸이 없으면 false 입니다. */
        template <typename T>
        [[nodiscard]] static bool setDuration( T& component, const hashed_string& name, Duration value )
        {
            const PropertyInfo* const pProperty = T::StaticType()->findProperty( name );
            if ( pProperty == nullptr )
                return false;
            *static_cast<Duration*>( pProperty->getRawPointer( static_cast<void*>( &component ) ) ) = value;
            return true;
        }
    };
} // namespace

/**
 * @brief [GimmickFrameRateTest] 0.5 초마다 소리를 내는 기계는 19/6 초(190 걸음) 동안 프레임률과 무관하게 여섯 번 낸다
 * @details 변이: 주기 선언이 없으면 걸음이 프레임마다 하나라 30 Hz 에서 세 번, 144 Hz 에서 열다섯 번이다.
 */
SW_TEST_CASE( GimmickFrameRateTest, NoiseIntervalIsTheSameAtEveryFrameRate )
{
    using Internal = TestGimmickFrameRateInternal;
    // 틱 안에서 낸 소리 신호 이벤트는 큐에 쌓인다. 이 사례의 디스패처에 받아 사례와 함께 버린다(프로세스 디스패처에 남기지 않는다).
    EventDispatcherSubsystem dispatcher;
    SubsystemCollection      scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed<EventDispatcherSubsystem>( &dispatcher ) );
    game::ScopedGameScope scopedScope( scope );
    for ( const int32 frameRate : Internal::kFrameRates )
    {
        GameObjectManager manager;
        GameObject*       pMachine = manager.createGameObject( hashed_string( "Machine" ) );
        (void)pMachine->addComponent<SceneComponent>();
        SW_REQUIRE_NOT_NULL( pMachine->addComponent<AIStimulusSourceComponent>() );
        NoiseEmitterComponent* pEmitter = pMachine->addComponent<NoiseEmitterComponent>();
        SW_REQUIRE_NOT_NULL( pEmitter );
        SW_REQUIRE_TRUE( Internal::setDuration( *pEmitter, hashed_string( "_interval" ), Duration::fromMilliseconds( 500 ) ) );
        manager.beginPlay();

        Internal::runFixedSteps( manager, frameRate, 190 ); // 위상 · float 누적으로 189~191 걸음이어도 30 걸음마다 여섯 번이다
        SW_EXPECT_EQUAL( 6, pEmitter->getEmitCount() );
    }
}

/**
 * @brief [GimmickFrameRateTest] 1 초 도화선의 드럼통은 5/6 초에는 아직이고 7/6 초에는 터졌다 — 30 · 60 · 144 Hz 모두
 * @details 변이: 주기 선언이 없으면 30 Hz 에서는 7/6 초(35 프레임)에도 남고, 144 Hz 에서는 5/6 초(120 프레임)에 이미 터진다.
 */
SW_TEST_CASE( GimmickFrameRateTest, FuseDelayIsTheSameAtEveryFrameRate )
{
    using Internal = TestGimmickFrameRateInternal;
    EventDispatcherSubsystem dispatcher; // 폭발 신호 이벤트도 틱 안에서 큐에 쌓인다(위 사례와 같다)
    SubsystemCollection      scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed<EventDispatcherSubsystem>( &dispatcher ) );
    game::ScopedGameScope scopedScope( scope );
    for ( const int32 frameRate : Internal::kFrameRates )
    {
        GameObjectManager manager;
        GameObject*       pBarrel = manager.createGameObject( hashed_string( "Barrel" ) );
        (void)pBarrel->addComponent<SceneComponent>();
        ExplosiveBarrelComponent* pBlast = pBarrel->addComponent<ExplosiveBarrelComponent>();
        SW_REQUIRE_NOT_NULL( pBlast );
        SW_REQUIRE_TRUE( Internal::setDuration( *pBlast, hashed_string( "_fuseTime" ), Duration::fromSeconds( 1.0 ) ) );
        manager.beginPlay();

        Internal::runFixedSteps( manager, frameRate, 50 );
        SW_EXPECT_FALSE( pBlast->hasExploded() );
        Internal::runFixedSteps( manager, frameRate, 20 );
        SW_EXPECT_TRUE( pBlast->hasExploded() );
    }
}

SW_TEST_FILE_END()
