#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/Farming/Component/FarmInteractionPointComponent.h"

namespace sw
{
    FarmInteractionPointComponent::FarmInteractionPointComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    FarmInteractionPointComponent::~FarmInteractionPointComponent() = default;
} // namespace sw
