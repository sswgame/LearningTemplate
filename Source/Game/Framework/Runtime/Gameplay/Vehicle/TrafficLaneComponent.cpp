#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/TrafficLaneComponent.h"

#include "Engine/World/Object/GameObject/Tick/TickContext.h"

namespace sw
{
    TrafficLaneComponent::TrafficLaneComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void TrafficLaneComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        _clock += context.getDeltaTime().count();
    }
} // namespace sw
