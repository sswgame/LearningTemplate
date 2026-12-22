// EXPECT-ERROR: writes DevOnly in only one of REFLECT( DevOnly ) and REFLECT_BODY( DevOnly )
// 몸통만 DevOnly 면 배포에는 StaticType() 이 없는데 등록이 남는다.
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT()
    struct DevOnlyReflectMissingRecord
    {
        REFLECT_BODY( DevOnly );
        int32 _value{ 0 };
    };
} // namespace sw::fixture
