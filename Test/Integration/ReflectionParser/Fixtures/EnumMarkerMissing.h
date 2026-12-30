// EXPECT-ERROR: ENUM( Count = 'Total' ) 가 가리키는 열거자가 'sw::fixture::UncountedPhase' 에 없다
// EXPECT-ERROR: ENUM( Invalid = 'Missing' ) 가 가리키는 열거자가 'sw::fixture::UnmarkedPhase' 에 없다
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    // 끝 표식 · 무효 표식은 있는 열거자를 가리킨다. 없는 이름은 표식 없는 열거형으로 조용히 등록되던 것이다.
    ENUM( Count = Total )
    enum class UncountedPhase : uint8
    {
        Begin = 0,
        End,
    };

    ENUM( Invalid = Missing )
    enum class UnmarkedPhase : uint8
    {
        Begin = 0,
        End,
    };
} // namespace sw::fixture
