/**
 * @file ArenaCompanionAIComponent.cpp
 * @brief 아레나의 동료 · 펫 AI 조종자입니다. 편성 규칙은 `CompanionAIControllerComponent`, 그 위에 적 감각과 주인(플레이어 몸)을 얹습니다.
 */
#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Kits/Genre/Action/AbilityArena/Component/ArenaEnemyAIComponent.h"
#include "Game/Framework/Kits/Genre/Action/AbilityArena/Component/ArenaGameModeComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Party/CompanionAIControllerComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class ArenaCompanionAIComponent
     * @brief 주인은 지금 플레이어 몸이다(부활하면 옮긴다). 블랙보드에 적 감각(`ArenaEnemyAIComponent` 와 같은 칸)을 더합니다. 판단은 `companion.bt.xml` · `pet.bt.xml` 입니다.
     */
    REFLECT( Category = "AbilityArena", DisplayName = "Arena Companion AI", Tooltip = "Companion or pet in the arena: follows the player, senses hostiles; its behavior tree decides" )
    class ArenaCompanionAIComponent : public CompanionAIControllerComponent
    {
    public:
        REFLECT_BODY();

        explicit ArenaCompanionAIComponent( GameObject& owner );
        ~ArenaCompanionAIComponent() override = default;

    protected:
        void updateBlackboard( const ControlFrameContext& context, const PawnComponent& pawn ) override;
    };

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
            ArenaEnemyAIComponent::clearTargetSense( blackboard );
    }
} // namespace sw

#include "ArenaCompanionAIComponent.cpp.gen.inl"
