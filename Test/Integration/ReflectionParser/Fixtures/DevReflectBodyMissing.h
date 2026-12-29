// EXPECT-ERROR: writes DevReflect in only one of REFLECT( DevReflect ) and REFLECT_BODY( DevReflect )
// REFLECT 만 DevReflect 면 배포에는 등록이 없는데 StaticType() 이 남아 링크에서야 멈춘다.
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT( DevReflect )
    struct DevReflectBodyMissingRecord
    {
        REFLECT_BODY();
        int32 _value{ 0 };
    };
} // namespace sw::fixture
