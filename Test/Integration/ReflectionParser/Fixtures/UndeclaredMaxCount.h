// EXPECT-ERROR: MaxCount constant 'kNotDeclared' is not declared
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT()
    struct BadCount
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = kNotDeclared )
        string _name{};
    };
} // namespace sw::fixture
