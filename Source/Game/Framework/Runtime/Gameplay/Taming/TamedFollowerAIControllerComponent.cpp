#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Taming/TamedFollowerAIControllerComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/AI/AIStimulusSourceComponent.h"
#include "Game/Framework/Runtime/Character/Combat/FlashReactionComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Taming/TameableComponent.h"

namespace sw
{
    namespace
    {
        struct TamedFollowerAIControllerComponentInternal
        {
            static constexpr BlackboardKey<float3>  kTargetPositionKey{ "TargetPosition" };
            static constexpr BlackboardKey<float32> kTargetDistanceKey{ "TargetDistance" };
        };
    } // namespace

    TamedFollowerAIControllerComponent::TamedFollowerAIControllerComponent( GameObject& owner )
        : FollowOwnerAIControllerComponent{ owner }
        , _perception{}
    {
        using Internal = TamedFollowerAIControllerComponentInternal;
        getBlackboard().declare( Internal::kTargetPositionKey, Internal::kTargetDistanceKey );
    }

    void TamedFollowerAIControllerComponent::updateBlackboard( const ControlFrameContext& context, const PawnComponent& pawn )
    {
        using Internal = TamedFollowerAIControllerComponentInternal;
        FollowOwnerAIControllerComponent::updateBlackboard( context, pawn );
        const GameObjectManager* const         pManager    = pawn.findManager();
        const SceneComponent* const            pRoot       = pawn.findOwnerScene();
        const TameableComponent* const         pTameable   = pawn.getOwner().getComponent<TameableComponent>();
        const AIStimulusSourceComponent* const pStimulus   = pawn.getOwner().getComponent<AIStimulusSourceComponent>();
        const AIPerceivedTarget*               pNearest    = nullptr;
        const bool                             bCanSense   = pManager != nullptr && pRoot != nullptr && pStimulus != nullptr;
        const bool                             bObedient   = pTameable != nullptr && pTameable->isObedient();
        const optional<float32>                healthRatio = pTameable != nullptr ? pTameable->findHealthRatio() : nullopt;
        const bool                             bDowned     = healthRatio.has_value() && *healthRatio <= 0.0f;
        const PartyOrder                       order       = pTameable != nullptr ? pTameable->getOrder() : PartyOrder::Attack;
        const bool                             bStay       = bDowned || order == PartyOrder::Wait;
        if ( bStay )
            holdPosition( pawn );
        const bool bHunt = bObedient && bStay == false;
        if ( bCanSense && bHunt )
        {
            const float3  feet = pRoot->getWorldPosition();
            const float32 yaw  = pawn.getIntent()._controlYaw;
            const float3  eye{ feet._x, feet._y + _eyeHeight, feet._z };
            _perception.setSettings( _perceptionSettings );
            FlashReactionComponent::applyTo( _perception, pawn.getOwner() );
            _perception.sense( *pManager, pStimulus->getTeam(), eye, float3{ MathUtil::sin( yaw ), 0.0f, MathUtil::cos( yaw ) }, nullptr, context._deltaTime.count() );
            float32 nearestDistance = MathUtil::kMaxFloat;
            for ( const AIPerceivedTarget& target : _perception.getTargets() )
            {
                const GameObject* const             pObject  = pManager->findGameObjectByID( target._id );
                const AbilitySystemComponent* const pAbility = pObject != nullptr ? pObject->getComponent<AbilitySystemComponent>() : nullptr;
                // 때릴 체력이 없거나 쓰러진 것은 적으로 치지 않는다.
                HealthReading reading;
                reading._bHasHealth = SW_FALSE; // 기본값은 체력이 있는 것이다
                if ( pAbility != nullptr )
                    reading = pAbility->getHealthReading();
                const bool    bAlive   = reading._bHasHealth == SW_TRUE && reading._bDead == SW_FALSE;
                const float32 distance = float3::getHorizontalDistance( feet, target._lastKnownPosition );
                const bool    bEnemy   = target._bSeen == SW_TRUE && bAlive;
                const bool    bTooFar  = order == PartyOrder::Follow && distance > _guardRadius;
                const bool    bIgnored = bEnemy == false || bTooFar;
                if ( bIgnored || distance >= nearestDistance )
                    continue;
                nearestDistance = distance;
                pNearest        = &target;
            }
        }
        else
        {
            _perception.clearAll();
        }

        Blackboard& blackboard = getBlackboard();
        if ( pNearest == nullptr )
        {
            blackboard.clearValue( Internal::kTargetPositionKey );
            blackboard.clearValue( Internal::kTargetDistanceKey );
            return;
        }
        const float3 feet = pRoot->getWorldPosition();
        blackboard.set( Internal::kTargetPositionKey, float3{ pNearest->_lastKnownPosition._x, feet._y, pNearest->_lastKnownPosition._z } );
        blackboard.set( Internal::kTargetDistanceKey, float3::getHorizontalDistance( feet, pNearest->_lastKnownPosition ) );
    }
} // namespace sw
