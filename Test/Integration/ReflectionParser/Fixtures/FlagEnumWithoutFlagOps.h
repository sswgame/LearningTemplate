// OMIT-FLAG-OPS
// EXPECT-ERROR: re-run cmake configure
// CMake 가 우산을 만들지 않은 타깃에서 파서가 ENUM(Flags) 를 만나면 조용히 연산자를 빼지 않고 멈춘다.
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::fixture
{
    ENUM( Flags )
    enum class SealFlag : uint8
    {
        None   = 0,
        Sealed = 1,
    };
} // namespace sw::fixture
