#include "pch.h"

#include "Engine/Asset/Cache/BuiltInAssetCacheRegistration.h"

#include "Core/Registry/RegistrationList.h"

namespace sw
{
    SW_DEFINE_REGISTRATION_LIST( BuiltInAssetCacheRegistration::getEntries, const BuiltInAssetCacheRegistration, "BuiltInAssetCacheRegistry", RegistrationOrder::Insertion, true )
} // namespace sw
