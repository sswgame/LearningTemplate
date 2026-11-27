/**
 * @file ProcessorKind.h
 * @brief 일을 CPU 와 GPU 가운데 어디서 하는지입니다. VFX 방출기의 시뮬레이션 자리(언리얼 Niagara 의 Sim Target)와 메시 인스턴스 배치의 값을 쓰는 쪽이 같은 값을 쓴다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 일을 하는 처리기입니다. 리플렉션 열거입니다. */
    ENUM()
    enum class ProcessorKind : uint8
    {
        CPU,
        GPU,
    };
} // namespace sw
