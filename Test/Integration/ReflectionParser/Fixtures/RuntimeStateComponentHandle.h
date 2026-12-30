// EXPECT-ERROR: has no State role in ReflectBuiltins.xxx (or is a component handle)
#pragma once
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    // 컴포넌트 핸들은 상태 해시를 내지 않는 값 형식이다 — 상태 해시가 실행 중 FATAL 로 멈추는 대신 생성 단계에서 막는다.
    REFLECT()
    struct RuntimeStateComponentHandle
    {
        REFLECT_BODY();
        PROPERTY( RuntimeState )
        TComponentHandle<Component> _target;
    };
} // namespace sw::fixture
