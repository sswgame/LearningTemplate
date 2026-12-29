// EXPECT-ERROR: writes DevReflect in only one of REFLECT( DevReflect ) and REFLECT_BODY( DevReflect )
// 몸통만 DevReflect 면 배포에는 StaticType() 이 없는데 등록이 남는다.
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT()
    struct DevReflectTypeMissingRecord
    {
        REFLECT_BODY( DevReflect );
        int32 _value{ 0 };
    };
} // namespace sw::fixture
