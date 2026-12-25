// EXPECT-ERROR: the field must be a string. It keeps the written JSON value as text
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT()
    struct RawJSONOnNumberType
    {
        REFLECT_BODY();
        PROPERTY( RawJSON )
        int32 _value{ 0 };
    };
} // namespace sw::fixture
