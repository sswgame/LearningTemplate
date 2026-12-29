// EXPECT-ERROR: XMLForm is Repeated or Text
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT()
    struct XMLFormUnknownWordType
    {
        REFLECT_BODY();
        PROPERTY( XMLForm = Row )
        int32 _value{ 0 };
    };
} // namespace sw::fixture
