#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/AbilityArena/Component/ArenaEnemyAIComponent.h"

#include "Engine/Object/GameObject/GameObject.h"

#include "Game/Framework/Kits/Genre/Action/AbilityArena/Component/ArenaGameModeComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

namespace sw
{
    namespace
    {
        struct ArenaEnemyAIComponentInternal
        {
            static constexpr BlackboardKey<float3>  kSelfPositionKey{ "SelfPosition" };
            static constexpr BlackboardKey<float3>  kTargetPositionKey{ "TargetPosition" };
            static constexpr BlackboardKey<float32> kTargetDistanceKey{ "TargetDistance" };
        };
    } // namespace

    ArenaEnemyAIComponent::ArenaEnemyAIComponent()
    {
        using Internal = ArenaEnemyAIComponentInternal;
        requireBehaviorTree();
        getBlackboard().declare( Internal::kSelfPositionKey, Internal::kTargetPositionKey, Internal::kTargetDistanceKey );
    }

    void ArenaEnemyAIComponent::updateBlackboard( const ControlFrameContext& context, const PawnComponent& pawn )
    {
        (void)context;
        const ArenaGameModeComponent* pGameMode = ArenaGameModeComponent::findForPawn( pawn );
        const GameObject*             pOwner    = pawn.getOwner();
        float3                        selfPosition{};
        float3                        targetPosition{};
        const bool                    bHasTarget = pGameMode != nullptr && pOwner != nullptr && pGameMode->findUnitPosition( pOwner->getHandle(), selfPosition ) &&
                                pGameMode->findNearestHostilePosition( pOwner->getHandle(), targetPosition );
        using Internal         = ArenaEnemyAIComponentInternal;
        Blackboard& blackboard = getBlackboard();
        if ( bHasTarget == false )
        {
            blackboard.clearValue( Internal::kSelfPositionKey );
            blackboard.clearValue( Internal::kTargetPositionKey );
            blackboard.clearValue( Internal::kTargetDistanceKey );
            return;
        }
        blackboard.set( Internal::kSelfPositionKey, selfPosition );
        blackboard.set( Internal::kTargetPositionKey, targetPosition );
        blackboard.set( Internal::kTargetDistanceKey, ( targetPosition - selfPosition ).getLength() );
    }
} // namespace sw
