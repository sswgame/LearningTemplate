// EXPECT-ERROR: Units = 'm'
#pragma once
#include "Core/Base/Duration.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    // 시간이 아닌 단위(미터)는 시간 길이 칸의 단위가 아니다.
    REFLECT()
    struct DurationUnitNotTimeType
    {
        REFLECT_BODY();
        PROPERTY( Units = m )
        Duration _delay{};
    };
} // namespace sw::fixture
