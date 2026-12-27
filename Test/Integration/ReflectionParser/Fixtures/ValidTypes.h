// EXPECT-GEN: sw::fixture::FixtureRecord
// EXPECT-GEN: sw::fixture::FixtureType
// EXPECT-GEN: _health
// EXPECT-GEN: _level
// EXPECT-GEN: _bAlive
// EXPECT-GEN: _type
// EXPECT-NOT-GEN: _notReflected
// EXPECT-TYPE: sw::fixture::FixtureRecord
// EXPECT-TYPE: sw::fixture::FixtureType
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    ENUM()
    enum class FixtureType : uint8
    {
        First = 0,
        Second
    };

    REFLECT()
    struct FixtureRecord
    {
        REFLECT_BODY();
        PROPERTY()
        int32 _health{ 0 };
        PROPERTY( Min = 0, Max = 10 )
        int32 _level{ 0 };
        PROPERTY()
        FixtureType _type{ FixtureType::First };
        PROPERTY()
        uint8 _bAlive : 1;
        int32 _notReflected{ 0 };
    };
} // namespace sw::fixture
