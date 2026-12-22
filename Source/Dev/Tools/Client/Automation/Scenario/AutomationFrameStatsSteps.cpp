#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationFrameStats.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationScenario.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationStepParams.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationStepRegistry.h"
#include "Dev/Engine/Diagnostics/Automation/IAutomationStepContext.h"

namespace sw
{
    namespace
    {
        struct AutomationFrameStatsSteps
        {
            static bool runBegin( IAutomationStepContext& context, const AutomationStep& /*step*/ )
            {
                context.getFrameStats().begin();
                return true;
            }

            static bool runBeginLoadWindow( IAutomationStepContext& context, const AutomationStep& /*step*/ )
            {
                context.startLoadWindow();
                return true;
            }

            static bool runEnd( IAutomationStepContext& context, const AutomationStep& step )
            {
                FrameStatsSummary summary;
                if ( context.getFrameStats().end( summary ) == false )
                {
                    context.recordFailure( step, "no <BeginFrameStats/> before this step" );
                    return true;
                }
                const AbsolutePath path = context.resolveOutputPath( step.readValidatedProperties<AutomationFileStepParams>()._file );
                if ( FileUtil::writeFile( path, AutomationFrameStats::toJSON( summary, path.str() ) ).has_value() == false )
                {
                    context.recordFailureFormat( step, "could not write the frame stats to %#", path.str() );
                    return true;
                }
                SW_LOG_INFO_ID( "AutomationFrameStats.FrameStatsFramesAvg", "[Scenario] frame stats: %# frames, avg %# ms (%# fps), p95 %# ms, p99 %# ms, max %# ms -> %#", summary._frameCount, summary._averageMilliseconds,
                                summary._averageFramesPerSecond, summary._p95Milliseconds, summary._p99Milliseconds, summary._maxMilliseconds, path.c_str() );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_STEP( loadWindowBegin, "BeginLoadWindow", &AutomationFrameStatsSteps::runBeginLoadWindow, &AutomationStep::validateProperties<AutomationNoParams>, AutomationStepDesc{}.withLoadWindowBegin(), Simulation );
    SW_AUTOMATION_STEP( frameStatsBegin, "BeginFrameStats", &AutomationFrameStatsSteps::runBegin, &AutomationStep::validateProperties<AutomationNoParams>, AutomationStepDesc{}, Simulation );
    SW_AUTOMATION_STEP( frameStatsEnd, "EndFrameStats", &AutomationFrameStatsSteps::runEnd, &AutomationStep::validateProperties<AutomationFileStepParams>, AutomationStepDesc{}.withFrameHistory(), Render );
} // namespace sw
