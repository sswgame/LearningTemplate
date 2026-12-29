// EXPECT-ERROR: ExtraAttributeList, ChildElement and XMLForm exclude each other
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
        PROPERTY( ChildElement, XMLForm = Repeated )
        vector<int32> _listValue{};
    };
} // namespace sw::fixture
