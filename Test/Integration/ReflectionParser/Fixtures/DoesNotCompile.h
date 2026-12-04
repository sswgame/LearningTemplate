// EXPECT-ERROR: Parse failed
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT()
    struct BrokenType
    {
        REFLECT_BODY();
        PROPERTY()
        NoSuchType _value;
    };
} // namespace sw::fixture
