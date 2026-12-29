#include "pch.h"

#include "Game/Samples/Hub/FeatureDemo/MeleeStrikeDemoComponent.h"

#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Character/AI/AIStimulusSourceComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"

namespace sw
{
    MeleeStrikeDemoComponent::MeleeStrikeDemoComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void MeleeStrikeDemoComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        _remainingSeconds                   = MathUtil::max( _remainingSeconds - context.getDeltaTime().count(), 0.0f );
        const PawnComponent* const pPawn    = getOwner().getComponent<PawnComponent>();
        const bool                 bPressed = pPawn != nullptr && pPawn->isButtonDown( pPawn->findButton( _button ) );
        if ( bPressed == false || _remainingSeconds > 0.0f )
            return;
        _remainingSeconds = _cooldown.toSecondsFloat32();
        // 사거리 안에 적이 없으면 헛친 것이라 결과를 버린다.
        context.deferPostTickOnComponent( *this, []( MeleeStrikeDemoComponent& self, GameObjectManager& )
        { (void)self.strike(); } );
    }

    bool MeleeStrikeDemoComponent::strike()
    {
        GameObjectManager* const               pManager = findMutableManager();
        const SceneComponent* const            pRoot    = findOwnerScene();
        const AIStimulusSourceComponent* const pOwn     = getOwner().getComponent<AIStimulusSourceComponent>();
        const bool                             bPlaced  = pRoot != nullptr && pOwn != nullptr;
        if ( pManager == nullptr || bPlaced == false )
            return false;
        const float3       feet = pRoot->getWorldPosition();
        vector<AIStimulus> listStimulus;
        vector<Component*> listKey;
        AIStimulusSourceComponent::collectStimuli( *pManager, pOwn->getTeam(), feet, _reach, 1.0f, listStimulus, listKey );

        const GameObject* pTarget         = nullptr;
        float32           nearestDistance = _reach;
        for ( const AIStimulus& stimulus : listStimulus )
        {
            const GameObject* const             pObject  = pManager->findGameObjectByID( stimulus.getID() );
            const AbilitySystemComponent* const pAbility = pObject != nullptr ? pObject->getComponent<AbilitySystemComponent>() : nullptr;
            const bool                          bLiving  = pAbility != nullptr && pAbility->getHealthReading()._bDead == SW_FALSE;
            if ( stimulus.getType() != AIStimulusType::Sight || bLiving == false )
                continue;
            const float32 distance = float3::getHorizontalDistance( feet, stimulus.getPosition() );
            if ( distance > nearestDistance )
                continue;
            nearestDistance = distance;
            pTarget         = pObject;
        }
        if ( pTarget == nullptr )
            return false;
        GimmickUtil::applyDamage( *pTarget, &getOwner(), hashed_string( "Melee" ), _damage );
        return true;
    }
} // namespace sw
