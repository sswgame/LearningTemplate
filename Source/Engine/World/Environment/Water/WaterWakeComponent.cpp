#include "pch.h"

#include "Engine/World/Environment/Water/WaterWakeComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Environment/Water/WaterBodyComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

namespace sw
{
    WaterWakeComponent::WaterWakeComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    bool WaterWakeComponent::isNearSurface( float32 height, float32 surfaceHeight ) const
    {
        return MathUtil::abs( height - surfaceHeight ) <= _surfaceReach;
    }

    void WaterWakeComponent::collectDrawData( const GameObjectManager& manager, vector<WaterWakeDrawData>& outList )
    {
        outList.clear();
        for ( const WaterWakeComponent* pWake : manager.getComponentRegistry().getAll<WaterWakeComponent>() )
        {
            const SceneComponent* pScene  = pWake != nullptr ? pWake->getOwner().getPrimarySceneComponent() : nullptr;
            const bool            bHidden = pScene == nullptr || pWake->isPendingDestroy();
            if ( bHidden || pWake->isActiveInHierarchy() == false )
                continue;
            const float3 position = pScene->getWorldPosition();
            float32      surfaceHeight{ 0.0f };
            float3       flowVelocity{};
            const bool   bOnWater = WaterBodyComponent::findSurfaceAt( manager, position._x, position._z, surfaceHeight, flowVelocity ) != nullptr;
            if ( bOnWater == false || pWake->isNearSurface( position._y, surfaceHeight ) == false )
                continue;
            WaterWakeDrawData& data = outList.emplace_back();
            data._key               = pWake->getComponentID();
            data._position          = position;
            data._radius            = pWake->_radius;
            data._depth             = pWake->_depth;
            data._foam              = pWake->_foam;
            data._fullSpeed         = pWake->_fullSpeed;
        }
    }
} // namespace sw
