// EXPECT-GEN: "60", &::sw::ReflectTypeOpsOf<int32>::kOps, nullptr, "60" }
// EXPECT-GEN: nullptr, "2.25" }
// EXPECT-GEN: nullptr, "7" }
// EXPECT-GEN: nullptr, "12" }
// EXPECT-GEN: nullptr, "-3" }
// EXPECT-GEN: nullptr, "hp" }
// EXPECT-GEN: "hashed_string{}"
// EXPECT-GEN: nullptr, "" }
// EXPECT-GEN: nullptr, nullptr }
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    ENUM()
    enum class DefaultArgumentKind : uint8
    {
        First  = 0,
        Second = 7,
    };

    inline constexpr int32 kFixtureLimit = 12;

    // 기본 인자는 파서가 값으로 평가해 싣는다 — 수 · 실수 · 열거자(값) · 상수 이름 · 글 리터럴 하나 · 인자 형식의 기본 생성(빈 글). 기본 인자가 없는 인자는 값 칸이 nullptr 다.
    REFLECT()
    struct DefaultArgumentValuesType
    {
        REFLECT_BODY();

        FUNCTION()
        int32 apply( int32 count = 60, float32 scale = 2.25f, DefaultArgumentKind kind = DefaultArgumentKind::Second, int32 limit = kFixtureLimit, int32 offset = -3 )
        {
            return count + static_cast<int32>( scale ) + static_cast<int32>( kind ) + limit + offset;
        }

        FUNCTION()
        string describe( int32 value, const string& prefix = "hp", const hashed_string& tag = hashed_string{} ) const
        {
            (void)tag;
            (void)value;
            return prefix;
        }
    };
} // namespace sw::fixture
