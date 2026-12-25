#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/TrafficLaneComponent.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/World/Spline/SplineComponent.h"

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

    const SplinePath* TrafficLaneComponent::findPath( const GameObject* pLane )
    {
        const SplineComponent* pSpline = pLane != nullptr ? pLane->getComponent<SplineComponent>() : nullptr;
        return pSpline != nullptr && pSpline->getWorldPath().isValid() ? &pSpline->getWorldPath() : nullptr;
    }
} // namespace sw
