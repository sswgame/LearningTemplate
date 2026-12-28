// EXPECT-ERROR: is renamed by a macro
// 소스에 적은 칸 이름이 바깥 매크로로 바뀌면(Windows CRT 의 `_stat` → `_stat64i32`) 데이터 속성 이름이 소스와 어긋난다 — 생성 오류다.
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

#define _written _expanded

namespace sw::fixture
{
    REFLECT()
    struct MacroRenamedRecord
    {
        REFLECT_BODY();
        PROPERTY()
        int32 _written{ 0 };
    };
} // namespace sw::fixture
