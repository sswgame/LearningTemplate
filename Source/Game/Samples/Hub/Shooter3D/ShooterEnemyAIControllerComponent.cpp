#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/Control/Controller/AIControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterEnemyComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class ShooterEnemyAIControllerComponent
     * @brief 적 폰(`prefabs/shooter_3d/quad_shell.prefab.xml` · `trilobite.prefab.xml` — `_autoPossess AI`)이 플레이를 시작하면 조종 시스템이 `prefabs/shooter_3d/enemy_ai.prefab.xml` 로 세워 빙의시킵니다.
     * @details 쫓는 동안 트리가 플레이어 발로 `ai.moveTo` 합니다 — 같은 오브젝트의 내비메시 에이전트(`SteerOnly`)가 경로 · 이웃 비키기로 속도를 내고,
     *          그것이 이동 의도가 되어 몸 이동(`ShooterBodyMovementComponent`)이 움직입니다. 휘두르기 간격 · 맞는 시각은 폰의 규칙입니다.
     *          블랙보드: `PlayerFeet`(위치) · `PlayerDistance`(수평 m) · `Reach`(공격을 시작하는 거리 — 손 닿는 거리, 연사가 있는 적은 사거리) · `StopDistance`(손 닿는 거리 x 멈춤 비율) · `PlayerAlive`,
     *          몸의 단계(`ShooterEnemyPhase`)는 참거짓 `Rising` · `Chasing` · `Attacking` · `Staggered` · `Dying` 중 하나만 참이다. 디렉터가 없거나 적이 죽었으면 `PlayerFeet` 를 지운다.
     *          폰 상태 · 플레이어 자리는 디렉터가 앞 프레임에 적은 것을 읽습니다(조종 단계 — 틱 전, 게임 스레드).
     */
    REFLECT( Category = "Shooter", DisplayName = "Shooter Enemy AI Controller", Tooltip = "Skeleton AI: senses the player and its body phase; its behavior tree chases and holds Attack inside reach" )
    class ShooterEnemyAIControllerComponent : public AIControllerComponent
    {
    private:
        static constexpr BlackboardKey<float3>  kPlayerFeetKey{ "PlayerFeet" };
        static constexpr BlackboardKey<float32> kPlayerDistanceKey{ "PlayerDistance" };
        static constexpr BlackboardKey<float32> kReachKey{ "Reach" };
        static constexpr BlackboardKey<float32> kStopDistanceKey{ "StopDistance" };
        static constexpr BlackboardKey<bool>    kPlayerAliveKey{ "PlayerAlive" };
        static constexpr BlackboardKey<bool>    kRisingKey{ "Rising" };
        static constexpr BlackboardKey<bool>    kChasingKey{ "Chasing" };
        static constexpr BlackboardKey<bool>    kAttackingKey{ "Attacking" };
        static constexpr BlackboardKey<bool>    kStaggeredKey{ "Staggered" };
        static constexpr BlackboardKey<bool>    kDyingKey{ "Dying" };

    public:
        REFLECT_BODY();

        explicit ShooterEnemyAIControllerComponent( GameObject& owner );
        ~ShooterEnemyAIControllerComponent() override = default;

    protected:
        void updateBlackboard( const ControlFrameContext& context, const PawnComponent& pawn ) override;
    };

    ShooterEnemyAIControllerComponent::ShooterEnemyAIControllerComponent( GameObject& owner )
        : AIControllerComponent{ owner }
    {
        requireBehaviorTree();
        getBlackboard().declare( kPlayerFeetKey, kPlayerDistanceKey, kReachKey, kStopDistanceKey, kPlayerAliveKey, kRisingKey,
                                 kChasingKey, kAttackingKey, kStaggeredKey, kDyingKey );
    }

    void ShooterEnemyAIControllerComponent::updateBlackboard( const ControlFrameContext& /*context*/, const PawnComponent& pawn )
    {
        Blackboard&                     blackboard = getBlackboard();
        const GameObjectManager*        pManager   = pawn.findManager();
        const ShooterEnemyComponent*    pEnemy     = pawn.getOwner().getComponent<ShooterEnemyComponent>();
        const ShooterGameModeComponent* pGameMode =
            pManager != nullptr && pEnemy != nullptr ? GameModeComponent::resolve<ShooterGameModeComponent>( *pManager, pEnemy->getGameMode() ) : nullptr;
        const ShooterPlayerView* pTarget = pGameMode != nullptr ? pGameMode->findNearestPlayer( pEnemy->getPosition() ) : nullptr;
        if ( pTarget == nullptr || pEnemy->isAlive() == false )
        {
            blackboard.clearValue( kPlayerFeetKey );
            return;
        }
        const AbsolutePosition& target = pTarget->_feet;
        blackboard.set( kPlayerFeetKey, pManager->getWorldOrigin().toLocal( target ) ); // 이동 · 시선은 씬 자리다
        blackboard.set( kPlayerDistanceKey, float3::getHorizontalDistance( target._value, pEnemy->getPosition()._value ) );
        blackboard.set( kReachKey, pEnemy->getAttackRange() ); // 연사가 있는 적은 사거리부터 Attack 을 누른다 — 휘두를지 쏠지는 폰의 규칙이 거리로 정한다
        blackboard.set( kStopDistanceKey, pEnemy->getReach() * pEnemy->getStopFraction() );
        blackboard.set( kPlayerAliveKey, pTarget->_bAlive == SW_TRUE );
        const ShooterEnemyPhase phase = pEnemy->getPhase();
        blackboard.set( kRisingKey, phase == ShooterEnemyPhase::Rising );
        blackboard.set( kChasingKey, phase == ShooterEnemyPhase::Chasing );
        blackboard.set( kAttackingKey, phase == ShooterEnemyPhase::Attacking );
        blackboard.set( kStaggeredKey, phase == ShooterEnemyPhase::Staggered );
        blackboard.set( kDyingKey, phase == ShooterEnemyPhase::Dying );
    }
} // namespace sw

#include "ShooterEnemyAIControllerComponent.cpp.gen.inl"
