// EXPECT-ERROR: gives the text 'same' to two enumerators
// 같은 글이 둘이면 되읽을 열거자가 정해지지 않는다.
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    ENUM()
    enum class TwiceSpelledMode : uint8
    {
        First ENUMERATOR( Text = "same" ) = 0,
        Second ENUMERATOR( Text = "same" ),
    };
} // namespace sw::fixture
