// EXPECT-ERROR: a field has one condition
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT()
    struct ConditionTwiceType
    {
        REFLECT_BODY();
        PROPERTY()
        uint8 _bEnabled{ 0 };
        PROPERTY( EditCondition = "_bEnabled", VisibleCondition = "_bEnabled" )
        float32 _speed{ 0.0f };
    };
} // namespace sw::fixture
