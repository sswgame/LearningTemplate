// EXPECT-GEN: sw::fixture::ListMacroRecord
// EXPECT-GEN: _first
// EXPECT-GEN: _second
// 목록 매크로의 줄이 통째로 낸 칸은 선언 자리의 소스 토큰에 이름이 없어도 받는다(CommonStructures 의 `PROPERTY propertyArguments Type _##name{};`).
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

// clang-format off
#define SW_FIXTURE_FIELD_LIST( X ) \
    X( first,  int32, () )         \
    X( second, int32, ( Min = 0, Max = 10 ) )
// clang-format on

namespace sw::fixture
{
    REFLECT()
    struct ListMacroRecord
    {
        REFLECT_BODY();
#define SW_FIXTURE_FIELD( name, Type, propertyArguments ) \
    PROPERTY propertyArguments                            \
        Type _##name{};
        SW_FIXTURE_FIELD_LIST( SW_FIXTURE_FIELD )
#undef SW_FIXTURE_FIELD
    };
} // namespace sw::fixture
