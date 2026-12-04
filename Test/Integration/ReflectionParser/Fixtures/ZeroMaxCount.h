// EXPECT-ERROR: value is not a whole number of at least 1
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT()
    struct ZeroMaxCountType
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = 0 )
        string _name{};
    };
} // namespace sw::fixture
