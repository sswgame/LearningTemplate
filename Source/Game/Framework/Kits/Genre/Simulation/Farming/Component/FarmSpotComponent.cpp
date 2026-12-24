#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/Farming/Component/FarmSpotComponent.h"

namespace sw
{
    FarmSpotComponent::FarmSpotComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    FarmSpotComponent::~FarmSpotComponent() = default;
} // namespace sw
