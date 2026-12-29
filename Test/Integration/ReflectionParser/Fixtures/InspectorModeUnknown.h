// EXPECT-ERROR: Inspector is Hidden or Custom
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT()
    struct InspectorModeUnknownType
    {
        REFLECT_BODY();
        PROPERTY( Inspector = Collapsed )
        int32 _value{ 0 };
    };
} // namespace sw::fixture
