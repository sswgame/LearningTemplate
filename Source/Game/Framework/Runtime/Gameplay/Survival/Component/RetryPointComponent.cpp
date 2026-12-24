#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Survival/Component/RetryPointComponent.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"

namespace sw
{
    RetryPointComponent::RetryPointComponent( GameObject& owner )
        : Component{ owner }
    {
        setCanEverTick( false );
    }

    void RetryPointComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        setPointHere();
    }

    void RetryPointComponent::setPointHere()
    {
        const SceneComponent* pScene = getOwner().getPrimarySceneComponent();
        if ( pScene != nullptr )
            _point = pScene->getWorldPosition();
    }

    void RetryPointComponent::retry()
    {
        SceneComponent* pScene = getOwner().getPrimarySceneComponent();
        if ( pScene == nullptr )
            return;
        pScene->setWorldPosition( _point );
        ++_retryCount;
    }
} // namespace sw
