// EXPECT-ERROR: writes DevOnly in only one of REFLECT( DevOnly ) and REFLECT_BODY( DevOnly )
// REFLECT 만 DevOnly 면 배포에는 등록이 없는데 StaticType() 이 남아 링크에서야 멈춘다.
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT( DevOnly )
    struct DevOnlyBodyMissingRecord
    {
        REFLECT_BODY();
        int32 _value{ 0 };
    };
} // namespace sw::fixture
