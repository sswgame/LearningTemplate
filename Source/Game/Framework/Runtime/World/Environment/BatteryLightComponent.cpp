#include "pch.h"

#include "Game/Framework/Runtime/World/Environment/BatteryLightComponent.h"

#include "Engine/Rendering/Visual/Component/LightComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

namespace sw
{
    BatteryLightComponent::BatteryLightComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void BatteryLightComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.forEachStep( *this, &BatteryLightComponent::useStep );
    }

    void BatteryLightComponent::useStep()
    {
        if ( _usedTime >= _batteryTime )
            return;
        _usedTime += kTickInterval;
        if ( _usedTime < _batteryTime )
            return;
        ++_emptyCount;
        LightComponent* const pLight = getOwner().getComponent<LightComponent>();
        if ( pLight != nullptr )
            pLight->setIntensity( 0.0f );
    }
} // namespace sw
