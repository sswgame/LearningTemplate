#include "pch.h"

#include "Engine/Data/Content/Pack/AssetCookRoot.h"

#include "Core/Registry/RegistrationList.h"

namespace sw
{
    SW_DEFINE_REGISTRY( AssetCookRoot::getEntries, RegistrationList<const AssetCookRoot>, RegistrationOrder::Insertion )
} // namespace sw
