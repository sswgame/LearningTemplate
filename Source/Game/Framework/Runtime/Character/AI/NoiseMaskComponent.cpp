#include "pch.h"

#include "Game/Framework/Runtime/Character/AI/NoiseMaskComponent.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

namespace sw
{
    bool NoiseMaskComponent::isMasked( const GameObjectManager& manager, const float3& position, float32 noiseRadius )
    {
        for ( const NoiseMaskComponent* pMask : manager.getComponentRegistry().getAll<NoiseMaskComponent>() )
        {
            const SceneComponent* pScene  = pMask->findOwnerScene();
            const bool            bSilent = pScene == nullptr || pMask->getOwner().isActiveInHierarchy() == false;
            if ( bSilent || noiseRadius > pMask->_loudness )
                continue;
            if ( float3::getDistance( pScene->getWorldPosition(), position ) <= pMask->_radius )
                return true;
        }
        return false;
    }
} // namespace sw
