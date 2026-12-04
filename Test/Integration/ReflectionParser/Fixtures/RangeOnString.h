// EXPECT-ERROR: Min/Max apply to integer, floating-point and math fields only
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT()
    struct RangeOnStringType
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = 8, Min = 0, Max = 1 )
        string _name{};
    };
} // namespace sw::fixture
