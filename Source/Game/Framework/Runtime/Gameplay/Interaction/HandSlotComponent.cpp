#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/HandSlotComponent.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"

#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

namespace sw
{
    HandSlotComponent::HandSlotComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void HandSlotComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        apply();
    }

    void HandSlotComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr || pPawn->wasNamedButtonTriggered( _swapButton ) == false )
            return;
        context.deferPostTickOnComponent( *this, []( HandSlotComponent& hands )
        { hands.swap(); } );
    }

    void HandSlotComponent::swap()
    {
        _bHoldingFlashlight = _bHoldingFlashlight == false;
        apply();
    }

    void HandSlotComponent::apply()
    {
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        if ( GameObject* const pFlashlight = pManager->resolveGameObject( _flashlight ) )
            pFlashlight->setActive( _bHoldingFlashlight );
        if ( GameObject* const pWeapon = pManager->resolveGameObject( _weapon ) )
            pWeapon->setActive( _bHoldingFlashlight == false );
    }
} // namespace sw
