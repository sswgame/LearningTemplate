#include "pch.h"

#include "Engine/Environment/Rain/RainOcclusionComponent.h"

#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"

namespace sw
{
    RainOcclusionComponent::RainOcclusionComponent() = default;

    RainOcclusionSettings RainOcclusionComponent::makeSettings() const
    {
        return _settings;
    }

    bool RainOcclusionComponent::findRainOcclusion( const GameObjectManager& manager, RainOcclusionSettings& outSettings )
    {
        outSettings                          = RainOcclusionSettings{};
        const RainOcclusionComponent* pFound = manager.getComponentRegistry().findUnique<RainOcclusionComponent>( []( const RainOcclusionComponent& rain )
        { return rain.isPendingDestroy() == false && rain.isActiveInHierarchy(); } );
        if ( pFound == nullptr )
            return false;
        outSettings = pFound->makeSettings();
        return true;
    }
} // namespace sw
