#include "pch.h"

#include "Engine/Object/Component/DeferredStateRestore.h"

#include "Core/Log/Logger.h"

#include "Engine/Object/Component/Component.h"
#include "Engine/Object/GameObject/GameObject.h"

namespace sw
{
    void DeferredStateRestore::finishApply( Component& component, bool bRestored )
    {
        if ( bRestored == false )
        {
            const GameObject* const pOwner = component.getOwner();
            SW_LOG_WARNING_ID( "DeferredStateRestore.SavedStateUnread", "%# on '%#': the saved state could not be read - it starts fresh", component.getTypeName().c_str(),
                               pOwner != nullptr ? pOwner->getName().c_str() : "?" );
        }
        component.onStateApplied( bRestored );
    }

    void DeferredStateRestore::reportRebind( const Component& component, bool bRebound )
    {
        if ( bRebound )
            SW_LOG_INFO_ID( "DeferredStateRestore.CatalogRebound", "%#: a reloaded catalog is applied to the open state", component.getTypeName().c_str() );
        else
            SW_LOG_WARNING_ID( "DeferredStateRestore.CatalogRefused", "%#: the open state does not fit the reloaded catalog (see the messages above) - it starts fresh", component.getTypeName().c_str() );
    }
} // namespace sw
