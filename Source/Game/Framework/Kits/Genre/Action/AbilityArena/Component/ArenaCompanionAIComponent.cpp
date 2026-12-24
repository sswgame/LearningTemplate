#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/AbilityArena/Component/ArenaCompanionAIComponent.h"

#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Kits/Genre/Action/AbilityArena/Component/ArenaEnemyAIComponent.h"
#include "Game/Framework/Kits/Genre/Action/AbilityArena/Component/ArenaGameModeComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

namespace sw
{
    ArenaCompanionAIComponent::ArenaCompanionAIComponent( GameObject& owner )
        : CompanionAIControllerComponent{ owner }
    {
        getBlackboard().declare( ArenaEnemyAIComponent::kSelfPositionKey, ArenaEnemyAIComponent::kTargetPositionKey, ArenaEnemyAIComponent::kTargetDistanceKey );
    }

    void ArenaCompanionAIComponent::updateBlackboard( const ControlFrameContext& context, const PawnComponent& pawn )
    {
        const ArenaGameModeComponent* pGameMode = ArenaGameModeComponent::findForUnit( pawn );
        if ( pGameMode != nullptr && pGameMode->getPlayerObject().isValid() )
            setOwnerObject( pGameMode->getPlayerObject() );
        CompanionAIControllerComponent::updateBlackboard( context, pawn );
        Blackboard& blackboard = getBlackboard();
        if ( blackboard.isSet( ArenaEnemyAIComponent::kTargetPositionKey ) )
            return; // 지목한 대상(기반이 적었다)이 가장 가까운 적보다 앞선다
        const bool bWritten = pGameMode != nullptr && ArenaEnemyAIComponent::writeTargetSense( blackboard, *pGameMode, pawn.getOwner().getHandle() );
        if ( bWritten == false )
        {
            blackboard.clearValue( ArenaEnemyAIComponent::kTargetPositionKey );
            blackboard.clearValue( ArenaEnemyAIComponent::kTargetDistanceKey );
        }
    }
} // namespace sw
