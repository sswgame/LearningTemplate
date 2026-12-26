// EXPECT-ERROR: the field must be a list. Write Required for one value
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT()
    struct NonEmptyOnScalarType
    {
        REFLECT_BODY();
        PROPERTY( NonEmpty )
        int32 _value{ 0 };
    };
} // namespace sw::fixture
