#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternProtagonistComponent.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

namespace sw
{
    const WesternProtagonistComponent* WesternProtagonistComponent::find( const GameObjectManager& manager, const hashed_string& id )
    {
        for ( const WesternProtagonistComponent* pProtagonist : manager.getComponentRegistry().getAll<WesternProtagonistComponent>() )
        {
            if ( pProtagonist->_id == id )
                return pProtagonist;
        }
        return nullptr;
    }

    const WesternProtagonistComponent* WesternProtagonistComponent::findNext( const GameObjectManager& manager, const hashed_string& currentID )
    {
        const WesternProtagonistComponent* const pCurrent      = find( manager, currentID );
        const uint64                             currentObject = pCurrent != nullptr ? pCurrent->getOwner().getObjectID() : 0;
        const WesternProtagonistComponent*       pFirst        = nullptr;
        const WesternProtagonistComponent*       pNext         = nullptr;
        for ( const WesternProtagonistComponent* pProtagonist : manager.getComponentRegistry().getAll<WesternProtagonistComponent>() )
        {
            const uint64 objectID = pProtagonist->getOwner().getObjectID();
            if ( pFirst == nullptr || objectID < pFirst->getOwner().getObjectID() )
                pFirst = pProtagonist;
            const bool bAfterCurrent = objectID > currentObject;
            const bool bCloser       = pNext == nullptr || objectID < pNext->getOwner().getObjectID();
            if ( bAfterCurrent && bCloser )
                pNext = pProtagonist;
        }
        return pNext != nullptr ? pNext : pFirst;
    }
} // namespace sw
