#include "pch.h"

#include "Engine/Object/GameObject/Subsystem/ISceneSubsystem.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"

namespace sw
{
    SW_DEFINE_REGISTRATION_LIST( SceneSubsystemRegistration::getEntries, const SceneSubsystemRegistration, "SceneSubsystemRegistry", RegistrationOrder::Insertion, true )
} // namespace sw
