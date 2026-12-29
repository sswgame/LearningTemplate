// EXPECT-GEN: .withProperties( kArrProperty )
// EXPECT-GEN: static constexpr PropertyDesc kArrDevProperty[] =
// EXPECT-GEN: { "_outOfRangeCount", "uint32", offsetof( Self, _outOfRangeCount )
// EXPECT-GEN: offsetof( Self, _pScratch )
// EXPECT-GEN: .withDevProperties( kArrDevProperty )
// EXPECT-TYPE: sw::fixture::DevPropertyOnPlainType
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Memory/Memory.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    // 상태를 싣지 않는 형식(위젯 · 서브시스템 꼴)의 단독 `Transient` 는 개발 구성 칸이다 — 평범한 값은 형식 정보까지, 그 밖(unique_ptr)은 자리만 든다.
    REFLECT()
    struct DevPropertyOnPlainType
    {
        REFLECT_BODY();
        PROPERTY()
        int32 _value{ 0 };

    private:
        PROPERTY( Transient )
        mutable uint32 _outOfRangeCount{ 0 };
        PROPERTY( Transient )
        unique_ptr<int32> _pScratch{};
    };
} // namespace sw::fixture
