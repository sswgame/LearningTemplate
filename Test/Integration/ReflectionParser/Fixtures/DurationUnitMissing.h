// EXPECT-ERROR: Units = ns | us | ms | s | min | h
// EXPECT-ERROR: '_delay'
#pragma once
#include "Core/Base/Duration.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    // 시간 길이 칸은 `Units` 를 적어야 한다.
    REFLECT()
    struct DurationUnitMissingType
    {
        REFLECT_BODY();
        PROPERTY()
        Duration _delay{};
    };
} // namespace sw::fixture
