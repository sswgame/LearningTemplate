#include "pch.h"

#include "Core/Diagnostics/SubsystemTimingReport.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Diagnostics/ShutdownPhaseLog.h"
#include "Core/Subsystem/SubsystemCollection.h"

namespace sw
{
    void SubsystemTimingReport::enableTiming( [[maybe_unused]] SubsystemCollection& collection, [[maybe_unused]] const utf8* pOwnerName )
    {
        if constexpr ( build::kShipping == false )
        {
            collection.setTimingEnabled( true );
            collection.setShutdownStepListener( pOwnerName, &ShutdownPhaseLog::write );
        }
    }
} // namespace sw
