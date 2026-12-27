// EXPECT-ERROR: optional<sw::fixture::EndMarkerMode>
// 끝 표식(`Count`)을 칸의 초기값으로 두면 쓴 값을 글 · 바이너리 읽기가 거절한다 — 생성 오류다("적지 않음" 은 `optional<E>`).
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    ENUM()
    enum class EndMarkerMode : uint8
    {
        First = 0,
        Second,
        Count,
    };

    REFLECT()
    struct EndMarkerDefaultType
    {
        REFLECT_BODY();
        PROPERTY()
        EndMarkerMode _mode{ EndMarkerMode::Count };
    };
} // namespace sw::fixture
