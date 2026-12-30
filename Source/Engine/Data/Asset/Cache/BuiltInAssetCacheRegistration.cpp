#include "pch.h"

#include "Engine/Data/Asset/Cache/BuiltInAssetCacheRegistration.h"

#include "Core/Registry/RegistrationList.h"

namespace sw
{
    SW_DEFINE_REGISTRY( BuiltInAssetCacheRegistration::getEntries, RegistrationList<const BuiltInAssetCacheRegistration>, RegistrationOrder::Insertion )
} // namespace sw
