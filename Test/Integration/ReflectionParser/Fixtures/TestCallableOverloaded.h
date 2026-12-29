// EXPECT-ERROR: shares its name with another method of 'sw::fixture::TestCallableOverloadedType'
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    // 개발 메서드는 이름 하나로 찾는다 — 같은 이름의 다른 선언이 있으면 파서 오류다.
    REFLECT( DevReflect )
    struct TestCallableOverloadedType
    {
        REFLECT_BODY( DevReflect );

    private:
        FUNCTION( TestCallable )
        void bump( uint32 amount ) { _count += amount; }
        void bump( float32 amount ) { _count += static_cast<uint32>( amount ); }

        PROPERTY( NoSave )
        uint32 _count{ 0 };
    };
} // namespace sw::fixture
