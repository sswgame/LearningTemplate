#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Dispatch/DispatchStationComponent.h"

namespace sw
{
    DispatchStationComponent::DispatchStationComponent( GameObject& owner )
        : Component{ owner }
    {
        setCanEverTick( false );
    }
} // namespace sw
