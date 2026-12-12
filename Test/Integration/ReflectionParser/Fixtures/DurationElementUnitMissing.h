// EXPECT-ERROR: '_listStepMs'
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Container/vector.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    // 컨테이너 원소가 시간 길이여도 `Units` 가 있어야 한다(원소 칸도 같은 단위로 읽는다).
    REFLECT()
    struct DurationElementUnitMissingType
    {
        REFLECT_BODY();
        PROPERTY()
        vector<Duration> _listStepMs{};
    };
} // namespace sw::fixture
