// EXPECT-ERROR: value is not a number or a list of numbers and field names
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT()
    struct RangeValueSuffixType
    {
        REFLECT_BODY();
        PROPERTY( Max = 0.5f )
        float32 _value{};
    };
} // namespace sw::fixture
