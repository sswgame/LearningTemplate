#include "pch.h"

#include "Game/Framework/Client/View/RadioComponent.h"

#include "Engine/Audio/Component/AudioEmitterComponent.h"
#include "Engine/Audio/Interface/ISoundPlayer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

namespace sw
{
    RadioComponent::RadioComponent( GameObject& owner )
        : Component{ owner }
        , _dialIndex{}
    {
        setCanEverTick( false );
    }

    void RadioComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _dialIndex = PawnComponent::findOwnerButton( *this, _dialButton );
        setCanEverTick( _dialIndex.has_value() );
    }

    void RadioComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr || pPawn->wasButtonTriggered( _dialIndex ) == false )
            return;
        context.deferPostTickOnComponent( *this, []( RadioComponent& self, GameObjectManager& )
        { self.turnDial(); } );
    }

    void RadioComponent::turnDial()
    {
        _station                              = computeNextStation( _station, static_cast<int32>( _listStation.size() ) );
        AudioEmitterComponent* const pEmitter = getOwner().getComponent<AudioEmitterComponent>();
        if ( pEmitter == nullptr )
            return;
        pEmitter->stopAll( ISoundPlayer::kEventFade );
        if ( _station > 0 )
            (void)pEmitter->post( _listStation[static_cast<size_t>( _station - 1 )] );
    }
} // namespace sw
