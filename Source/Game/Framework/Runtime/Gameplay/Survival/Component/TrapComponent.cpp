#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Survival/Component/TrapComponent.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"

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
        showState();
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
