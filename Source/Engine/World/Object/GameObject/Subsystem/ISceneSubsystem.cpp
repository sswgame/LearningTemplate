#include "pch.h"

#include "Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"

namespace sw
{
    SW_DEFINE_REGISTRY( SceneSubsystemRegistration::getEntries, RegistrationList<const SceneSubsystemRegistration>, RegistrationOrder::Insertion )
} // namespace sw
