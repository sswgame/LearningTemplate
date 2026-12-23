#include "pch.h"

#include "Game/Samples/Hub/Shooter3D/ShooterEffectComponent.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

namespace sw
{
    ShooterEffectComponent::ShooterEffectComponent( GameObject& owner )
        : Component{ owner }
        , _remaining{}
        , _bShowing{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void ShooterEffectComponent::activate( Duration lifetimeSeconds )
    {
        _remaining.start( lifetimeSeconds );
        _bShowing = SW_TRUE;
    }

    void ShooterEffectComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _bShowing == SW_FALSE )
            return;
        (void)_remaining.update( context.getDeltaTime() );
        if ( _remaining.isActive() )
            return;
        hide();
    }

    SpawnStateReset ShooterEffectComponent::resetToSpawnState()
    {
        if ( _bShowing == SW_TRUE )
            hide();
        _remaining.clear();
        return SpawnStateReset::Reset;
    }

    void ShooterEffectComponent::hide()
    {
        _bShowing            = SW_FALSE;
        MeshComponent* pMesh = getOwner().getComponent<MeshComponent>();
        if ( pMesh != nullptr )
            pMesh->setVisible( false );
    }
} // namespace sw
