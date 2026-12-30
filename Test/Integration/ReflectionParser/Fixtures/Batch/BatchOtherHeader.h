// `BatchWindowOverflow.h` 의 짝 — 다른 헤더의 부모 · 열거형 선언을 묶음 안에서 찾는 길을 본다. 사례로 돌지 않는다.
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    ENUM( Flags )
    enum class BatchOtherFlags : uint8
    {
        None   = 0,
        First  = 1 << 0,
        Second = 1 << 1
    };

    REFLECT()
    struct BatchOtherBase
    {
        REFLECT_BODY();
        PROPERTY()
        int32 _baseValue{ 0 };
    };
} // namespace sw::fixture
