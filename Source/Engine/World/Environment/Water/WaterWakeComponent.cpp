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

    optional<float3> WaterWakeComponent::findSurfacePosition() const
    {
        const GameObjectManager* const pManager = findManager();
        const SceneComponent* const    pScene   = findOwnerScene();
        const bool                     bHidden  = pManager == nullptr || pScene == nullptr || isPendingDestroy();
        if ( bHidden || isActiveInHierarchy() == false )
            return nullopt;
        const float3 position = pScene->getWorldPosition();
        float32      surfaceHeight{ 0.0f };
        float3       flowVelocity{};
        const bool   bOnWater = WaterBodyComponent::findSurfaceAt( *pManager, position._x, position._z, surfaceHeight, flowVelocity ) != nullptr;
        return bOnWater && MathUtil::abs( position._y - surfaceHeight ) <= _surfaceReach ? optional<float3>{ position } : nullopt;
    }

    void WaterWakeComponent::collectDrawData( const GameObjectManager& manager, vector<WaterWakeDrawData>& outList )
    {
        outList.clear();
        for ( const WaterWakeComponent* pWake : manager.getComponentRegistry().getAll<WaterWakeComponent>() )
        {
            const optional<float3> position = pWake != nullptr ? pWake->findSurfacePosition() : nullopt;
            if ( position.has_value() == false )
                continue;
            WaterWakeDrawData& data = outList.emplace_back();
            data._key               = pWake->getComponentID();
            data._position          = *position;
            data._radius            = pWake->_radius;
            data._depth             = pWake->_depth;
            data._foam              = pWake->_foam;
            data._fullSpeed         = pWake->_fullSpeed;
        }
    }
} // namespace sw
