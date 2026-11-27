#include "pch.h"

#include "Engine/Graphics/RHI/RHIDeviceFeatureTable.h"

namespace sw
{
    void RHIDeviceFeatureTable::reportMissing( const utf8* pBackend, const utf8* pFeature )
    {
        SW_LOG_ERROR_ID( "RHI.RequiredFeatureMissing", "%#: the device lacks the required feature %# - see docs/agents/Platform.md", pBackend, pFeature );
    }

    bool RHIDeviceFeatureTable::validateEnabled( RHIDeviceFeatureMask required, RHIDeviceFeatureMask enabled, const utf8* pCaller, const utf8* pWhat )
    {
        const RHIDeviceFeatureMask missing = required & ~enabled;
        for ( const RHIDeviceFeatureRule& rule : kRules )
        {
            if ( ( missing & RHIDeviceFeatureTable::makeBit( rule._feature ) ) != 0 )
                SW_LOG_ERROR_ID( "RHI.PipelineFeatureMissing", "%#: the shaders of '%#' need the device feature %#, which this device did not enable - the PSO is not created", pCaller, pWhat, rule._pName );
        }
        return missing == 0;
    }
} // namespace sw
