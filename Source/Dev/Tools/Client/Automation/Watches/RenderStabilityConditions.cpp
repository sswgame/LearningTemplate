#include "pch.h"

#include "Dev/Tools/Client/Automation/Watches/RenderStabilityConditions.h"

#include "Core/Math/BitUtil.h"

#include "Dev/Tools/Automation/Interface/AutomationReadiness.h"

#include "Engine/Rendering/Renderer/Frame/View/RenderConvergenceSample.h"

namespace sw
{
    AutomationReadiness RenderStabilityConditions::evaluateTemporalAccumulation( const RenderConvergenceSample& sample, uint32 minStillFrames )
    {
        if ( sample._bTemporalAccumulation == SW_FALSE )
            return AutomationReadiness::notApplicable();
        if ( sample._cameraStillFrameCount < minStillFrames )
            return AutomationReadiness::waiting( sample._cameraStillFrameCount, "the camera has not held still long enough for the TAA history" );
        // 진척은 정지 프레임 수다 — 위상을 기다리는 동안에도 프레임마다 늘어 정지 시한에 걸리지 않는다.
        if ( sample._temporalJitterPhase != 0 )
            return AutomationReadiness::waiting( sample._cameraStillFrameCount, "the TAA jitter is not back at the start of its cycle" );
        return AutomationReadiness::ready();
    }

    AutomationReadiness RenderStabilityConditions::evaluateAutoExposure( const RenderConvergenceSample& sample, float32 maxErrorEv )
    {
        if ( sample._bAutoExposure == SW_FALSE )
            return AutomationReadiness::notApplicable();
        if ( sample._exposureErrorEv <= maxErrorEv )
            return AutomationReadiness::ready();
        // 오차 상한은 정지 프레임마다 준다 — 그 비트가 진척이다(카메라가 계속 움직이면 범위 끝에 머문다)
        return AutomationReadiness::waiting( BitUtil::floatToBits( sample._exposureErrorEv ), "auto exposure is still adapting" );
    }

    AutomationReadiness RenderStabilityConditions::evaluateRealtimeGI( const RenderConvergenceSample& sample, float32 maxError )
    {
        if ( sample._bRealtimeGI == SW_FALSE )
            return AutomationReadiness::notApplicable();
        if ( sample._giError <= maxError )
            return AutomationReadiness::ready();
        return AutomationReadiness::waiting( sample._giAccumulatedFrames, "realtime GI is still accumulating" );
    }

    AutomationReadiness RenderStabilityConditions::evaluateHistoryConvergence( const RenderConvergenceSample& sample, float32 maxShare )
    {
        if ( sample._bFixedWeightHistory == SW_FALSE )
            return AutomationReadiness::notApplicable();
        if ( sample._historyShare <= maxShare )
            return AutomationReadiness::ready();
        return AutomationReadiness::waiting( sample._historyFrames, "a temporal history (volumetric clouds, volumetric fog) is still accumulating" );
    }

    AutomationReadiness RenderStabilityConditions::evaluateExtraViewDraw( const RenderConvergenceSample& sample )
    {
        if ( sample._pendingExtraViewCount == 0 )
            return AutomationReadiness::ready();
        return AutomationReadiness::waiting( sample._pendingExtraViewCount, "an extra view (CCTV, minimap) was asked to draw and has not drawn yet" );
    }
} // namespace sw
