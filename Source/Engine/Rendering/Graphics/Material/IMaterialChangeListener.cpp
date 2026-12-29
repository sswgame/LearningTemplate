#include "pch.h"

#include "Engine/Rendering/Graphics/Material/IMaterialChangeListener.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"

namespace sw
{
    IMaterialChangeListener* IMaterialChangeListener::findRecording()
    {
        IMaterialChangeListener* const pListener = engine::EngineScopeUtil::findSubsystem<IMaterialChangeListener>();
        return pListener != nullptr && pListener->isRecording() ? pListener : nullptr;
    }

    SW_ENGINE_SUBSYSTEM_SLOT( IMaterialChangeListener );
} // namespace sw
