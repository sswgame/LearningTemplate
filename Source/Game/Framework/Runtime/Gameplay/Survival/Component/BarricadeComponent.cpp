#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Survival/Component/BarricadeComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Base/GameData/DepletingValue.h"

namespace sw
{
    BarricadeComponent::BarricadeComponent( GameObject& owner )
        : Component{ owner }
    {
        setCanEverTick( false );
    }

    void BarricadeComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _health = MathUtil::min( _health, _maxHealth );
        showState();
    }

    void BarricadeComponent::damage( float32 amount )
    {
        DepletingValue::take( _health, amount );
        showState();
    }

    void BarricadeComponent::repair( float32 amount )
    {
        _health = MathUtil::min( _maxHealth, _health + amount );
        showState();
    }

    void BarricadeComponent::showState()
    {
        const bool bVisible = isStanding();
        getOwner().forEachComponentOfType<MeshComponent>( [bVisible]( MeshComponent* pMesh )
        { pMesh->setVisible( bVisible ); } );
    }
} // namespace sw
