#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/RHIDeviceFeatureTable.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    void RHIDeviceFeatureTable::reportMissing( const utf8* pBackend, RHIDeviceFeature feature )
    {
        SW_LOG_ERROR_ID( "RHI.RequiredFeatureMissing", "%#: the device lacks the required feature %# - see docs/agents/Platform.md", pBackend, EnumNameCache::getEnumName( feature ) );
    }

    bool RHIDeviceFeatureTable::validateEnabled( RHIDeviceFeatureMask required, RHIDeviceFeatureMask enabled, const utf8* pCaller, const utf8* pWhat )
    {
        const RHIDeviceFeatureMask missing = required & ~enabled;
        for ( const RHIDeviceFeature feature : EnumRange<RHIDeviceFeature>{} )
        {
            if ( ( missing & makeBit( feature ) ) != 0 )
                SW_LOG_ERROR_ID( "RHI.PipelineFeatureMissing", "%#: the shaders of '%#' need the device feature %#, which this device did not enable - the PSO is not created", pCaller, pWhat, EnumNameCache::getEnumName( feature ) );
        }
        return missing == 0;
    }
} // namespace sw
