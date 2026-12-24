#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Survival/Component/RetryPointComponent.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"

namespace sw
{
    namespace
    {
        const StatefulComponentRegistrar<RetryPointComponent> s_retryPointStateRegistration{ "RetryPointComponent" };

        struct RetryPointComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "RTRY" };
        };
    } // namespace

    RetryPointComponent::RetryPointComponent( GameObject& owner )
        : Component{ owner }
    {
        setCanEverTick( false );
    }

    void RetryPointComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _bHasPoint == SW_FALSE )
            setPointHere();
    }

    void RetryPointComponent::setPointHere()
    {
        const SceneComponent* pScene = getOwner().getPrimarySceneComponent();
        if ( pScene == nullptr )
            return;
        _point     = pScene->getWorldPosition();
        _bHasPoint = SW_TRUE;
    }

    void RetryPointComponent::retry()
    {
        SceneComponent* pScene = getOwner().getPrimarySceneComponent();
        if ( pScene == nullptr )
            return;
        pScene->teleportTo( _point, TeleportType::ResetPhysics ); // 잡힌 순간의 속도 · 보간을 잇지 않는다
        ++_retryCount;
    }

    void RetryPointComponent::serializeState( StateIO& io )
    {
        const GameObjectManager* const pManager = findManager();
        if ( pManager == nullptr )
            return;
        float3 point = pManager->getWorldOrigin().toAbsolute( _point );
        io.header( RetryPointComponentInternal::kStateFormat );
        io.value( point );
        if ( io.isWriting() )
            return;
        io.end();
        if ( io.isOk() )
            _point = pManager->getWorldOrigin().toLocal( point );
    }
} // namespace sw
