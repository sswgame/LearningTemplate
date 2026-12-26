// EXPECT-ERROR: the field must be a list. Write ChildElement for one struct
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT()
    struct RepeatedElementOnScalarType
    {
        REFLECT_BODY();
        PROPERTY( RepeatedElement )
        int32 _value{ 0 };
    };
} // namespace sw::fixture
