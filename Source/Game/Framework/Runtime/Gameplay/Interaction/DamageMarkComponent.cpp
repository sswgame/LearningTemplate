#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/DamageMarkComponent.h"

#include "Core/Math/Math.h"

#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/GoodsDisplayComponent.h"

namespace sw
{
    DamageMarkComponent::DamageMarkComponent( GameObject& owner )
        : Component{ owner }
    {
        setCanEverTick( false );
    }

    void DamageMarkComponent::onStateApplied( bool bRestored )
    {
        Component::onStateApplied( bRestored );
        if ( bRestored )
            showState();
    }

    void DamageMarkComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        showState();
    }

    void DamageMarkComponent::leaveMark()
    {
        _hoursLeft = _lifetimeHours;
        showState();
    }

    void DamageMarkComponent::advanceHours( float32 hours )
    {
        if ( isActive() == false )
            return;
        _hoursLeft = MathUtil::max( _hoursLeft - hours, 0.0f );
        if ( isActive() == false )
            showState();
    }

    void DamageMarkComponent::showState()
    {
        GoodsDisplayComponent* pDisplay = getOwner().getComponent<GoodsDisplayComponent>();
        if ( pDisplay == nullptr )
            return;
        ItemStackList shown;
        (void)shown.addItem( hashed_string( isActive() ? "broken" : "intact" ), 1 );
        pDisplay->setItems( shown );
    }
} // namespace sw
