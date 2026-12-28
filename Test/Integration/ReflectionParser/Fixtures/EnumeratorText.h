// EXPECT-GEN: { "first-one", static_cast<int64>( E::First ) },
// EXPECT-GEN: { "second-one", static_cast<int64>( E::Second ) },
// EXPECT-GEN: , nullptr, 0, kEnumTexts
// 열거자 고정 글은 글 → 값 표(`kEnumTexts`)가 된다. 별칭이 없으면 별칭 칸을 채워 `_texts` 자리에 닿는다. 끝 표식은 글을 적지 않는다.
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    ENUM()
    enum class SpelledMode : uint8
    {
        First ENUMERATOR( Text = "first-one" ) = 0,
        Second ENUMERATOR( Text = "second-one" ),
        Count,
    };
} // namespace sw::fixture
