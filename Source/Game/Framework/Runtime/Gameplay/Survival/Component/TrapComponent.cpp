#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Survival/Component/TrapComponent.h"

#include "Core/Log/Logger.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"

namespace sw
{
    TrapComponent::TrapComponent( GameObject& owner )
        : Component{ owner }
    {
        setCanEverTick( false );
    }

    void TrapComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _usedSubscription = InteractableComponent::listenCompleted<&TrapComponent::handleUsed>( *this );
        showState();
    }

    void TrapComponent::onStateApplied( bool /*bRestored*/ )
    {
        showState();
    }

    bool TrapComponent::setOrRearm( const GameObject& worker )
    {
        if ( isSet() && _usedCount == 0 )
            return false;
        if ( InventoryComponent::payFromUser( worker, _material, _materialCount ) == false )
        {
            SW_LOG_WARNING_ID( "Trap.NoMaterial", "'%#' cannot set '%#': it needs %# x%# in its bag", worker.getName().c_str(), getOwnerName().c_str(), _material.c_str(), _materialCount );
            return false;
        }
        _bSet      = SW_TRUE;
        _usedCount = 0;
        showState();
        return true;
    }

    bool TrapComponent::isTouching( const float4x4& world, const float3& point ) const
    {
        const float3 forward = float3::transformVector( float3{ 1.0f, 0.0f, 0.0f }, world );
        const float3 half    = float3{ forward._x, 0.0f, forward._z }.normalize() * ( _wireLength * 0.5f ); // 메시 배율은 길이에 들지 않는다. 원판은 길이 0 선분
        const float3 center{ world._41, 0.0f, world._43 };
        const float3 flat{ point._x, 0.0f, point._z };
        return float3::getDistanceSquaredToSegment( flat, center - half, center + half ) <= _radius * _radius;
    }

    bool TrapComponent::trigger()
    {
        if ( isArmed() == false )
            return false;
        ++_usedCount;
        showState();
        return true;
    }

    void TrapComponent::showState()
    {
        const bool bVisible = isArmed();
        getOwner().forEachComponentOfType<MeshComponent>( [bVisible]( MeshComponent* pMesh )
        { pMesh->setVisible( bVisible ); } );
    }
} // namespace sw
