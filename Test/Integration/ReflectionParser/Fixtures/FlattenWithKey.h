// EXPECT-ERROR: PROPERTY( Flatten, ... ) 'sw::fixture::FlattenWithKeyType::_part'
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    // 펼치는 멤버는 칸이 아니라 다른 키를 받을 자리가 없다.
    REFLECT()
    struct FlattenWithKeyType
    {
        REFLECT_BODY();

        REFLECT()
        struct Part
        {
            REFLECT_BODY();
            PROPERTY()
            int32 _value{ 0 };
        };

        PROPERTY( Flatten, ReadOnly )
        Part _part{};
    };
} // namespace sw::fixture
