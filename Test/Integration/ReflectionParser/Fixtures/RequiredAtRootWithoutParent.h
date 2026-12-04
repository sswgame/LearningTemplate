// EXPECT-ERROR: has no PROPERTY( InheritParent ) field
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT()
    struct NoParentLink
    {
        REFLECT_BODY();
        PROPERTY( RequiredAtRoot )
        string _digits{};
    };
} // namespace sw::fixture
