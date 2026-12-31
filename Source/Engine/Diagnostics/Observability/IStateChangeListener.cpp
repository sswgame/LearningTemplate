#include "pch.h"

#include "Engine/Diagnostics/Observability/IStateChangeListener.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"

namespace sw
{
    IStateChangeListener* IStateChangeListener::findRecording( StateChangeType type )
    {
        IStateChangeListener* const pListener = engine::EngineScopeUtil::findSubsystem<IStateChangeListener>();
        return pListener != nullptr && pListener->isRecording( type ) ? pListener : nullptr;
    }

    SW_ENGINE_SUBSYSTEM_SLOT( IStateChangeListener );
} // namespace sw
