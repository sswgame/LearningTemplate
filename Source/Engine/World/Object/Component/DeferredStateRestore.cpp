#include "pch.h"

#include "Engine/World/Object/Component/DeferredStateRestore.h"

#include "Core/Log/Logger.h"

#include "Engine/World/Object/Component/Component.h"

namespace sw
{
    void DeferredStateRestore::reportRebind( const Component& component, bool bRebound )
    {
        if ( bRebound )
            SW_LOG_INFO_ID( "DeferredStateRestore.CatalogRebound", "%#: a reloaded catalog is applied to the open state", component.getTypeName().c_str() );
        else
            SW_LOG_WARNING_ID( "DeferredStateRestore.CatalogRefused", "%#: the open state does not fit the reloaded catalog (see the messages above) - it starts fresh", component.getTypeName().c_str() );
    }
} // namespace sw
