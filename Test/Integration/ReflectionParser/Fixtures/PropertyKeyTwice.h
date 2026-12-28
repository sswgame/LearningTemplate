// EXPECT-ERROR: are both written as 'type'
// 직접 적은 이름이 다른 칸의 속성 이름(`_type` → `type`)과 같으면 속성으로 읽는 문서에서 한 속성이 두 칸으로 읽힌다 — 생성 오류다.
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    REFLECT()
    struct PropertyKeyTwiceRecord
    {
        REFLECT_BODY();
        PROPERTY( Name = "type" )
        int32 _damageType{ 0 };
        PROPERTY()
        int32 _type{ 0 };
    };
} // namespace sw::fixture
