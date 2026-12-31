#include "pch.h"

#include "Engine/World/Environment/Rain/RainOcclusionComponent.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

namespace sw
{
    RainOcclusionComponent::RainOcclusionComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    bool RainOcclusionComponent::tryGetRainOcclusion( const GameObjectManager& manager, RainOcclusionSettings& outSettings )
    {
        outSettings                          = RainOcclusionSettings{};
        const RainOcclusionComponent* pFound = manager.getComponentRegistry().findUniqueActive<RainOcclusionComponent>();
        if ( pFound == nullptr )
            return false;
        outSettings                 = pFound->_settings;
        outSettings._bCoverSurfaces = SW_TRUE;
        return true;
    }
} // namespace sw
