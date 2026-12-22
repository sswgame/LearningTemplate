#include "pch.h"

#include "Engine/Environment/Rain/RainOcclusionComponent.h"

#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"

namespace sw
{
    RainOcclusionComponent::RainOcclusionComponent() = default;

    bool RainOcclusionComponent::findRainOcclusion( const GameObjectManager& manager, RainOcclusionSettings& outSettings )
    {
        outSettings                          = RainOcclusionSettings{};
        const RainOcclusionComponent* pFound = manager.getComponentRegistry().findUniqueActive<RainOcclusionComponent>();
        if ( pFound == nullptr )
            return false;
        outSettings = pFound->_settings;
        return true;
    }
} // namespace sw
