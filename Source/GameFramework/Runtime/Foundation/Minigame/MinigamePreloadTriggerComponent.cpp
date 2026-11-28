#include "pch.h"

#include "GameFramework/Runtime/Foundation/Minigame/MinigamePreloadTriggerComponent.h"

#include "GameFramework/Runtime/Foundation/Minigame/MinigameSubsystem.h"
#include "GameFramework/Runtime/Foundation/Subsystem/GameSubsystems.h"

namespace sw
{
    MinigamePreloadTriggerComponent::MinigamePreloadTriggerComponent()
        : TriggerComponent( GameplayAuthority::Local )
        , _minigame{}
    {
    }

    bool MinigamePreloadTriggerComponent::onVolumeActivated( const GameObject& activator )
    {
        (void)activator;
        MinigameSubsystem* const pFlow = game::findSubsystem<MinigameSubsystem>();
        return pFlow != nullptr && pFlow->preload( _minigame.view() );
    }
} // namespace sw
