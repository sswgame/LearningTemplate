// EXPECT-ERROR: share the short name 'Mood'
// 이름공간만 다른 두 열거는 등록 이름이 같다 — 생성 단계에서 막는다.
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture::indoor
{
    ENUM()
    enum class Mood : uint8
    {
        Calm,
    };
} // namespace sw::fixture::indoor

namespace sw::fixture::outdoor
{
    ENUM()
    enum class Mood : uint8
    {
        Windy,
    };
} // namespace sw::fixture::outdoor
