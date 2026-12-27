// EXPECT-ERROR: ExtraAttributes, ChildElement, RepeatedElement and ElementText exclude each other
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT()
    struct ElementPlaceTwiceType
    {
        REFLECT_BODY();
        PROPERTY( ChildElement, RepeatedElement )
        vector<int32> _valueList{};
    };
} // namespace sw::fixture
