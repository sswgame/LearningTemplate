// EXPECT-ERROR: is neither a component nor a type with RuntimeState / SaveGame properties
// EXPECT-ERROR: 'sw::fixture::StateDeclarationUnusedType::_entry' writes
// EXPECT-ERROR: 'sw::fixture::StateDeclarationUnusedType::_limit' writes
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    // 상태를 싣지 않는 형식에서 단독 `CustomState` 는 늘 뜻이 없고, 단독 `Transient` 는 개발 구성 칸이 되지 않는 멤버(const)에서만 뜻이 없다.
    REFLECT()
    struct StateDeclarationUnusedType
    {
        REFLECT_BODY();
        PROPERTY()
        int32 _value{ 0 };
        PROPERTY( CustomState )
        int32 _entry{ 0 };
        PROPERTY( Transient )
        const int32 _limit{ 4 };
    };
} // namespace sw::fixture
