#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/AbilityArena/Component/ArenaEnemyAIComponent.h"

#include "Engine/Object/GameObject/GameObject.h"

#include "Game/Framework/Kits/Genre/Action/AbilityArena/Component/ArenaGameModeComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

namespace sw
{
    ArenaEnemyAIComponent::ArenaEnemyAIComponent()
    {
        requireBehaviorTree();
        getBlackboard().declare( kSelfPositionKey, kTargetPositionKey, kTargetDistanceKey );
    }

    bool ArenaEnemyAIComponent::writeTargetSense( Blackboard& blackboard, const ArenaGameModeComponent& gameMode, GameObjectHandle self )
    {
        float3 selfPosition{};
        if ( gameMode.findUnitPosition( self, selfPosition ) == false )
            return false;
        blackboard.set( kSelfPositionKey, selfPosition );
        float3 targetPosition{};
        if ( gameMode.findNearestHostilePosition( self, targetPosition ) )
        {
            blackboard.set( kTargetPositionKey, targetPosition );
            blackboard.set( kTargetDistanceKey, float3::getDistance( selfPosition, targetPosition ) );
        }
        else
        {
            blackboard.clearValue( kTargetPositionKey );
            blackboard.clearValue( kTargetDistanceKey );
        }
        return true;
    }

    void ArenaEnemyAIComponent::updateBlackboard( const ControlFrameContext& context, const PawnComponent& pawn )
    {
        (void)context;
        const ArenaGameModeComponent* pGameMode  = ArenaGameModeComponent::findForUnit( pawn );
        const GameObject*             pOwner     = pawn.getOwner();
        Blackboard&                   blackboard = getBlackboard();
        const bool                    bWritten   = pGameMode != nullptr && pOwner != nullptr && writeTargetSense( blackboard, *pGameMode, pOwner->getHandle() );
        if ( bWritten == false )
        {
            blackboard.clearValue( kSelfPositionKey );
            blackboard.clearValue( kTargetPositionKey );
            blackboard.clearValue( kTargetDistanceKey );
        }
    }
} // namespace sw
