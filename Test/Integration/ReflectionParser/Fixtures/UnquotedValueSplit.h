// EXPECT-ERROR: value has spaces - quote it
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT()
    struct UnquotedValueSplitType
    {
        REFLECT_BODY();
        PROPERTY( Tooltip = two words )
        string _value{};
    };
} // namespace sw::fixture
