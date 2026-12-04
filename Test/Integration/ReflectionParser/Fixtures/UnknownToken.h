// EXPECT-ERROR: has an unknown token 'NoSuchToken'
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT()
    struct BadToken
    {
        REFLECT_BODY();
        PROPERTY( NoSuchToken )
        int32 _value{ 0 };
    };
} // namespace sw::fixture
