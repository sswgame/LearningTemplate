// EXPECT-ERROR: has bit width 2
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT()
    struct WideBits
    {
        REFLECT_BODY();
        PROPERTY()
        uint8 _flags : 2;
    };
} // namespace sw::fixture
