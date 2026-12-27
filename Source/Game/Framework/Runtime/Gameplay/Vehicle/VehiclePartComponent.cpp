#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/VehiclePartComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleLampComponent.h"

namespace sw
{
    VehiclePartComponent::VehiclePartComponent( GameObject& owner )
        : Component{ owner }
        , _bDetachable{ SW_FALSE }
        , _reserved{ 0 }
    {
        setCanEverTick( false );
    }

    void VehiclePartComponent::onStateApplied( bool /*bRestored*/ )
    {
        applyStageVisuals();
    }

    bool VehiclePartComponent::addDamage( float32 amount )
    {
        const VehiclePartCondition previous = getStage();
        _damage += MathUtil::max( amount, 0.0f );
        if ( getStage() == previous )
            return false;
        applyStageVisuals();
        const bool bFalls = getStage() == VehiclePartCondition::Broken && _bDetachable == SW_TRUE;
        if ( bFalls )
            detach();
        return true;
    }

    void VehiclePartComponent::applyStageVisuals()
    {
        if ( getStage() == VehiclePartCondition::Intact )
            return;
        MeshComponent* pMesh = getOwner().getComponent<MeshComponent>();
        if ( pMesh != nullptr && _dentedMeshID.empty() == false )
            pMesh->setMeshID( _dentedMeshID );
        if ( VehicleLampComponent* pLamp = getOwner().getComponent<VehicleLampComponent>() )
            pLamp->setBroken( true );
    }

    void VehiclePartComponent::detach()
    {
        RigidBodyComponent* pBody = getOwner().getComponent<RigidBodyComponent>();
        if ( pBody == nullptr )
            return;
        getOwner().detachFromParent( AttachRule::KeepWorld );
        pBody->setActive( true );
    }
} // namespace sw
