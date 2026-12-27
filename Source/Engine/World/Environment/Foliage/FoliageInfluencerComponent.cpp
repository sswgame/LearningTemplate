#include "pch.h"

#include "Engine/World/Environment/Foliage/FoliageInfluencerComponent.h"

#include "Core/Algorithm/NearestTracker.h"

#include "Engine/Rendering/Graphics/Material/MaterialGlobals.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

namespace sw
{
    void FoliageInfluencerComponent::collectNearest( const GameObjectManager& manager, const float3& viewPosition, MaterialGlobals& inoutGlobals )
    {
        NearestList<float4, MaterialGlobals::kFoliageInfluencerCount> nearest;
        for ( const FoliageInfluencerComponent* pInfluencer : manager.getComponentRegistry().getAll<FoliageInfluencerComponent>() )
        {
            const bool bInactiveInfluencer = pInfluencer->isPendingDestroy() || pInfluencer->isActiveInHierarchy() == false || pInfluencer->_radius <= 0.0f;
            if ( bInactiveInfluencer )
                continue;
            const float3 center = pInfluencer->getWorldPosition();
            nearest.offer( ( center - viewPosition ).getLengthSquared(), float4{ center._x, center._y, center._z, pInfluencer->_radius } );
        }
        for ( uint32 slot = 0; slot < MaterialGlobals::kFoliageInfluencerCount; ++slot )
        {
            inoutGlobals.getFoliageInfluencer( slot ) = slot < nearest.size() ? nearest[slot] : float4{ 0.0f, 0.0f, 0.0f, 0.0f };
        }
    }
} // namespace sw
