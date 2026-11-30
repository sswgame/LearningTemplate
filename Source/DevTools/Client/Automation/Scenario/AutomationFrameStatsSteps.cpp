#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Foundation/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Automation/Scenario/AutomationFrameStats.h"
#include "Engine/Automation/Scenario/AutomationScenario.h"
#include "Engine/Automation/Scenario/AutomationStepParams.h"
#include "Engine/Automation/Scenario/AutomationStepRegistry.h"
#include "Engine/Automation/Scenario/IAutomationStepContext.h"

namespace sw
{
    namespace
    {
        struct AutomationFrameStatsSteps
        {
            static bool runBegin( IAutomationStepContext& context, const AutomationStep& step )
            {
                (void)step;
                context.getFrameStats().begin();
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
                if ( FileUtil::writeTextFile( path, AutomationFrameStats::toJSON( summary, path.str() ) ).has_value() == false )
                {
                    StringBuilder<constant::buffer::kMax1024> text;
                    text.appendFormat( "could not write the frame stats to %#", path.str() );
                    context.recordFailure( step, text.view() );
                    return true;
                }
                SW_LOG_INFO_ID( "AutomationFrameStats.FrameStatsFramesAvg", "[Scenario] frame stats: %# frames, avg %# ms (%# fps), p95 %# ms, p99 %# ms, max %# ms -> %#", summary._frameCount, summary._averageMilliseconds,
                                summary._averageFramesPerSecond, summary._p95Milliseconds, summary._p99Milliseconds, summary._maxMilliseconds, path.c_str() );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_STEP( frameStatsBegin, "BeginFrameStats", &AutomationFrameStatsSteps::runBegin, &AutomationStep::validateProperties<AutomationNoParams>, AutomationStepOptions{}, Simulation );
    SW_AUTOMATION_STEP( frameStatsEnd, "EndFrameStats", &AutomationFrameStatsSteps::runEnd, &AutomationStep::validateProperties<AutomationFileStepParams>, AutomationStepOptions{}, Render );
} // namespace sw
