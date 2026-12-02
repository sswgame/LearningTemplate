// EXPECT-ERROR: a Duration field takes its range only from another Duration field
#pragma once
#include "Core/Foundation/Duration.h"
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT()
    struct DurationRangeOnFloatType
    {
        REFLECT_BODY();
        PROPERTY( Min = 0, Max = 60 )
        Duration _delaySeconds{};
        PROPERTY( Min = "_delaySeconds", Max = 120 )
        float32 _waitSeconds{};
    };
} // namespace sw::fixture
