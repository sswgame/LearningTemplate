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
        , _swapIndex{}
    {
    }

    void HandSlotComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _swapIndex = PawnComponent::findOwnerButton( *this, _swapButton );
        apply();
    }

    void HandSlotComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr || pPawn->wasButtonTriggered( _swapIndex ) == false )
            return;
        context.deferPostTickOnComponent( *this, []( HandSlotComponent& hands )
        { hands.swap(); } );
    }

    void HandSlotComponent::swap()
    {
        _bFlashlight = _bFlashlight == false;
        apply();
    }

    void HandSlotComponent::apply()
    {
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        if ( GameObject* const pFlashlight = pManager->resolveGameObject( _flashlight ) )
            pFlashlight->setActive( _bFlashlight );
        if ( GameObject* const pWeapon = pManager->resolveGameObject( _weapon ) )
            pWeapon->setActive( _bFlashlight == false );
    }
} // namespace sw
