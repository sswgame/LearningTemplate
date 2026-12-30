#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/ServerPawnSlot.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/Control/Controller/RemoteControllerComponent.h"

namespace sw
{
    RemoteControllerComponent* ServerPawnSlot::findRemoteController( const GameObjectManager& manager ) const
    {
        const GameObject* const pObject = manager.resolveGameObject( _remoteController );
        return pObject != nullptr ? pObject->getComponent<RemoteControllerComponent>() : nullptr;
    }

    RemoteControllerComponent* ServerPawnSlot::spawnRemoteController( GameObjectManager& manager, const hashed_string& objectName, PawnComponent& pawn )
    {
        RemoteControllerComponent* const pRemote = RemoteControllerComponent::spawnForConnection( manager, objectName, _connectionID, pawn );
        if ( pRemote == nullptr )
            return nullptr;
        pRemote->getOwner().setAlwaysLoaded( true );
        _remoteController = pRemote->getOwner().getHandle();
        return pRemote;
    }

    void ServerPawnSlot::destroyObjects( GameObjectManager& manager ) const
    {
        manager.destroyGameObject( _remoteController );
        manager.destroyGameObject( _object );
    }
} // namespace sw
