#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Match/TicketCounterComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Gameplay/Match/CapturePointComponent.h"
#include "Game/Framework/Runtime/Gameplay/Match/ObjectiveUtil.h"

namespace sw
{
    TicketCounterComponent::TicketCounterComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void TicketCounterComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _firstTickets  = _startTickets;
        _secondTickets = _startTickets;
    }

    void TicketCounterComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.forEachStep( *this, &TicketCounterComponent::queueStep );
        context.deferPostTickOnComponent( *this, []( TicketCounterComponent& board, GameObjectManager& manager )
        { board.advance( manager ); } );
    }

    void TicketCounterComponent::advance( GameObjectManager& manager )
    {
        int32 firstOwned  = 0;
        int32 secondOwned = 0;
        manager.forEachActiveRegistered<CapturePointComponent>( _listPointScratch, [&firstOwned, &secondOwned]( CapturePointComponent& point )
        {
            if ( point.getOwnerTeam() == 0 )
                ++firstOwned;
            else if ( point.getOwnerTeam() == 1 )
                ++secondOwned;
        } );

        const float32 perStep = _drainPerSecond * kTickInterval.toSecondsFloat32();
        for ( ; _pendingStepCount > 0; --_pendingStepCount )
        {
            if ( _losingTeam != kNoTeam )
                continue;
            _firstDrain.add( perStep * static_cast<float32>( ObjectiveUtil::computeTicketGap( firstOwned, secondOwned ) ) );
            _secondDrain.add( perStep * static_cast<float32>( ObjectiveUtil::computeTicketGap( secondOwned, firstOwned ) ) );
            _firstTickets  = MathUtil::max( 0, _firstTickets - _firstDrain.takeWhole() );
            _secondTickets = MathUtil::max( 0, _secondTickets - _secondDrain.takeWhole() );
            if ( _firstTickets <= 0 )
                _losingTeam = 0;
            else if ( _secondTickets <= 0 )
                _losingTeam = 1;
        }
    }
} // namespace sw
