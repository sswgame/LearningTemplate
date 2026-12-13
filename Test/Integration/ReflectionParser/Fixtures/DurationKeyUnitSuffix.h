// EXPECT-ERROR: 'waitMs'
// EXPECT-ERROR: 'Ms'
#pragma once
#include "Core/Base/Duration.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    // 데이터 키(`Name`)도 멤버 이름과 같이 단위 꼬리를 받지 않는다.
    REFLECT()
    struct DurationKeyUnitSuffixType
    {
        REFLECT_BODY();
        PROPERTY( Name = "waitMs", Units = ms )
        Duration _wait{};
    };
} // namespace sw::fixture
