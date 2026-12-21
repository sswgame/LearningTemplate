// EXPECT-ERROR: has an unknown token 'ReadOnly = fasle
// EXPECT-ERROR: value is not a boolean (true / false)
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT()
    struct BoolValueTypoType
    {
        REFLECT_BODY();
        PROPERTY( ReadOnly = fasle )
        string _name{};
    };
} // namespace sw::fixture
