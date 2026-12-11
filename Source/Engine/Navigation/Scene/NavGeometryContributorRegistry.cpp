#include "pch.h"

#include "Engine/Navigation/Scene/NavGeometryContributorRegistry.h"

#include "Core/Registry/RegistrationList.h"

namespace sw
{
    SW_DEFINE_REGISTRATION_LIST( NavGeometryContribution::getEntries, const NavGeometryContribution, "NavGeometryContributorRegistry", RegistrationOrder::Insertion, true )
} // namespace sw
