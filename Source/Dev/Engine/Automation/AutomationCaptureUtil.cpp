#include "pch.h"

#include "Dev/Engine/Automation/AutomationCaptureUtil.h"

#include "Dev/Engine/Automation/AutomationStepRegistry.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Presentation/IEngineRenderer.h"

namespace sw
{
    bool AutomationCaptureUtil::isReadyForCapture( const GameObjectManager* pManager )
    {
        return AutomationBlocker::findWaiting( AutomationBlockScope::Capture ).isWaiting() == false && countPendingJobs( pManager ) == 0;
    }

    uint32 AutomationCaptureUtil::countPendingJobs( const GameObjectManager* pManager )
    {
        const IEngineRenderer* const pEngineRenderer = engine::findSubsystem<IEngineRenderer>();
        return pEngineRenderer != nullptr ? pEngineRenderer->countPendingCaptureJobs( pManager ) : 0u;
    }
} // namespace sw
