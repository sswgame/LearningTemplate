// EXPECT-ERROR: Units = ns | us | ms | s | min | h
// EXPECT-ERROR: '_delaySeconds'
#pragma once
#include "Core/Base/Duration.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    // 이름에 단위 꼬리가 있어도 단위가 아니다. 시간 길이 칸은 `Units` 를 적어야 한다.
    REFLECT()
    struct DurationUnitMissingType
    {
        REFLECT_BODY();
        PROPERTY()
        Duration _delaySeconds{};
    };
} // namespace sw::fixture
