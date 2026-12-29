#include "pch.h"

#include "Engine/Data/Content/Pack/AssetCookRoot.h"

#include "Core/Registry/RegistrationList.h"

namespace sw
{
    SW_DEFINE_REGISTRATION_LIST( AssetCookRoot::getEntries, const AssetCookRoot, "AssetCookRoot", RegistrationOrder::Insertion )
} // namespace sw
