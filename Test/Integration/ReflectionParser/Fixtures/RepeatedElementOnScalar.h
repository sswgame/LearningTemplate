// EXPECT-ERROR: PROPERTY( XMLForm = Repeated ) on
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
        PROPERTY( XMLForm = Repeated )
        int32 _value{ 0 };
    };
} // namespace sw::fixture
