// EXPECT-ERROR: value is not a number
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT()
    struct FloatValueTypoType
    {
        REFLECT_BODY();
        PROPERTY( Min = 0, Max = 1, Step = fast )
        float32 _value{};
    };
} // namespace sw::fixture
