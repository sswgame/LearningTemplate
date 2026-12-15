// EXPECT-ERROR: 'sw::fixture::ReservedNameIsValueType::_reservedSlots' has no state declaration
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    // 남는 비트는 `[[maybe_unused]]` 비트 필드로 가른다 — 이름이 `_reserved` 로 시작하는 값 멤버도 상태 선언을 묻는다(이름으로 빼면 저장 · 되돌리기에서 조용히 빠진다).
    REFLECT()
    struct ReservedNameIsValueType
    {
        REFLECT_BODY();
        PROPERTY( RuntimeState )
        int32                  _count{ 0 };
        int32                  _reservedSlots{ 0 };
        PROPERTY( Transient )
        uint8                  _bDirty : 1;
        [[maybe_unused]] uint8 _spare  : 7;
    };
} // namespace sw::fixture
