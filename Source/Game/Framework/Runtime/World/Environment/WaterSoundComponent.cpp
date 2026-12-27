#include "pch.h"

#include "Game/Framework/Runtime/World/Environment/WaterSoundComponent.h"

#include "Engine/World/Environment/Water/WaterBodyComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"

namespace sw
{
    void WaterSoundComponent::onTick( TickContext& context )
    {
        SceneComponent::onTick( context );
        const float3              position = getWorldPosition();
        const WaterBodyComponent* pWater   = WaterBodyComponent::findWaterAt( context.getManager(), position._x, position._z );
        float32                   turbulence{ 0.0f };
        if ( pWater != nullptr )
        {
            const optional<float32> found = pWater->computeTurbulence( position._x, position._z );
            turbulence                    = found.has_value() ? *found : 0.0f;
        }
        _turbulence = turbulence;
        context.deferPostTickOnComponent( *this, []( WaterSoundComponent& sound )
        { sound.applyParameter(); } );
    }

    void WaterSoundComponent::applyParameter() const
    {
        GameSound::setObjectParameter( getOwner(), _parameter, _turbulence );
    }
} // namespace sw
