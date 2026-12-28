// EXPECT-ERROR: 'sw::fixture::PartlySpelledMode::Second': when one enumerator has ENUMERATOR( Text
// 하나라도 글을 적었으면 끝 표식을 뺀 모두가 적는다 — 빠진 열거자를 이름으로 대신하면 와이어 글이 말없이 달라진다.
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    ENUM()
    enum class PartlySpelledMode : uint8
    {
        First ENUMERATOR( Text = "first-one" ) = 0,
        Second,
    };
} // namespace sw::fixture
