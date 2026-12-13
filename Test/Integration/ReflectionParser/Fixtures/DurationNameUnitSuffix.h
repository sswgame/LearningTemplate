// EXPECT-ERROR: '_probeSeconds'
// EXPECT-ERROR: 'Seconds'
#pragma once
#include "Core/Base/Duration.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    // 단위는 `Units` 하나가 정한다. 이름의 단위 꼬리는 `Units` 와 어긋나도 아무도 모르니 받지 않는다.
    REFLECT()
    struct DurationNameUnitSuffixType
    {
        REFLECT_BODY();
        PROPERTY( Units = ms )
        Duration _probeSeconds{};
    };
} // namespace sw::fixture
