// EXPECT-ERROR: but it lacks REFLECT()!
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    struct NotReflected
    {
        PROPERTY()
        int32 _value{ 0 };
    };
} // namespace sw::fixture
