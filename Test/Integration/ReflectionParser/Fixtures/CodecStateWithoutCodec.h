// EXPECT-ERROR: PROPERTY( CodecState ) on 'sw::fixture::CodecStateWithoutCodecType::_listEntry'
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    // 싣는 함수가 없는데 코덱이 싣는다고 적으면 아무도 싣지 않는다.
    REFLECT()
    struct CodecStateWithoutCodecType
    {
        REFLECT_BODY();
        PROPERTY( RuntimeState )
        int32 _count{ 0 };
        PROPERTY( CodecState )
        vector<int32> _listEntry{};
    };
} // namespace sw::fixture
