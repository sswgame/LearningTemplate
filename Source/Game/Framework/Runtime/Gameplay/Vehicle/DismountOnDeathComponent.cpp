#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/DismountOnDeathComponent.h"

#include "Engine/World/Character/Socket/SocketAttachmentComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"

#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleSeatComponent.h"

namespace sw
{
    DismountOnDeathComponent::DismountOnDeathComponent( GameObject& owner )
        : Component{ owner }
        , _movementSuspension{}
        , _bFallen{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void DismountOnDeathComponent::onHealthChanged( const HealthChangedEvent& event )
    {
        const GameObjectManager* pManager        = findManager();
        const bool               bResetAfterFall = event._type == HealthChangeType::Reset && _bFallen == SW_TRUE;
        if ( pManager != nullptr && bResetAfterFall )
        {
            pManager->executeOrDeferPostTickOnComponent( *this, []( DismountOnDeathComponent& component )
            { component.resumeAfterFall(); } );
        }
        if ( pManager != nullptr && event._type == HealthChangeType::Died )
        {
            pManager->executeOrDeferPostTickOnComponent( *this, []( DismountOnDeathComponent& component )
            { component.forceDismount(); } );
        }
    }

    void DismountOnDeathComponent::onUnregister( GameObjectManager& manager )
    {
        // 조종 시스템이 없으면 씬을 비우는 중이다. 좌석도 곧 사라지므로 할 일이 없다.
        const GameObject& owner = getOwner();
        if ( ControlSystem::find( manager ) != nullptr )
            VehicleSeatComponent::releaseGoneOccupant( manager, owner.getHandle() );
        Component::onUnregister( manager );
    }

    void DismountOnDeathComponent::forceDismount()
    {
        PawnComponent* pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn != nullptr )
            (void)VehicleSeatComponent::dismount( *pPawn, true );
    }

    void DismountOnDeathComponent::holdFall( Subscription&& suspension )
    {
        _bFallen            = SW_TRUE;
        _movementSuspension = std::move( suspension );
    }

    void DismountOnDeathComponent::resumeAfterFall()
    {
        if ( _bFallen == SW_FALSE )
            return;
        _bFallen = SW_FALSE;
        if ( SocketAttachmentComponent* const pBinding = getOwner().getComponent<SocketAttachmentComponent>() )
            pBinding->endPhysics();
        _movementSuspension.reset();
    }
} // namespace sw
