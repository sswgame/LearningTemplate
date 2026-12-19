#include "pch.h"

#include "Foundation/Reflection/DataValidator.h"

#include "Core/Registry/RegistrationList.h"

namespace sw
{
    SW_DEFINE_REGISTRATION_LIST( DataValidator::getEntries, const DataValidator, "DataValidator", RegistrationOrder::Insertion )
} // namespace sw
