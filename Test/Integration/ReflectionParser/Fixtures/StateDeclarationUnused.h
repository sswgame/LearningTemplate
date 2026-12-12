// EXPECT-ERROR: is neither a component nor a type with RuntimeState / SaveGame properties
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT()
    struct StateDeclarationUnusedType
    {
        REFLECT_BODY();
        PROPERTY()
        int32 _value{ 0 };
        PROPERTY( Transient )
        int32 _cache{ 0 };
    };
} // namespace sw::fixture
