// EXPECT-ERROR: PROPERTY( CustomState ) on 'sw::fixture::CustomStateWithoutSerializerType::_listEntry'
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    // 손 직렬화 함수가 없는데 그 함수가 싣는다고 적으면 아무도 싣지 않는다.
    REFLECT()
    struct CustomStateWithoutSerializerType
    {
        REFLECT_BODY();
        PROPERTY( RuntimeState )
        int32 _count{ 0 };
        PROPERTY( CustomState )
        vector<int32> _listEntry{};
    };
} // namespace sw::fixture
