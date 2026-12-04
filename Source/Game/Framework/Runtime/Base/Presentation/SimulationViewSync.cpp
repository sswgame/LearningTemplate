#include "pch.h"

#include "Game/Framework/Runtime/Base/Presentation/SimulationViewSync.h"

#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"

namespace sw
{
    void destroyViewObject( GameObjectManager& manager, GameObjectHandle handle )
    {
        GameObject* const pView = manager.resolveGameObject( handle );
        if ( pView != nullptr )
            manager.destroyGameObject( pView );
    }

    void destroyViewObjects( GameObjectManager& manager, vector<GameObjectHandle>& inoutListObject )
    {
        for ( const GameObjectHandle handle : inoutListObject )
        {
            destroyViewObject( manager, handle );
        }
        inoutListObject.clear();
    }
} // namespace sw
