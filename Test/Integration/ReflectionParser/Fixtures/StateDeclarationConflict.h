// EXPECT-ERROR: PROPERTY( CodecState, ... ) 'sw::fixture::StateDeclarationConflictType::
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class StateIO;
} // namespace sw

namespace sw::fixture
{
    // 손 코덱이 싣는다는 선언과 칸의 역할을 함께 적으면 싣는 쪽이 둘이 된다.
    REFLECT()
    struct StateDeclarationConflictType
    {
        REFLECT_BODY();
        void serializeState( ::sw::StateIO& io );

        PROPERTY( CodecState, RuntimeState )
        int32 _count{ 0 };
    };
} // namespace sw::fixture
