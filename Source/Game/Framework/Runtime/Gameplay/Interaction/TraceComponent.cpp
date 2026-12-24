#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/TraceComponent.h"

#include "Core/Math/Math.h"

#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/GoodsDisplayComponent.h"

namespace sw
{
    TraceComponent::TraceComponent( GameObject& owner )
        : Component{ owner }
    {
        setCanEverTick( false );
    }

    void TraceComponent::onStateApplied( bool bRestored )
    {
        Component::onStateApplied( bRestored );
        if ( bRestored )
            showState();
    }

    void TraceComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        showState();
    }

    void TraceComponent::leaveTrace()
    {
        _hoursLeft = _lifetimeHours;
        showState();
    }

    void TraceComponent::advanceHours( float32 hours )
    {
        if ( isActive() == false )
            return;
        _hoursLeft = MathUtil::max( _hoursLeft - hours, 0.0f );
        if ( isActive() == false )
            showState();
    }

    void TraceComponent::showState()
    {
        GoodsDisplayComponent* pDisplay = getOwner().getComponent<GoodsDisplayComponent>();
        if ( pDisplay == nullptr )
            return;
        ItemStackList shown;
        (void)shown.addItem( hashed_string( isActive() ? "broken" : "intact" ), 1 );
        pDisplay->setItems( shown );
    }
} // namespace sw
