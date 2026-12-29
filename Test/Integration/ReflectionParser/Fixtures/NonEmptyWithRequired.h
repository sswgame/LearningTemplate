// EXPECT-ERROR: NonEmpty is already required. Keep NonEmpty
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT()
    struct NonEmptyWithRequiredType
    {
        REFLECT_BODY();
        PROPERTY( Required, NonEmpty )
        vector<int32> _listValue{};
    };
} // namespace sw::fixture
