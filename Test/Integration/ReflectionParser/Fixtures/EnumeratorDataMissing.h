// EXPECT-ERROR: 'sw::fixture::PartlyFilledMode::Second': when one enumerator has ENUMERATOR
// 하나라도 값을 적었으면 끝 표식을 뺀 모두가 적는다. 빠진 열거자를 기본값으로 채우면 말없이 틀린 값이 된다.
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    ENUM( Data = "bool" )
    enum class PartlyFilledMode : uint8
    {
        First ENUMERATOR( Data = true ) = 0,
        Second,
        Count,
    };
} // namespace sw::fixture
