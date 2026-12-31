/**
 * @file TamedFollowerAIControllerComponent.h
 * @brief 길든 생물의 조종자입니다. 따라오기(`FollowOwnerAIControllerComponent`) 위에 적 감각을 더합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Game/Framework/Runtime/Character/AI/AIPerception.h"
#include "Game/Framework/Runtime/Character/Control/Controller/FollowOwnerAIControllerComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class TamedFollowerAIControllerComponent
     * @brief 블랙보드에 바탕의 값(`FollowPosition` · `OwnerDistance` · `Called`)과 `TargetPosition` · `TargetDistance`(보이는 가장 가까운 산 적)를 냅니다.
     * @details 자기 팀은 폰 오브젝트의 `AIStimulusSourceComponent` 팀입니다. 생물이 충성스럽지 않으면(`TameableComponent::isObedient`) 적을 내지 않아 따라오기만 합니다.
     *          판단은 행동 트리 데이터입니다.
     */
    REFLECT( Category = "AI", DisplayName = "Tamed Follower AI Controller", Tooltip = "Follows the tamer and senses enemies while the creature is loyal enough" )
    class SW_GAME_API TamedFollowerAIControllerComponent : public FollowOwnerAIControllerComponent
    {
    public:
        REFLECT_BODY();

        explicit TamedFollowerAIControllerComponent( GameObject& owner );
        ~TamedFollowerAIControllerComponent() override = default;

    protected:
        void updateBlackboard( const ControlFrameContext& context, const PawnComponent& pawn ) override;

    private:
        PROPERTY( Category = "Perception", DisplayName = "Eye Height", Min = 0.0, Units = m )
        float32 _eyeHeight{ 1.0f };
        PROPERTY( Category = "Perception", DisplayName = "Guard Radius", Tooltip = "With the follow order only enemies within this range are engaged", Min = 0.0, Units = m, Meta = "Shape=None" )
        float32 _guardRadius{ 4.0f };
        PROPERTY( Category = "Perception", DisplayName = "Senses" )
        AIPerceptionSettings _perceptionSettings{};
        PROPERTY( NoSave )
        AIPerception _perception;
    };
} // namespace sw
