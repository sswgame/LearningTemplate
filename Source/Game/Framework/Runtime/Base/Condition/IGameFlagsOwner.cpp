#include "pch.h"

#include "Game/Framework/Runtime/Base/Condition/IGameFlagsOwner.h"

#include "Core/Log/Logger.h"

#include "Engine/Gameplay/Behavior/FlagRegistry.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"

namespace sw
{
    GameFlags* IGameFlagsOwner::findScopedFlags( const FlagName& flag, const GameObject* pSubject )
    {
        const optional<FlagScope> scope = FlagRegistry::findScope( flag );
        return scope.has_value() ? findOpenFlags( *scope, pSubject ) : nullptr;
    }

    IGameFlagsOwner* IGameFlagsOwner::findWritableOwner( const GameObjectManager* pManager )
    {
        const bool bWritable = pManager != nullptr && GameplayAuthorityInfo::hasAuthority( GameplayAuthority::Server, *pManager );
        return bWritable ? findOpenOwner( pManager ) : nullptr;
    }

    GameFlags* IGameFlagsOwner::findWritableWorldFlags( const GameObjectManager* pManager )
    {
        IGameFlagsOwner* const pOwner = findWritableOwner( pManager );
        return pOwner != nullptr ? pOwner->findOpenFlags( FlagScope::World, nullptr ) : nullptr;
    }

    IGameFlagsOwner* IGameFlagsOwner::findOpenOwner( const GameObjectManager* pManager )
    {
        if ( pManager == nullptr )
            return nullptr;
        IGameFlagsOwner*                                        pFound      = nullptr;
        const Component*                                        pFoundOwner = nullptr;
        const ComponentRegistry::InterfaceView<IGameFlagsOwner> view        = pManager->getComponentRegistry().getAllInterfaces<IGameFlagsOwner>();
        for ( size_t index = 0; index < view.size(); ++index )
        {
            IGameFlagsOwner* pOwner = view[index];
            if ( pOwner == nullptr || pOwner->findOpenFlags( FlagScope::World, nullptr ) == nullptr )
                continue;
            const Component* pComponent = view.getComponent( index );
            if ( pFound != nullptr )
            {
                SW_LOG_ERROR_ID( "GameFlagsOwner.SeveralOpen", "the scene has more than one open world flags owner ('%#', '%#') - world flags are one per scene, nothing is read or written",
                                 pFoundOwner->getOwnerName().c_str(), pComponent->getOwnerName().c_str() );
                return nullptr;
            }
            pFound      = pOwner;
            pFoundOwner = pComponent;
        }
        return pFound;
    }
} // namespace sw
