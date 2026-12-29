#include "pch.h"

#include "Game/Framework/Runtime/Character/Movement/ClimbZoneComponent.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Trigger/OccupantIndex.h"

namespace sw
{
    void ClimbZoneComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _axis.getLengthSquared() <= 0.0f )
            SW_LOG_ERROR_ID( "ClimbZone.ZeroAxis", "Climb zone '%#' has a zero axis - nothing can climb it", getOwnerName().c_str() );
        OccupantIndex::requireOverlapSensor( getOwner(), "ClimbZoneComponent" );
    }

    float3 ClimbZoneComponent::computeAxis() const
    {
        return _axis.getLengthSquared() > 0.0f ? _axis.normalized() : float3{};
    }

    float3 ClimbZoneComponent::computeFacing() const
    {
        const SceneComponent* pScene  = findOwnerScene();
        const float3          forward = pScene != nullptr ? float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, pScene->getWorldMatrix() ) : float3{ 0.0f, 0.0f, 1.0f };
        const float3          flat{ forward._x, 0.0f, forward._z };
        return flat.getLengthSquared() > 0.0f ? flat.normalized() : float3{ 0.0f, 0.0f, 1.0f };
    }

    const ClimbZoneComponent* ClimbZoneComponent::findClimbZone( const GameObjectManager& manager, GameObjectHandle object )
    {
        // 겹친 것 쪽 색인에서 후보 원천만 받는다 — 구역 수 x 겹친 수를 훑지 않는다. 구역이 둘 이상이면 먼저 겹친 것이 이긴다.
        const OccupantIndex*            pIndex      = OccupantIndex::find( manager );
        const vector<GameObjectHandle>* pListSource = pIndex != nullptr ? pIndex->findSources( OccupantRelation::Overlap, object ) : nullptr;
        if ( pListSource == nullptr )
            return nullptr;
        for ( const GameObjectHandle& source : *pListSource )
        {
            const GameObject*         pOwner           = manager.resolveGameObject( source );
            const ClimbZoneComponent* pZone            = pOwner != nullptr ? pOwner->getComponent<ClimbZoneComponent>() : nullptr;
            const bool                bUsableClimbZone = pZone != nullptr && pZone->isPendingDestroy() == false && pZone->isActiveInHierarchy();
            if ( bUsableClimbZone )
                return pZone;
        }
        return nullptr;
    }
} // namespace sw
