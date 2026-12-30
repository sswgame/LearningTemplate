// EXPECT-ERROR: 'sw::fixture::UncountedMode': ENUMERATOR( Data
// 값 표의 칸 수는 끝 열거자 Count 에서 읽는다.
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    ENUM( Data = "bool" )
    enum class UncountedMode : uint8
    {
        First ENUMERATOR( Data = true ) = 0,
        Second ENUMERATOR( Data = false ),
    };
} // namespace sw::fixture
