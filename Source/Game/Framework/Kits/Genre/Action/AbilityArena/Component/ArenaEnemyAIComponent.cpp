#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/AbilityArena/Component/ArenaEnemyAIComponent.h"

#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Kits/Genre/Action/AbilityArena/Component/ArenaGameModeComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

namespace sw
{
    ArenaEnemyAIComponent::ArenaEnemyAIComponent( GameObject& owner )
        : AIControllerComponent{ owner }
    {
        requireBehaviorTree();
        getBlackboard().declare( kSelfPositionKey, kTargetPositionKey, kTargetDistanceKey );
    }

    bool ArenaEnemyAIComponent::writeTargetSense( Blackboard& blackboard, const ArenaGameModeComponent& gameMode, GameObjectHandle self )
    {
        float3 selfPosition{};
        if ( gameMode.tryGetUnitPosition( self, selfPosition ) == false )
            return false;
        blackboard.set( kSelfPositionKey, selfPosition );
        float3 targetPosition{};
        if ( gameMode.tryGetNearestHostilePosition( self, targetPosition ) )
        {
            blackboard.set( kTargetPositionKey, targetPosition );
            blackboard.set( kTargetDistanceKey, float3::getDistance( selfPosition, targetPosition ) );
        }
        else
        {
            clearTargetSense( blackboard );
        }
        return true;
    }

    void ArenaEnemyAIComponent::clearTargetSense( Blackboard& blackboard )
    {
        blackboard.clearValue( kTargetPositionKey );
        blackboard.clearValue( kTargetDistanceKey );
    }

    void ArenaEnemyAIComponent::updateBlackboard( const ControlFrameContext& /*context*/, const PawnComponent& pawn )
    {
        const ArenaGameModeComponent* pGameMode  = ArenaGameModeComponent::findForUnit( pawn );
        const GameObject&             owner      = pawn.getOwner();
        Blackboard&                   blackboard = getBlackboard();
        const bool                    bWritten   = pGameMode != nullptr && writeTargetSense( blackboard, *pGameMode, owner.getHandle() );
        if ( bWritten == false )
        {
            blackboard.clearValue( kSelfPositionKey );
            clearTargetSense( blackboard );
        }
    }
} // namespace sw
