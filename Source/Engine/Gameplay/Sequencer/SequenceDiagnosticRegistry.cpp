#include "pch.h"

#include "Engine/Gameplay/Sequencer/SequenceDiagnosticRegistry.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Registry/RegistrationList.h"

namespace sw
{
    SW_DEFINE_REGISTRY( SequenceDiagnosticRegistration::getEntries, RegistrationList<build::PresentInDev<const SequenceDiagnosticRegistration>>, RegistrationOrder::Insertion )
} // namespace sw
