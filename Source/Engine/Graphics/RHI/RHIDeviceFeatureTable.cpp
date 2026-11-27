#include "pch.h"

#include "Engine/Graphics/RHI/RHIDeviceFeatureTable.h"

namespace sw
{
    void RHIDeviceFeatureTable::reportMissing( const utf8* pBackend, const utf8* pFeature )
    {
        SW_LOG_ERROR_ID( "RHI.RequiredFeatureMissing", "%#: the device lacks the required feature %# - see docs/agents/Platform.md", pBackend, pFeature );
    }
} // namespace sw
