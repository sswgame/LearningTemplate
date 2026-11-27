#include "pch.h"

#include "GameFramework/Kits/Feature/Online/LiveOps/Runtime/LiveOpsTypes.h"

#include "GameFramework/Runtime/Online/Store/ServiceKeyUtil.h"

namespace sw
{
    bool PushLimit::isValidProviderID( string_view providerID )
    {
        return ServiceKeyUtil::isTokenText( providerID, kMaxProviderIDSize, "_" );
    }

    bool LiveOpsLimit::isValidKey( string_view key, int32 maxSize )
    {
        return ServiceKeyUtil::isTokenText( key, maxSize, "_." );
    }
} // namespace sw
