// EXPECT-ERROR: 'sw::fixture::UntypedMode': ENUM( Data = "Type" ) names the type of the ENUMERATOR( Data
// 값의 형식은 ENUM 에 한 번 적는다. 형식 없이 값만 적으면 생성 코드가 표를 만들 수 없다.
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    ENUM()
    enum class UntypedMode : uint8
    {
        First ENUMERATOR( Data = true ) = 0,
        Count,
    };
} // namespace sw::fixture
