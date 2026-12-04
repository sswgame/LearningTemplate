#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Runtime/LiveOpsTypes.h"

#include "Core/String/StringUtil.h"

namespace sw
{
    bool PushLimit::isValidProviderID( string_view providerID )
    {
        return StringUtil::isTokenText( providerID, kMaxProviderIDSize, "_" );
    }

    bool LiveOpsLimit::isValidKey( string_view key, int32 maxSize )
    {
        return StringUtil::isTokenText( key, maxSize, "_." );
    }
} // namespace sw
