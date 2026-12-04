#include "pch.h"

#include "Game/Framework/Runtime/Foundation/Minigame/MinigamePreloadTriggerComponent.h"

#include "Game/Framework/Runtime/Foundation/Minigame/MinigameSubsystem.h"
#include "Game/Framework/Runtime/Foundation/Subsystem/GameSubsystems.h"

namespace sw
{
    MinigamePreloadTriggerComponent::MinigamePreloadTriggerComponent()
        : TriggerComponent( GameplayAuthority::Local )
    {
    }

    bool MinigamePreloadTriggerComponent::onVolumeActivated( const GameObject& activator )
    {
        (void)activator;
        MinigameSubsystem* const pFlow = game::findSubsystem<MinigameSubsystem>();
        return pFlow != nullptr && pFlow->preload( _minigame.view() );
    }
} // namespace sw
