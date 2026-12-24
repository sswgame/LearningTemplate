// EXPECT-ERROR: the field must be a list of structs (name, value)
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT()
    struct ExtraAttributesOnScalarType
    {
        REFLECT_BODY();
        PROPERTY( ExtraAttributes )
        int32 _value{ 0 };
    };
} // namespace sw::fixture
