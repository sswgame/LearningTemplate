// EXPECT-ERROR: REFLECT( Value ) 'sw::fixture::ValueTypeWithProperty'
// 값 형식의 칸은 아무도 읽지 않는다 — 저장되는 줄 알고 적은 칸이 조용히 버려지지 않게 멈춘다.
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT( Value )
    struct ValueTypeWithProperty
    {
        REFLECT_BODY();

        PROPERTY()
        uint32 _number{ 0 };
    };
} // namespace sw::fixture
