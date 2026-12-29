// EXPECT-ERROR: it names the rows of a wrapped list
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT()
    struct ItemElementWithoutListType
    {
        REFLECT_BODY();
        PROPERTY( XMLForm = Repeated, ItemElement = "node" )
        vector<int32> _listValue{};
    };
} // namespace sw::fixture
