// EXPECT-GEN: #if !defined( SW_SHIPPING )
// EXPECT-GEN: struct Registrar<sw::fixture::DevOnlyType>
// EXPECT-GEN: static constexpr PropertyDesc kDevProperties[] =
// EXPECT-GEN: offsetof( Self, _hidden )
// EXPECT-GEN: .withDevProperties( kDevProperties )
// EXPECT-TYPE: sw::fixture::DevOnlyType
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    // 개발 전용 형식(`REFLECT( DevOnly )`)은 등록기 전체가 `#if !defined( SW_SHIPPING )` 안이다 — 배포 구성은 이 형식을 모른다.
    REFLECT( DevOnly )
    struct DevOnlyType
    {
        REFLECT_DEV_BODY();

    private:
        PROPERTY( Transient )
        uint32 _hidden{ 0 };
    };
} // namespace sw::fixture
